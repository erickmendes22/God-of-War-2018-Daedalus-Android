// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <span>
#include <type_traits>
#include <algorithm>
namespace Vulkan {
// Exact compatible set 0 definition. The caller guarantees one graphics set,
// fixed graphics push range, no immutable samplers, no other layout flags.
using Binding61 = std::array<uint32_t,4>; // binding, type, count, stage mask
struct Desc61 {
    static constexpr unsigned MaxWrites=64, MaxWords=512;
    std::array<Binding61,MaxWrites> old_layout{};
    std::array<uint64_t,MaxWords> key{},trial{};
    std::array<unsigned,MaxWrites+1> old_end{},end{};
    unsigned old_count{},words{},count{};
    bool valid{},compatible{},scalar208{};
    void clear(){old_count=0;scalar208=false;}
    bool begin(std::span<const Binding61> defs,bool eligible) {
        words=count=0;end[0]=0;
        valid=eligible&&!defs.empty()&&defs.size()<=MaxWrites;
        // No padding: compare the complete sequence of binding, type, count
        // and stage mask in one pass, including the final binding.
        static_assert(sizeof(Binding61)==4*sizeof(uint32_t));
        compatible=valid && old_count==defs.size() &&
            std::memcmp(defs.data(),old_layout.data(),defs.size_bytes())==0;
        return valid;
    }
    template<class T> void add(T x) {
        static_assert(sizeof(T)<=sizeof(uint64_t)&&std::is_trivially_copyable_v<T>);
        if(!valid||words>=MaxWords){valid=false;return;}
        uint64_t v=0;std::memcpy(&v,&x,sizeof(x));trial[words++]=v;
    }
    bool write(const Binding61& def,uint32_t binding,uint32_t type,uint32_t n,uint32_t array) {
        if(!valid||count>=MaxWrites||array||!n||n>64||
           def[0]!=binding||def[1]!=type||def[2]!=n){valid=false;return false;}
        return true;
    }
    void end_write(){if(valid)end[++count]=words;}
    struct Delta { uint64_t mask=~uint64_t{0}; unsigned omitted=0, saved_words=0; bool comparable=false; };
    Delta finish(std::span<const Binding61> defs) {
        if(!valid||!count||count!=defs.size()){clear();return {};}
        scalar208=false;
        Delta d;
        d.mask=0;d.comparable=compatible;
        // A different layout requires every write. Avoid walking bindings
        // whose equality cannot affect the mask.
        if (!compatible) {
            d.mask = count == 64 ? ~uint64_t{} : (uint64_t{1} << count) - 1;
            std::copy_n(trial.begin(),words,key.begin());
            std::copy_n(end.begin(),count+1,old_end.begin());
            std::copy(defs.begin(),defs.end(),old_layout.begin());
            old_count=count;
            return d;
        }
        bool same_shape=compatible;
        unsigned changed_words=0;
        for(unsigned i=0;i<count;++i) {
            const unsigned n=end[i+1]-end[i], old_n=old_end[i+1]-old_end[i];
            same_shape &= n==old_n;
            bool same=false;
            if (compatible && n==old_n) {
                auto* dst=key.data()+old_end[i];
                const auto* src=trial.data()+end[i];
                // Bindings occupy disjoint slices. If a later shape differs,
                // the full replacement below overrides all partial updates.
                auto update=[&](unsigned len) {
                    same=std::memcmp(src,dst,len*sizeof(uint64_t))==0;
                    if (!same && same_shape) std::memcpy(dst,src,len*sizeof(uint64_t));
                };
                switch(n) {
                case 1: update(1); break;
                case 2: update(2); break;
                case 3: update(3); break;
                default: update(n); break;
                }
            }
            if(same)++d.omitted;else {d.mask|=uint64_t{1}<<i;changed_words+=n;}
        }
        d.saved_words=compatible&&same_shape?words-changed_words:0;
        if(!same_shape) {
            std::copy_n(trial.begin(),words,key.begin());
            std::copy_n(end.begin(),count+1,old_end.begin());
            std::copy(defs.begin(),defs.end(),old_layout.begin());
            old_count=count;
        }
        return d;
    }
};
}
