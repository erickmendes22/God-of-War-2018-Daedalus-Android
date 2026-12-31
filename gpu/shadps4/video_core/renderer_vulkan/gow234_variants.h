// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "gow57_schedule.h"
#include <unordered_map>

namespace Gow234 {
using Words=std::vector<std::uint32_t>;
// Owned by the serial offline reader. Workers receive only the selected
// module. Never change the process environment or the live program cache.
struct Variants {
    std::unordered_map<std::uint64_t,std::vector<Words>> extra;

    void prepare(std::uint64_t key, std::uint64_t seed, Words& words) {
        if (seed!=sky && seed!=tiles) {
            Gow57::prepare(words,seed);
            return;
        }
        const auto original=words;
        Gow57::prepare(words,seed);
        auto& list=extra[key];
        list.clear();
        for (const auto& size : sizes) {
            auto variant=original;
            Gow57::prepare(variant,seed,&size);
            if (variant!=words && std::find(list.begin(),list.end(),variant)==list.end())
                list.push_back(std::move(variant));
        }
        std::fprintf(stderr,"GOW234 stage=%llx sizes=6 distinct=%zu\n",
                     (unsigned long long)key,list.size()+1);
    }

    template<class Build>
    bool build(std::uint64_t key,Build buildOne) const {
        const auto it=extra.find(key);
        if (it==extra.end()) return false;
        for (const auto& words : it->second)
            if (!buildOne(words)) return false;
        return true;
    }
};
inline thread_local Variants variants;
}
