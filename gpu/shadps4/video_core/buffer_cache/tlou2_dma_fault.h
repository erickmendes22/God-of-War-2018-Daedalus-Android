// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <cstdint>
#include <optional>

namespace VideoCore::Tlou2Dma {
using u64=std::uint64_t;
constexpr u64 GuestLimit=1ull<<40;
struct Range {u64 begin,end; bool operator==(const Range&) const=default;};
inline bool ValidFaultPage(u64 addr,u64 page_size,u64 page_count) {
    return page_size && !(page_size&(page_size-1)) && addr<GuestLimit &&
        addr%page_size==0 && addr/page_size<page_count && page_size<=GuestLimit-addr;
}
inline std::optional<Range> FullMappedPages(u64 begin,u64 end,u64 page_size) {
    if (!page_size || (page_size&(page_size-1)) || begin>=end || end>GuestLimit) return {};
    begin=(begin+page_size-1)&~(page_size-1);
    end&=~(page_size-1);
    if(begin>=end) return {};
    return Range{begin,end};
}
// Prevent an arbitrary fault batch from spanning the driver's sparse arena
// allocation limit or crossing a guest mapping.
inline u64 FaultChunkEnd(u64 begin,u64 end,u64 arena_size,u64 max_chunk=16ull<<20) {
    const u64 arena_end=(begin&~(arena_size-1))+arena_size;
    return std::min({end,arena_end,begin+max_chunk});
}
} // namespace VideoCore::Tlou2Dma
