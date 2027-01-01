// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <cstdint>

namespace Vulkan::ImageCopyPlan {
struct Shape {
    uint32_t width, height, depth, layers, levels;
    bool volume;
};
struct Region {
    uint32_t width, height, slices;
    uint64_t offset, bytes;
};

// A volume's Z slices occupy the same packed buffer space as array layers.
// Array length stays fixed across mips, while the Z extent halves.
template<class Emit>
uint64_t Plan(Shape a, Shape b, uint32_t bytes, Emit emit) {
    const auto levels = std::min(a.levels, b.levels);
    if (!bytes || bytes > 16 || levels > 32 || !a.width || !b.width || !a.height ||
        !b.height || !a.layers || !b.layers || !a.depth || !b.depth) return 0;
    uint64_t end = 0;
    for (uint32_t i = 0; i < levels; ++i) {
        auto mip = [i](uint32_t n) { return std::max(1u, n >> i); };
        auto slices = [&](Shape s) { return s.volume ? mip(s.depth) : s.layers; };
        const auto w = mip(std::min(a.width,b.width)), h = mip(std::min(a.height,b.height));
        const auto n = std::min(slices(a), slices(b));
        if (end > UINT64_MAX - 15) return 0;
        const uint64_t start = (end + 15) & ~uint64_t{15};
        const uint64_t area = uint64_t(w) * h;
        if (area > (UINT64_MAX - start) / n / bytes) return 0;
        const auto size = area * n * bytes;
        emit(i, Region{w,h,n,start,size});
        end = start + size;
    }
    return end;
}
}
