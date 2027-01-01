// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstddef>

namespace Vulkan::TlouTransfer {
// Layout of the eight-entry Naughty Dog copy table, as in Boboetto a1903eef.
// These variants were captured on Android. Match full ids, not just the suffix.
// Full identifiers from the Android trace and the Boboetto a1903eef renderer.
constexpr unsigned FillWords(uint64_t id) {
    if (id==0x627393333f83e122ULL || id==0xd2f219cd3f83e122ULL) return 2;
    if (id==0x62739333d86617c5ULL || id==0xd2f219cdd86617c5ULL) return 4;
    return 0;
}
constexpr bool RawCopy(uint64_t id) {
    return id==0x62739333245fd8c5ULL || id==0xd2f219cd245fd8c5ULL;
}
constexpr bool DepthWord(uint32_t word) {
    const auto lo=(word>>4)&0x3fffu, hi=word>>18;
    return word && ((word&15u) || hi==0x3fff || lo==hi);
}
constexpr bool Multi(uint64_t id) {
    return id == 0x62739333ae681990ULL || id == 0xd2f219cdae681990ULL;
}
constexpr bool Zero(uint64_t id) {
    return id == 0x627393333052a2f2ULL || id == 0xd2f219cd3052a2f2ULL;
}
template<class Buffer> struct Table {
    std::array<Buffer,8> src, dst;
    std::array<uint32_t,8> words;
    uint32_t count;
};
struct Range {
    uint64_t src, dst;
    uint32_t copied, size;
};
inline bool ValidRange(uint64_t addr, uint64_t size) {
    constexpr uint64_t end = 1ULL << 40;
    return addr && !(addr & 3) && addr < end && size && size <= end - addr;
}
template<class Buffer, class Plain, class Mapped>
bool Plan(const Table<Buffer>& t, uint32_t groups, Plain plain, Mapped mapped,
          std::array<Range,8>& out) {
    if (!groups || groups > 65535 || t.count > 8) return false;
    for (uint32_t i=0; i<t.count; ++i) {
        const auto& a = t.src[i];
        const auto& b = t.dst[i];
        const auto n = std::min({t.words[i], uint32_t(b.num_records), groups * 64u});
        out[i] = {};
        if (!n) continue;
        const uint32_t size = n*4u;
        const uint32_t copied = 4u*std::min(n, uint32_t(a.num_records));
        const uint64_t src = a.base_address, dst = b.base_address;
        if (!plain(b) || !ValidRange(dst,size) || !mapped(dst,size)) return false;
        if (copied && (!plain(a) || !ValidRange(src,copied) || !mapped(src,copied)))
            return false;
        // Overlapping same-buffer copies violate Vulkan's transfer rules.
        if (copied && src != dst && src < dst+copied && dst < src+copied) return false;
        out[i] = {src,dst,copied,size};
    }
    return true;
}
} // namespace Vulkan::TlouTransfer
