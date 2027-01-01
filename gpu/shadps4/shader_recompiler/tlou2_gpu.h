// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <cstddef>
#include <cstdlib>
#include <span>
#include <atomic>
#include <cstdio>

namespace Shader::Tlou2 {
inline constexpr std::uint64_t ResolveHash = 0x62739333b205bedfULL;
constexpr bool HdrConsumer(std::uint64_t hash) {
    return hash == 0xf74ff20b25ba2971ULL || hash == 0x627393331dab8ef9ULL ||
           hash == ResolveHash;
}
constexpr bool ResolveShape(unsigned width, unsigned height, unsigned depth,
                            unsigned levels, unsigned layers, unsigned samples) {
    return width == 1280 && height == 720 && depth == 1 &&
           levels == 1 && layers == 1 && samples == 1;
}
inline bool Enabled() {
    static const bool active = [] {
        const char* value = std::getenv("DAEDALUS_TLOU2_GPU");
        return value && value[0] == '1' && !value[1];
    }();
    return active;
}

// Identify the unfinished boot packet even if the presentation counters never advance.
struct TlouBootPacket {
    const char* kind;
    unsigned id{};
    explicit TlouBootPacket(const char* label) : kind(label) {
        static std::atomic<unsigned> count{};
        if (!Enabled() || count.load(std::memory_order_relaxed)>=32) return;
        id=count.fetch_add(1,std::memory_order_relaxed)+1;
        std::fprintf(stderr,"TLOU2 record %u %s begin\n",id,kind);
    }
    ~TlouBootPacket() {
        if (id) std::fprintf(stderr,"TLOU2 record %u %s end\n",id,kind);
    }
};

// Only pipeline selection owns the command stream. Compiler workers and
// diagnostic replays must not submit or wait on their own work.
struct SrtScope {
    using Read = bool(*)(void*,uint64_t,uint64_t);
    using Snapshot = bool(*)(void*,uint64_t,void*,uint64_t);
    void* owner;
    Read read;
    Snapshot snapshot;
    SrtScope* previous;
    static inline thread_local SrtScope* current=nullptr;
    SrtScope(void* context,Read callback,Snapshot capture=nullptr)
        :owner(context),read(callback),snapshot(capture),previous(current) {
        if (Enabled()) current=this;
    }
    ~SrtScope() { current=previous; }
    SrtScope(const SrtScope&)=delete;
    static bool TrySnapshot(uint64_t address,void* dst,uint64_t size) {
        constexpr uint64_t limit=1ull<<40;
        return current && current->snapshot && dst && address && size &&
            address<limit && size<=limit-address &&
            current->snapshot(current->owner,address,dst,size);
    }
    static bool Before(uint64_t address,uint64_t size) {
        constexpr uint64_t limit=1ull<<40;
        if (!current) return true;
        if (!address || !size || address>=limit || size>limit-address) return false;
        return current->read(current->owner,address,size);
    }
};

inline bool OrderedFences() {
    static const bool enabled=[] {
        const char* setting=std::getenv("TLOU2_GPU_FENCES");
        return Enabled() && (!setting || setting[0]!='0');
    }();
    return enabled;
}

// A sampled texture and a render target can describe the same pixels but reserve
// different numbers of complete tile rows for the same single visible surface. Never enlarge
// the tracked range or copy the extra rows into the existing Vulkan image.
template<class Info>
constexpr bool SurfacePaddingAlias(const Info& a, const Info& b) {
    const auto valid = [](const Info& x) {
        if (x.type != decltype(x.type)::Color2D ||
            (x.tile_mode != decltype(x.tile_mode)::Display2DThin &&
             x.tile_mode != decltype(x.tile_mode)::Thin2DThin &&
             x.tile_mode != decltype(x.tile_mode)::Thin1DThin &&
             x.tile_mode != decltype(x.tile_mode)::Display1DThin) ||
            x.props.is_block || x.props.is_volume || x.props.is_depth || x.props.has_stencil ||
            x.props.is_pow2 || x.num_samples != 1 || x.resources.levels != 1 ||
            x.resources.layers != 1 || x.size.depth != 1 || !x.size.width || !x.size.height ||
            x.pitch < x.size.width || (x.num_bits < 8 || x.num_bits > 128 || (x.num_bits & (x.num_bits-1)))) return false;
        const uint64_t row = uint64_t(x.pitch) * (x.num_bits / 8);
        if (x.guest_size % row) return false;
        const uint64_t rows = x.guest_size / row;
        // Accept only hardware row alignments, not arbitrary larger allocations.
        for (uint64_t align = 8; align <= 256; align *= 2)
            if (rows == ((uint64_t(x.size.height) + align - 1) & ~(align - 1))) return true;
        return false;
    };
    return a.guest_address && a.guest_address == b.guest_address &&
           a.guest_size != b.guest_size && a.pixel_format == b.pixel_format &&
           a.size == b.size && a.pitch == b.pitch && a.num_bits == b.num_bits &&
           a.alt_tile == b.alt_tile && a.bank_swizzle == b.bank_swizzle &&
           a.tile_mode == b.tile_mode && a.array_mode == b.array_mode && valid(a) && valid(b);
}

// A 2D alias of a volume is not the volume, even with equal row pitch.
// Small mip views and compressed images still use normal overlap resolution.
template<class Info>
constexpr bool SeparateAllocation(const Info& want,const Info& have) {
    if (!have.guest_size || want.guest_size/2 < have.guest_size) return false;
    if (want.props.is_volume && !have.props.is_volume) return true;
    return !want.props.is_block && !have.props.is_block &&
           (want.size.width/2 >= have.size.width || want.size.height/2 >= have.size.height);
}

constexpr bool KeepHistory(bool sampled,bool valid,uint64_t now,uint64_t last) {
    return sampled && valid && last<=now && now-last<=1;
}

// Keep the comparison bits intact when a face also performs REPLACE.
constexpr uint32_t MergeStencil(uint32_t test,uint32_t op,uint32_t compare,uint32_t write) {
    return ((test & compare) | (op & write & ~compare)) & 255u;
}

constexpr uint32_t ArrayExtent(uint32_t layers,uint32_t first,uint32_t last) {
    if (layers<1024 || first>=layers || last>=layers) return layers;
    return (first>last?first:last)+1;
}

// Full depth interval, uncompressed Z mask. Use the same bits for reads and fills.
// Conservative Android limit for indirect compute, independent of producer hash.
// Check axes first to avoid overflow of the 64-bit product.
constexpr bool SafeDispatch(uint32_t x, uint32_t y, uint32_t z) {
    return x && y && z && x <= 65535 && y <= 65535 && z <= 65535 &&
           uint64_t(x) * y * z <= (1ull << 22);
}
inline constexpr uint32_t FullDepth = 0xfffc000fu;
constexpr bool FogShader(uint64_t hash) {
    return uint32_t(hash >> 32) == 0x68c5b04eu;
}

// Use the draw's immutable snapshot. Never dereference the guest list here.
constexpr bool InvalidList(uint64_t hash, std::size_t user_words, std::span<const uint32_t> flat) {
    return uint32_t(hash) == 0x4418b57bu && user_words >= 2 &&
           flat.size() > 16 && flat[16] > 128;
}
} // namespace Shader::Tlou2
