// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "video_core/cpu_shaders/gcn_wave.h"

namespace VideoCore::TlouCpu {
// Only commit complete output ranges after all waves finish. A shader may
// refer to an output through both a read and a write descriptor.
struct Memory {
    using u64=Gcn::u64;
    using u8=Gcn::u8;
    struct Range {
        u64 base, size;
        bool writable;
        std::vector<u8> data;
    };
    std::vector<Range> ranges;
    u64 total{};
    void* owner{};
    bool (*prepare)(void*,u64,u64,bool){};
    static bool Valid(u64 addr,u64 bytes) {
        return addr>=0x100000 && addr<(1ull<<40) && bytes && bytes<=(1ull<<40)-addr;
    }
    struct Slice {u64 base, size;};
    // Preserve the exact writable intervals even when read-only descriptors
    // overlap the same underlying allocation.
    std::vector<Slice> writes;
    const char* rejection{};
    bool Add(u64 addr,u64 bytes,bool write) {
        if (!Valid(addr,bytes) || bytes>(4ull<<20)) {
            rejection="size";
            return false;
        }
        u64 lo=addr, hi=addr+bytes;
        u64 replaced=0;
        bool writable=write;
        // Add is only called while collecting descriptors, before any
        // translated instruction can retain a pointer into a staged range.
        for (const auto& r:ranges) {
            if (!r.data.empty()) { rejection="late"; return false; }
            if (lo<r.base+r.size && r.base<hi) {
                lo=std::min(lo,r.base);
                hi=std::max(hi,r.base+r.size);
                replaced+=r.size;
                writable|=r.writable;
            }
        }
        if (hi-lo>(4ull<<20) || total-replaced+hi-lo>(16ull<<20) ||
            (ranges.size()>=128 && !replaced) || (write && writes.size()>=128)) {
            rejection="budget";
            return false;
        }
        std::erase_if(ranges,[&](const auto& r){return lo<r.base+r.size && r.base<hi;});
        ranges.push_back({lo,hi-lo,writable,{}});
        total=total-replaced+hi-lo;
        if (write) {
            u64 first=addr,last=addr+bytes;
            for (const auto& w:writes) {
                if (first<=w.base+w.size && w.base<=last) {
                    first=std::min(first,w.base);
                    last=std::max(last,w.base+w.size);
                }
            }
            std::erase_if(writes,[&](auto w){return first<=w.base+w.size && w.base<=last;});
            writes.push_back({first,last-first});
            std::ranges::sort(writes,{},&Slice::base);
        }
        std::ranges::sort(ranges,{},&Range::base);
        return true;
    }
    static u8* Resolve(void* self,u64 addr,u64 bytes,bool table) {
        auto& mem=*static_cast<Memory*>(self);
        if (!Valid(addr,bytes)) return nullptr;
        for (auto& r:mem.ranges) {
            if (addr>=r.base && addr+bytes<=r.base+r.size) {
                if (r.data.empty()) {
                    if (!mem.prepare(mem.owner,r.base,r.size,false)) return nullptr;
                    r.data.resize(r.size+256);
                    std::memcpy(r.data.data(),reinterpret_cast<const void*>(r.base),r.size);
                }
                return r.data.data()+(addr-r.base);
            }
            if (addr<r.base+r.size && r.base<addr+bytes) return nullptr;
        }
        if (table && bytes<=64 && mem.prepare(mem.owner,addr,bytes,true))
            return reinterpret_cast<u8*>(addr);
        return nullptr;
    }
    template<class Invalidate>
    bool Commit(Invalidate invalidate) {
        struct Pending {u64 base, size;const u8* data;};
        std::vector<Pending> pending;
        bool output=false;
        for (const auto& r:ranges) {
            if (r.data.empty()) continue;
            u64 cursor=r.base;
            const u64 end=r.base+r.size;
            const auto unchanged=[&](u64 start,u64 stop) {
                return start>=stop || !std::memcmp(reinterpret_cast<const void*>(start),
                    r.data.data()+start-r.base, stop-start);
            };
            for (const auto& w:writes) {
                const u64 start=std::max(w.base,r.base), stop=std::min(w.base+w.size,end);
                if (start>=stop) continue;
                output=true;
                if (!unchanged(cursor,start)) return false;
                if (!unchanged(start,stop))
                    pending.push_back({start,stop-start,r.data.data()+start-r.base});
                cursor=stop;
            }
            if (!unchanged(cursor,end)) return false;
        }
        if (!output) return false;
        // All writes are validated before touching any guest data.
        for (const auto& p:pending)
            if (!invalidate(p.base,p.size)) return false;
        for (const auto& p:pending)
            std::memcpy(reinterpret_cast<void*>(p.base),p.data,p.size);
        return true;
    }
};
}
