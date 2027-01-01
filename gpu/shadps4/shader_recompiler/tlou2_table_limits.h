// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <cstdint>

namespace Shader::Tlou2 {
// A table replaces one regular image with 32 descriptors. Reserve capacity
// for the other stages sharing set zero, all buffers and all samplers.
constexpr uint32_t GraphicsTableLimit(uint32_t sampled, uint32_t per_set, uint32_t resources) {
    constexpr uint32_t stages = 5, ordinary = 96, other = 64 + 32;
    const auto room = std::min({sampled, per_set / stages, resources > other ? resources-other : 0u});
    return room > ordinary ? std::min(8u, (room - ordinary) / 31u) : 0u;
}
// R51 capture: this compute table bound all 64 entries at SGPR pair 0:1,
// byte offset 0 and stride 32. Keeping only 32 changes its shader indices.
constexpr uint32_t SampledTableCount(uint64_t hash,bool compute,bool write,bool buffer,
                                     uint32_t pointer,uint32_t offset,uint32_t stride) {
    return hash==0x306c42603ba4ae00ULL && compute && !write && !buffer &&
           pointer==0 && offset==0 && stride==32 ? 64u : 32u;
}
// One unit corresponds to 31 extra image descriptors. Count 64 as three
// units unless a more precise device budget is available.
constexpr uint32_t TableBudgetUnits(uint32_t count) {
    return count ? std::max(1u,(count-1+30u)/31u) : 0u;
}
inline uint32_t graphics_tables = 2;
} // namespace Shader::Tlou2
