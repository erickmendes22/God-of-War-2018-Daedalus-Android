// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <cstdint>

namespace Shader::Tlou2 {
// Return the readable prefix of a descriptor table, in bytes relative to its
// first descriptor (NOT relative to the guest allocation base).
constexpr uint64_t ContiguousTableBytes(uint64_t limit, uint32_t offset, uint32_t slots) {
    if (uint64_t(offset) >= limit) return 0;
    return std::min<uint64_t>(slots, (limit - offset) / 32) * 32;
}
constexpr bool TableReadFits(uint64_t limit, uint64_t offset, uint64_t bytes) {
    return offset <= limit && bytes <= limit - offset;
}
} // namespace Shader::Tlou2
