// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <bit>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <type_traits>

namespace Gow208 {
// A scalar layout has at most 64 writes, three words each. Preserve the
// exact Desc61 representation so switching paths doesn't lose any state.
template<bool compare, class Cache, class Definitions, class Writes>
bool ScalarWrites(Cache& cache, const Definitions& defs, const Writes& writes,
             typename Cache::Delta& result) {
    typename Cache::Delta delta{};
    delta.comparable = compare;
    delta.mask = compare ? 0 : (~uint64_t{0} >> (64 - defs.size()));
    unsigned offset=0;
    auto bits=[](auto x) {
        static_assert(sizeof(x)<=8 && std::is_trivially_copyable_v<decltype(x)>);
        uint64_t v=0;
        std::memcpy(&v,&x,sizeof(x));
        return v;
    };
    for (unsigned i=0;i<writes.size();++i) {
        const auto& w=writes[i];
        using Type=decltype(w.descriptorType);
        // A malformed write invalidates the entire comparison. The caller
        // reruns the original path from a cold cache and sends every binding.
        if (w.pNext || w.dstArrayElement || w.descriptorCount!=1 ||
            defs[i][0]!=w.dstBinding || defs[i][1]!=uint32_t(w.descriptorType)) {
            cache.clear(); return false;
        }
        auto store=[&](auto... values) {
            constexpr unsigned n=sizeof...(values);
            const uint64_t payload[n]={bits(values)...};
            auto* dst=cache.key.data()+offset;
            // A scalar payload is only one to three words. Compare all
            // words together, avoiding a data-dependent branch per binding.
            if constexpr (compare) {
                uint64_t diff=0;
                for (unsigned j=0;j<n;++j) diff |= dst[j]^payload[j];
                const bool same=!diff;
                delta.omitted+=same;
                delta.saved_words+=unsigned(same)*n;
                delta.mask|=uint64_t(!same)<<i;
            }
            std::memcpy(dst,payload,sizeof(payload));
            offset+=n;
        };
        switch(w.descriptorType) {
        case Type::eStorageBuffer: case Type::eUniformBuffer:
            if (!w.pBufferInfo) { cache.clear(); return false; }
            store(w.pBufferInfo->buffer,w.pBufferInfo->offset,w.pBufferInfo->range);
            break;
        case Type::eSampledImage: case Type::eStorageImage:
            if (!w.pImageInfo) { cache.clear(); return false; }
            store(w.pImageInfo->imageView,uint32_t(w.pImageInfo->imageLayout));
            break;
        case Type::eSampler:
            if (!w.pImageInfo) { cache.clear(); return false; }
            store(w.pImageInfo->sampler);
            break;
        case Type::eCombinedImageSampler:
            if (!w.pImageInfo) { cache.clear(); return false; }
            store(w.pImageInfo->sampler,w.pImageInfo->imageView,uint32_t(w.pImageInfo->imageLayout));
            break;
        case Type::eUniformTexelBuffer: case Type::eStorageTexelBuffer:
            if (!w.pTexelBufferView) { cache.clear(); return false; }
            store(*w.pTexelBufferView);
            break;
        default: cache.clear(); return false;
        }
        if constexpr (!compare) cache.old_end[i+1]=offset;
    }
    if constexpr (!compare) {
        std::copy(defs.begin(),defs.end(),cache.old_layout.begin());
        cache.old_count=defs.size();
        cache.old_end[0]=0;
    }
    cache.scalar208=true;
    result=delta;
    return true;
}

// A layout transition requires every descriptor. Specialize once per
// draw so the cold path never reads or compares the old payload.
template<class Cache, class Definitions, class Writes>
bool Scalars(Cache& cache, const Definitions& defs, const Writes& writes,
             typename Cache::Delta& result) {
    if (!cache.valid || defs.empty() || defs.size()>Cache::MaxWrites || defs.size()!=writes.size()) return false;
    static_assert(Cache::MaxWrites <= 64 && Cache::MaxWords >= 3*Cache::MaxWrites);
    if (!cache.compatible) {
        for (const auto& def : defs) if (def[2]!=1) return false;
    } else if (!cache.scalar208) return false;
    return cache.compatible ? ScalarWrites<true>(cache,defs,writes,result)
                            : ScalarWrites<false>(cache,defs,writes,result);
}

// Bit i allows slot i to follow slot i-1 in a consecutive Vulkan update.
// Only our scalar graphics layout has uniform flags and no immutable samplers.
template<class Layout>
uint64_t Joins(const Layout& defs) {
    uint64_t result=0;
    if (defs.size()>64) return 0;
    for (size_t i=1;i<defs.size();++i) {
        const auto& a=defs[i-1];
        const auto& b=defs[i];
        if (a[0]+1==b[0] && a[1]==b[1] && a[2]==1 && b[2]==1 && a[3]==b[3] &&
            (b[1]==0 || b[1]==2 || b[1]==3 || b[1]==6 || b[1]==7))
            result|=uint64_t{1}<<i;
    }
    return result;
}

// Pack directly into the deferred command chunk. Never refer to a descriptor
// owned by the producer after this call. Array lengths were checked by Desc61.
template<bool single, class Write, class Allocate>
std::span<const Write> Pack(std::span<const Write> src, uint64_t mask, Allocate allocate, uint64_t joins=0) {
    using Buffer=std::remove_cvref_t<decltype(*src[0].pBufferInfo)>;
    using Image=std::remove_cvref_t<decltype(*src[0].pImageInfo)>;
    using Texel=std::remove_cvref_t<decltype(*src[0].pTexelBufferView)>;
    static_assert(sizeof(Buffer)==sizeof(Image) && sizeof(Texel)<=sizeof(Buffer));
    static_assert(alignof(Write)>=alignof(Buffer) && alignof(Write)>=alignof(Image) &&
                  alignof(Write)>=alignof(Texel) && sizeof(Buffer)%alignof(Write)==0);
    // An omitted descriptor always breaks a run. Never cross an array.
    const uint64_t continuation=single ? mask & (mask<<1) & joins : 0;
    auto starts=mask & ~continuation;
    const size_t n=std::popcount(starts);
    if (!n) return {};
    size_t elements=0;
    if constexpr (single) elements=std::popcount(mask);
    else for (auto m=mask;m;m&=m-1) elements+=src[std::countr_zero(m)].descriptorCount;
    auto* p=static_cast<std::byte*>(allocate(n*sizeof(Write)+elements*sizeof(Buffer),alignof(Write)));
    if (!p) return {};
    auto* output=reinterpret_cast<Write*>(p);
    p+=n*sizeof(Write);
    // Visit only run starts. The continuation mask already excludes omitted slots.
    for (size_t i=0;starts;++i,starts&=starts-1) {
        const unsigned first=std::countr_zero(starts);
        const auto& w=src[first];
        const size_t count=single?1:w.descriptorCount;
        auto& d=*static_cast<Write*>(std::memcpy(output+i,&w,sizeof(Write)));
        using Type=decltype(w.descriptorType);
        d.pBufferInfo=nullptr; d.pImageInfo=nullptr; d.pTexelBufferView=nullptr;
        if constexpr (single) {
            const unsigned extra=std::countr_one((continuation >> 1) >> first);
            if (extra) {
                d.descriptorCount=extra+1;
                if (w.pBufferInfo) {
                    d.pBufferInfo=reinterpret_cast<Buffer*>(p);
                    for (unsigned j=0;j<=extra;++j,p+=sizeof(Buffer))
                        std::memcpy(p,src[first+j].pBufferInfo,sizeof(Buffer));
                } else {
                    d.pImageInfo=reinterpret_cast<Image*>(p);
                    for (unsigned j=0;j<=extra;++j,p+=sizeof(Image))
                        std::memcpy(p,src[first+j].pImageInfo,sizeof(Image));
                }
                continue;
            }
        }
        switch (w.descriptorType) {
        case Type::eStorageBuffer: case Type::eUniformBuffer:
            d.pBufferInfo=static_cast<Buffer*>(std::memcpy(p,w.pBufferInfo,count*sizeof(Buffer)));break;
        case Type::eUniformTexelBuffer: case Type::eStorageTexelBuffer:
            d.pTexelBufferView=static_cast<Texel*>(std::memcpy(p,w.pTexelBufferView,count*sizeof(Texel)));break;
        default:
            d.pImageInfo=static_cast<Image*>(std::memcpy(p,w.pImageInfo,count*sizeof(Image)));break;
        }
        p+=count*sizeof(Buffer);
    }
    return {output,n};
}
}
