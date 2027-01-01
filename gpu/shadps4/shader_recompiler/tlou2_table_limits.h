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
inline uint32_t graphics_tables = 2;
} // namespace Shader::Tlou2
