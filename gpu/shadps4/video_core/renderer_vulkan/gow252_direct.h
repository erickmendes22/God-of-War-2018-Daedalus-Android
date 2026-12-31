// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <bit>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <span>
#include <type_traits>

namespace Gow252 {
// Shader stages append their buffer and image data to two contiguous arrays.
// The prefix popcount gives the source index in either array for any binding.
struct Plan {
    uint64_t buffers{};
    unsigned count{};
    bool init(const auto& defs) {
        count = 0;
        buffers = 0;
        if (defs.empty() || defs.size() > 64) return false;
        for (unsigned i=0; i<defs.size(); ++i) {
            const auto& d = defs[i];
            if (d[0]!=i || d[2]!=1) return false;
            if (d[1]==6 || d[1]==7) buffers |= uint64_t{1}<<i;
            else if (d[1]!=0 && d[1]!=2) return false;
        }
        count = defs.size();
        return true;
    }
};

template<class Write, class Definitions, class Buffers, class Images>
struct Sources {
    const Plan& plan;
    const Definitions& defs;
    const Buffers& buffers;
    const Images& images;

    Write at(unsigned i, unsigned count=1) const {
        Write w{};
        w.dstBinding=i;
        w.descriptorCount=count;
        w.descriptorType=static_cast<decltype(w.descriptorType)>(defs[i][1]);
        const auto bit=uint64_t{1}<<i;
        const unsigned b=std::popcount(plan.buffers & (bit-1));
        if (plan.buffers & bit) w.pBufferInfo=&buffers[b];
        else w.pImageInfo=&images[i-b];
        return w;
    }

    template<bool compare, class Cache>
    auto update(Cache& cache) const {
        typename Cache::Delta delta{};
        delta.comparable=compare;
        delta.mask=compare ? 0 : ~uint64_t{0}>>(64-plan.count);
        unsigned offset=0, b=0;
        for (unsigned i=0; i<plan.count; ++i) {
            auto store=[&](auto... values) {
                auto word=[](auto x){
                    static_assert(sizeof(x)<=8 && std::is_trivially_copyable_v<decltype(x)>);
                    uint64_t v=0;
                    std::memcpy(&v,&x,sizeof(x));
                    return v;
                };
                constexpr unsigned n=sizeof...(values);
                uint64_t data[n]={word(values)...};
                auto* dst=cache.key.data()+offset;
                if constexpr(compare) {
                    uint64_t diff=0;
                    for (unsigned j=0;j<n;++j) diff|=dst[j]^data[j];
                    delta.mask|=uint64_t(diff!=0)<<i;
                    delta.omitted+=!diff;
                    delta.saved_words+=unsigned(!diff)*n;
                }
                std::memcpy(dst,data,sizeof(data));
                offset+=n;
            };
            if ((plan.buffers>>i)&1) {
                const auto& x=buffers[b++];
                store(x.buffer,x.offset,x.range);
            } else {
                const auto& x=images[i-b];
                if (defs[i][1]==0) store(x.sampler);
                else store(x.imageView,uint32_t(x.imageLayout));
            }
            if constexpr(!compare) cache.old_end[i+1]=offset;
        }
        if constexpr(!compare) {
            std::copy(defs.begin(),defs.end(),cache.old_layout.begin());
            cache.old_count=plan.count;
            cache.old_end[0]=0;
        }
        cache.scalar208=true;
        return delta;
    }

    std::span<const Write> pack(uint64_t mask,uint64_t joins,auto allocate) const {
        using B=std::remove_cvref_t<decltype(buffers[0])>;
        using I=std::remove_cvref_t<decltype(images[0])>;
        static_assert(sizeof(B)==sizeof(I) && alignof(Write)>=alignof(B) &&
                      alignof(Write)>=alignof(I) && std::is_trivially_copyable_v<Write>);
        // Depth-only and similar layouts frequently keep only the second
        // buffer. Exactly two Vulkan writes, no descriptor widening.
        if (mask==0x1d && plan.buffers==31 && plan.count==5 && (joins&24)==24) {
            auto* out=static_cast<Write*>(allocate(2*sizeof(Write)+4*sizeof(B),alignof(Write)));
            if (!out) return {};
            auto* bytes=reinterpret_cast<std::byte*>(out+2);
            auto a=at(0), b=at(2,3);
            a.pBufferInfo=static_cast<B*>(std::memcpy(bytes,a.pBufferInfo,sizeof(B)));
            b.pBufferInfo=static_cast<B*>(std::memcpy(bytes+sizeof(B),b.pBufferInfo,3*sizeof(B)));
            std::memcpy(out,&a,sizeof(a));
            std::memcpy(out+1,&b,sizeof(b));
            return {out,2};
        }
        const auto more=mask & (mask<<1) & joins;
        auto starts=mask & ~more;
        const size_t n=std::popcount(starts);
        if (!n) return {};
        auto* out=static_cast<Write*>(allocate(n*sizeof(Write)+std::popcount(mask)*sizeof(B),alignof(Write)));
        if (!out) return {};
        auto* data=reinterpret_cast<std::byte*>(out+n);
        for (unsigned k=0;starts;++k,starts&=starts-1) {
            const unsigned first=std::countr_zero(starts);
            const unsigned count=1+std::countr_one((more>>1)>>first);
            auto w=at(first,count);
            const size_t bytes=count*sizeof(B);
            if (w.pBufferInfo) w.pBufferInfo=static_cast<B*>(std::memcpy(data,w.pBufferInfo,bytes));
            else w.pImageInfo=static_cast<I*>(std::memcpy(data,w.pImageInfo,bytes));
            std::memcpy(out+k,&w,sizeof(w));
            data+=bytes;
        }
        return {out,n};
    }
};
} // namespace Gow252
