// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>

namespace VideoCore::Tlou2 {
struct LayerClear {
    uint32_t level, first, count;
    bool operator==(const LayerClear&) const = default;
};

// A block of zeroed guest bytes may clear whole mips/layers only. If any byte
// of the overlap represents an incomplete slice, leave the normal path alone.
template<class Mip>
std::vector<LayerClear> WholeLayers(uint64_t image, uint64_t image_size,
                                   std::span<const Mip> mips, uint32_t layers,
                                   uint64_t fill, uint64_t bytes) {
    constexpr auto max = std::numeric_limits<uint64_t>::max();
    if (!bytes || !image_size || !layers || image_size > max-image || bytes > max-fill)
        return {};
    const auto begin = std::max(image, fill), end = std::min(image+image_size, fill+bytes);
    if (begin >= end) return {};
    std::vector<LayerClear> result;
    uint64_t covered = 0, previous_end = image;
    for (uint32_t level=0; level<mips.size(); ++level) {
        const auto& mip = mips[level];
        if (!mip.size || mip.size % layers || mip.offset > image_size ||
            mip.size > image_size-mip.offset) return {};
        const uint64_t start = image+mip.offset, finish = start+mip.size;
        if (start < previous_end) return {};
        previous_end = finish;
        const auto lo=std::max(start,begin), hi=std::min(finish,end);
        if (lo >= hi) continue;
        const uint64_t slice=mip.size/layers;
        if ((lo-start)%slice || (hi-start)%slice) return {};
        result.push_back({level, uint32_t((lo-start)/slice), uint32_t((hi-lo)/slice)});
        covered += hi-lo;
    }
    if (covered != end-begin) return {};
    return result;
}
} // namespace VideoCore::Tlou2
