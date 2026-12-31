// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <atomic>
#include <initializer_list>
#include <cstring>
#include <span>

namespace Gow234 {
// Host setup runs before the guest recipe walk. Count only attempted builds.
inline std::atomic<unsigned> hostFailures{};
struct Size { unsigned w, h; };
inline constexpr Size sizes[] = {
    {640,360}, {754,424}, {854,480}, {960,540}, {1280,720}, {1920,1080}
};
inline constexpr std::uint64_t sky=0xa78f6982, tiles=0x417fd8da, resolve=0x2b5ba6df;

// v13 stores HashCombine(seed, permutation) for each guest stage.
// Use the same permutation bound as the metadata reader. This is only
// for invalidating single-size completion records, never shader selection.
inline bool specialized(std::span<const std::uint8_t> bytes) {
    if (bytes.size()<16) return false;
    std::uint32_t header[2];
    std::memcpy(header,bytes.data(),8);
    if (header[0]!=13 || header[1]>1) return false;
    const unsigned count=header[1] ? 1 : 6;
    if (bytes.size()<8+8*count) return false;
    for (unsigned i=0;i<count;++i) {
        std::uint64_t key;
        std::memcpy(&key,bytes.data()+8+8*i,8);
        for (auto seed : {sky,tiles,resolve}) {
            if ((key^seed) - (0x9e3779b9ull+(seed<<12)+(seed>>4)) <= 65535)
                return true;
        }
    }
    return false;
}
}
