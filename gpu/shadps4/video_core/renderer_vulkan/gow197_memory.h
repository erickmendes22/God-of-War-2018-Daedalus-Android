// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string_view>
#include "gow116_memory.h"

namespace Gow197 {
using Bytes = std::uint64_t;
constexpr Bytes MiB = 1ull << 20;
inline bool Compact() {
    static const bool compact=[] {
        const char* profile=std::getenv("GOW138_RAM_PROFILE");
        const std::string_view name=profile ? profile : "";
        return name=="8" || name=="12";
    }();
    return compact;
}
// VkBufferImageCopy with tightly packed rows and zero bufferImageHeight.
constexpr Bytes Packed(Bytes width, Bytes height, Bytes depth, Bytes layers,
                       Bytes blockWidth, Bytes blockHeight, Bytes blockBytes) {
    return ((width+blockWidth-1)/blockWidth)*((height+blockHeight-1)/blockHeight)
           *depth*layers*blockBytes;
}
inline std::atomic<bool> lowRam{false};
inline unsigned QueueDepth(unsigned requested) {
    return requested > 1 && lowRam.load(std::memory_order_relaxed) ? 1 : requested;
}
struct Memory {
    Bytes total{}, available{};
    bool known{};
    Bytes reserve() const { return 1536*MiB; }
    bool defer(Bytes size) const {
        // The driver's contiguous output and dirty file pages can coexist.
        return known && (available <= reserve() || size > (available-reserve())/2);
    }
};
inline Memory Sample() {
    Memory m;
#if defined(__ANDROID__) || defined(__linux__)
    if (auto* file=std::fopen("/proc/meminfo","r")) {
        char line[160];
        unsigned long long kb;
        while (std::fgets(line,sizeof(line),file)) {
            if (std::sscanf(line,"MemTotal: %llu",&kb)==1) m.total=kb*1024;
            if (std::sscanf(line,"MemAvailable: %llu",&kb)==1) {
                m.available=kb*1024;
                m.known=true;
                break;
            }
        }
        std::fclose(file);
    }
#endif
    return m;
}

struct Pressure {
    Memory memory{};
    bool active{};
    Bytes next{}, lastLog{}, released{};
    Bytes samples{}, minimum{}, below{};
    struct Stamp { Bytes time{}, frame{}; };
    Stamp history[12]{};
    unsigned cursor{};

    void update(Memory m, Bytes now, Bytes frame) {
        memory=m;
        consecutiveLow=m.known && m.available<1024*MiB
            ? std::min(3u,consecutiveLow+1) : 0;
        if (m.known) {
            if (!samples || m.available<minimum) minimum=m.available;
            ++samples;
            below+=m.available<1536*MiB;
        }
        const auto reserve=m.reserve();
        belowReserve=m.known && m.available<reserve ? std::min(8u,belowReserve+1) : 0;
        Gow118::coldTextures.store(Compact() && belowReserve==8 && m.available<1024*MiB,
                                   std::memory_order_relaxed);
        active=m.known && m.available < reserve+(active ? reserve/4 : 0);
        history[cursor]={now,frame};
        cursor=(cursor+1)%12;
        next=now+250;
    }
    // Do not react to one transient sample. Only reduce cold retention
    // after three consecutive readings below 1 GiB, on any GPU.
    unsigned consecutiveLow{}, belowReserve{};
    bool sustained() const { return consecutiveLow>=3; }
    bool urgent() const { return active && memory.available < memory.reserve()/2; }
    // Only retry a small release if bookkeeping and destruction were cheap.
    // The time check limits starting more work, not the driver's free latency.
    template<class Release, class Clock>
    Bytes trimFrame(Release release, Clock micros) const {
        if (!active) return 0;
        if (memory.available>=memory.reserve()) return release();
        const auto start=micros();
        const Bytes first=release();
        if (!first || first>16*MiB || micros()-start>=250) return first;
        return first+release();
    }
    bool collectFrame(Bytes frame) const {
        return active && frame%16!=0 && frame%4!=2 &&
               (memory.available<memory.reserve() || frame%2==1);
    }
    Bytes cutoff(Bytes now, Bytes frame) const {
        Bytes result=0;
        if (!active) return result;
        // Require both elapsed time and completed frames. Never recycle a
        // just-used block because the application was in the background.
        for (auto stamp:history)
            if (stamp.frame && now>=stamp.time+(urgent()?500:1500) && frame>=stamp.frame+4)
                result=std::max(result,stamp.frame);
        return result;
    }
    template<class Rings, class Caches, class Scheduler>
    Bytes reclaim(Rings& rings, Caches& caches, Scheduler& scheduler, unsigned upload,
                  Bytes keep, Bytes blockSize, Bytes frame, Bytes now) {
        const auto limit=cutoff(now,frame);
        if (!limit) return 0;
        Bytes total=0, largest=0;
        std::size_t chosen=0, entry=0;
        for (auto& ring:rings) total+=ring.blocks.size()*blockSize;
        // Eight consecutive 250 ms samples below reserve on compact profiles.
        // Only change idle retention. In-flight uploads keep their full capacity.
        const bool compactPressure=Compact() && memory.available<memory.reserve();
        const bool prolonged=compactPressure && belowReserve==8;
        const Bytes target = sustained() ? (urgent() ? 96 : 128)
                           : compactPressure ? (urgent() ? 128 : prolonged ? 144 : 192)
                           : urgent() ? 384 : memory.available < memory.reserve() ? 512 : 640;
        // Most maintenance frames have nothing to release. Avoid querying
        // the timeline semaphore for every candidate on those frames.
        for (const auto& cache:caches) {
            if (total>target*MiB) break;
            for (const auto& item:cache) {
                total+=item.buffer->SizeBytes();
                if (total>target*MiB) break;
            }
        }
        if (total<=target*MiB) return 0;
        for (std::size_t c=0;c<caches.size();++c) {
            auto& cache=caches[c];
            for (std::size_t i=0;i<cache.size();++i) {
                const auto& item=cache[i];
                const auto size=item.buffer->SizeBytes();
                if (size>largest && !item.held && item.last_used_frame<limit &&
                    scheduler.IsFree(item.tick)) {
                    largest=size;
                    chosen=c;
                    entry=i;
                }
            }
        }
        if (largest>=blockSize) {
            auto& cache=caches[chosen];
            cache.erase(cache.begin()+entry);
            return largest;
        }
        for (std::size_t c=0;c<rings.size();++c) {
            auto& ring=rings[c];
            const Bytes floor=Gow118::floor_blocks(c==upload,keep);
            Bytes idle=floor;
            if (sustained()) idle=c==upload ? (urgent()?3:4) : 1;
            else if (compactPressure) idle=c==upload ? (urgent()?4:prolonged?6:8) : 1;
            if (ring.blocks.size()<=std::min(idle,floor)) continue;
            for (std::size_t i=ring.blocks.size();i-- > 0;) {
                const auto& b=ring.blocks[i];
                if (i==ring.current || b.last_used_frame>=limit ||
                    !scheduler.IsFree(b.buffer->LastTick())) continue;
                ring.blocks.erase(ring.blocks.begin()+i);
                if (i<ring.current) --ring.current;
                return blockSize;
            }
        }
        if (largest) {
            auto& cache=caches[chosen];
            cache.erase(cache.begin()+entry);
        }
        return largest;
    }
};
}
