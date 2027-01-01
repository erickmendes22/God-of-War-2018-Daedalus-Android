// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

// Runs compute shaders of the PlayStation 4's GPU on the CPU: 64 lanes in lockstep, as there.
// The functions themselves are written by gcn2cpp.py from the shader's own machine code.
#pragma once

#include <algorithm>
#include <bit>
#include <iterator>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>
#ifdef __aarch64__
#include <arm_neon.h>
#endif

namespace Gcn {

using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;
using s32 = std::int32_t;
using s64 = std::int64_t;

constexpr u32 VccLo = 106, M0 = 124, ExecLo = 126;

/// What a wave writes to a picture. The GPU has to put it there afterwards.
struct Texels {
    u32 sharp[4]; ///< the first words of the T#
    u64 written;  ///< lanes
    float value[64][4];
    u32 at[64][3];
};

/// One thread group: up to 4 waves share the memory.
struct GuestAccess {
    void* context{};
    u8* (*resolve)(void*,u64,u64,bool){};
};
struct Group {
    GuestAccess access{};
    u32 budget{};
    alignas(64) u8 empty[256]{};
    alignas(64) u32 lds[8192];
    u32 lds_dwords;
    u32 num_images; ///< in the order of the first store. Only groups of one wave may have any.
    bool is_lost;   ///< a texel was read that this group did not write, or there were too many
    Texels images[8];
};

struct Wave {
    alignas(64) u32 v[128][64];
    alignas(64) u32 m[64]; ///< exec as one word per lane
    u32 s[128];
    u32 scc;
    u32 quads; ///< a bit for every four lanes with an active one
    u32 pc;    ///< where to go on behind a barrier
    bool done;
    Group* group;

    u64 S64(u32 r) const {
        return u64{s[r]} | u64{s[r + 1]} << 32;
    }
    void SetS64(u32 r, u64 x) {
        s[r] = u32(x);
        s[r + 1] = u32(x >> 32);
    }
};

using Words64 = u32[64];

/// Pages of the tables read, for a check (null: nobody asks)
extern thread_local std::vector<u64>* g_table_pages;

#define GCN_LANES _Pragma("clang loop vectorize(assume_safety) interleave(enable)") for (u32 i = 0; i < 64; ++i)
#define GCN_SHARED __attribute__((noinline))
#define GCN_INLINE inline __attribute__((always_inline))

/// Bits to words of all ones or zeros
GCN_INLINE void Spread(u64 bits, u32* out) {
#ifdef __aarch64__
    static constexpr u32 weights[4] = {1, 2, 4, 8};
    const uint32x4_t w = vld1q_u32(weights);
    for (u32 k = 0; k < 16; ++k) {
        vst1q_u32(out + k * 4, vtstq_u32(vdupq_n_u32(u32(bits >> (k * 4)) & 15), w));
    }
#else
    for (u32 i = 0; i < 64; ++i) {
        out[i] = (bits >> i & 1) ? ~0u : 0u;
    }
#endif
}

/// Words of all ones or zeros to bits
GCN_INLINE u64 Gather(const u32* in) {
#ifdef __aarch64__
    static constexpr u8 weights[16] = {1, 2, 4, 8, 16, 32, 64, 128, 1, 2, 4, 8, 16, 32, 64, 128};
    const uint8x16_t w = vld1q_u8(weights);
    u64 bits = 0;
    for (u32 k = 0; k < 4; ++k) {
        const u32* p = in + k * 16;
        const uint16x8_t a = vcombine_u16(vmovn_u32(vld1q_u32(p)), vmovn_u32(vld1q_u32(p + 4)));
        const uint16x8_t b =
            vcombine_u16(vmovn_u32(vld1q_u32(p + 8)), vmovn_u32(vld1q_u32(p + 12)));
        const uint8x16_t c = vandq_u8(vcombine_u8(vmovn_u16(a), vmovn_u16(b)), w);
        bits |= (u64{vaddv_u8(vget_low_u8(c))} | u64{vaddv_u8(vget_high_u8(c))} << 8) << (k * 16);
    }
    return bits;
#else
    u64 bits = 0;
    for (u32 i = 0; i < 64; ++i) {
        bits |= u64{in[i] & 1} << i;
    }
    return bits;
#endif
}

GCN_INLINE void SetExec(Wave& w, u64 x) {
    w.SetS64(ExecLo, x);
    Spread(x, w.m);
    u64 q = (x | x >> 1 | x >> 2 | x >> 3) & 0x1111'1111'1111'1111ull;
    q = (q | q >> 3) & 0x0303'0303'0303'0303ull;
    q = (q | q >> 6) & 0x000f'000f'000f'000full;
    q = (q | q >> 12) & 0x0000'00ff'0000'00ffull;
    w.quads = u32(q | q >> 24) & 0xffff;
}

GCN_INLINE float F(u32 x) {
    return std::bit_cast<float>(x);
}
GCN_INLINE u32 B(float x) {
    return std::bit_cast<u32>(x);
}

// Operands: a register per lane or one value for all.
struct V {
    const u32* p;
    GCN_INLINE u32 operator[](u32 i) const {
        return p[i];
    }
};
struct C {
    u32 x;
    GCN_INLINE u32 operator[](u32) const {
        return x;
    }
};
/// With the signs changed: absolute value, then minus
template <typename T, bool Abs, bool Neg>
struct Mod {
    T t;
    GCN_INLINE u32 operator[](u32 i) const {
        u32 x = t[i];
        x = Abs ? x & 0x7fffffffu : x;
        return Neg ? x ^ 0x80000000u : x;
    }
};

template <typename A, typename Func>
GCN_SHARED void Op1(Wave& w, u32 d, A a, Func f) {
    u32* const out = w.v[d];
    const u32* const m = w.m;
    GCN_LANES { out[i] = (f(a[i]) & m[i]) | (out[i] & ~m[i]); }
}
template <typename A, typename T, typename Func>
GCN_SHARED void Op2(Wave& w, u32 d, A a, T b, Func f) {
    u32* const out = w.v[d];
    const u32* const m = w.m;
    GCN_LANES { out[i] = (f(a[i], b[i]) & m[i]) | (out[i] & ~m[i]); }
}
template <typename A, typename T, typename U, typename Func>
GCN_SHARED void Op3(Wave& w, u32 d, A a, T b, U c, Func f) {
    u32* const out = w.v[d];
    const u32* const m = w.m;
    GCN_LANES { out[i] = (f(a[i], b[i], c[i]) & m[i]) | (out[i] & ~m[i]); }
}
/// Compares: a bit per active lane
template <typename A, typename T, typename Func>
GCN_SHARED u64 Cmp(Wave& w, A a, T b, Func f) {
    alignas(64) Words64 r;
    const u32* const m = w.m;
    GCN_LANES { r[i] = (f(a[i], b[i]) ? ~0u : 0u) & m[i]; }
    return Gather(r);
}
/// The carry goes out to a mask
template <typename A, typename T, typename Func, typename Carry>
GCN_SHARED u64 OpCarry(Wave& w, u32 d, A a, T b, Func f, Carry carry) {
    alignas(64) Words64 r;
    u32* const out = w.v[d];
    const u32* const m = w.m;
    GCN_LANES {
        const u32 x = a[i], y = b[i];
        r[i] = (carry(x, y) ? ~0u : 0u) & m[i];
        out[i] = (f(x, y) & m[i]) | (out[i] & ~m[i]);
    }
    return Gather(r);
}
template <typename A, typename T>
GCN_SHARED void Select(Wave& w, u32 d, A a, T b, u64 mask) {
    alignas(64) Words64 sel;
    Spread(mask, sel);
    u32* const out = w.v[d];
    const u32* const m = w.m;
    GCN_LANES {
        const u32 x = (b[i] & sel[i]) | (a[i] & ~sel[i]);
        out[i] = (x & m[i]) | (out[i] & ~m[i]);
    }
}

// Arithmetic as the GPU does it
GCN_INLINE float MinF(float a, float b) { // the other one instead of a NaN
    return std::fmin(a,b);
}
GCN_INLINE float MaxF(float a, float b) {
    return std::fmax(a,b);
}
GCN_INLINE float Med3(float a, float b, float c) {
    return MaxF(MinF(a, b), MinF(MaxF(a, b), c));
}
GCN_INLINE float Clamp01(float x) {
    return MinF(MaxF(x, 0.0f), 1.0f);
}
GCN_INLINE float MulLegacy(float a, float b) {
    return a == 0.0f || b == 0.0f ? 0.0f : a * b;
}
GCN_INLINE s32 ToInt(float x) { // saturates, NaN is 0: what ARM does as well
#ifdef __aarch64__
    return vcvts_s32_f32(x);
#else
    return x != x ? 0 : x >= 2147483648.0f ? 0x7fffffff : x <= -2147483648.0f ? s32(0x80000000) : s32(x);
#endif
}
GCN_INLINE u32 ToUint(float x) {
#ifdef __aarch64__
    return vcvts_u32_f32(x);
#else
    return x != x || x <= 0.0f ? 0u : x >= 4294967296.0f ? ~0u : u32(x);
#endif
}

// Memory
struct Sharp {
    u8* base;
    u32 stride, records, word3;
    Sharp() = default;
    explicit Sharp(const Wave& w, u32 r)
        : base{reinterpret_cast<u8*>(w.S64(r) & 0xfff'ffffffffull)}, stride{w.s[r + 1] >> 16 & 0x3fff},
          records{w.s[r + 2]}, word3{w.s[r + 3]} {
        const auto address=reinterpret_cast<u64>(base);
        const u64 bytes=u64(records)*std::max(stride,1u);
        const auto& access=w.group->access;
        if (address>=0x100000 && bytes && access.resolve) {
            base=access.resolve(access.context,address,bytes,false);
            if (base) return;
            w.group->is_lost=true;
        }
        base=w.group->empty;
        records=0;
    }
    /// Null: outside
    template <bool IdxEn, bool OffEn>
    GCN_INLINE u8* At(u32 index, u32 voffset, u32 soffset, u32 offset, u32 size) const {
        const u32 inner = (OffEn ? voffset : 0) + offset;
        if (stride != 0 && IdxEn) {
            if (index >= records || u64{inner}+soffset+size>u64{records-index}*stride) {
                return nullptr;
            }
            return base + soffset + u64{index} * stride + inner;
        }
        const u64 bytes = stride != 0 ? u64{records} * stride : records;
        if (u64{inner} + soffset + size > bytes) {
            return nullptr;
        }
        return base + soffset + inner;
    }
};

/// The number that is left of a value in a picture of the T#'s format.
inline float Stored(const u32* sharp, u32 component, float x) {
    const u32 data = sharp[1] >> 20 & 63, number = sharp[1] >> 26 & 15;
    const auto rounded = [&](float low, float levels) {
        x = x == x ? std::min(std::max(x, low), 1.0f) : 0.0f;
        return std::nearbyintf(x * levels) / levels;
    };
    if (data == 10 || data == 1 || data == 3) {
        return number == 1 ? rounded(-1.0f, 127.0f) : number == 0 ? rounded(0.0f, 255.0f) : x;
    }
    if (data == 12 || data == 2 || data == 5) {
        return number == 1 ? rounded(-1.0f, 32767.0f) : number == 0 ? rounded(0.0f, 65535.0f) : x;
    }
    return x;
}

inline Texels* ImageOf(Wave& w, u32 rsrc) {
    Group& g = *w.group;
    for (u32 i = 0; i < g.num_images; ++i) {
        if (std::memcmp(g.images[i].sharp, &w.s[rsrc], sizeof(g.images[i].sharp)) == 0) {
            return &g.images[i];
        }
    }
    if (g.num_images == std::size(g.images)) {
        g.is_lost = true;
        return nullptr;
    }
    Texels& image = g.images[g.num_images++];
    std::memcpy(image.sharp, &w.s[rsrc], sizeof(image.sharp));
    image.written = 0;
    return &image;
}

inline void ImageStore(Wave& w, u32 data, u32 addr, u32 rsrc, u32 dmask) {
    Texels* const image = ImageOf(w, rsrc);
    if (!image) {
        return;
    }
    const u64 exec = w.S64(ExecLo);
    image->written |= exec;
    for (u32 i = 0; i < 64; ++i) {
        if (!(exec >> i & 1)) {
            continue;
        }
        for (u32 k = 0; k < 3; ++k) {
            image->at[i][k] = w.v[addr + k][i];
        }
        for (u32 k = 0, r = data; k < 4; ++k) {
            image->value[i][k] = dmask >> k & 1 ? F(w.v[r++][i]) : 0.0f;
        }
    }
}

inline void ImageLoad(Wave& w, u32 data, u32 addr, u32 rsrc, u32 dmask) {
    Texels* const image = ImageOf(w, rsrc);
    const u64 exec = w.S64(ExecLo);
    for (u32 i = 0; i < 64; ++i) {
        if (!(exec >> i & 1)) {
            continue;
        }
        // Only what the same thread has written before.
        const bool is_there = image && (image->written >> i & 1) &&
                              image->at[i][0] == w.v[addr][i] && image->at[i][1] == w.v[addr + 1][i] &&
                              image->at[i][2] == w.v[addr + 2][i];
        w.group->is_lost |= !is_there;
        for (u32 k = 0, r = data; k < 4; ++k) {
            if (dmask >> k & 1) {
                w.v[r++][i] = B(is_there ? Stored(image->sharp, k, image->value[i][k]) : 0.0f);
            }
        }
    }
}

#ifdef __aarch64__
/// The elements that the lanes ask for, if all active ones are inside of the buffer.
struct Elements {
    alignas(64) u32 index[64]; ///< the first one for inactive lanes
    u8* base;
    bool is_inside;
    bool is_row; ///< one after the other, the inactive lanes too

    GCN_INLINE Elements(const Wave& w, u32 addr, const Sharp& sharp, u32 offset)
        : base{sharp.base + offset} {
        static constexpr u32 steps[4] = {0, 1, 2, 3};
        const u32* const in = w.v[addr];
        const uint32x4_t first = vaddq_u32(vdupq_n_u32(in[0]), vld1q_u32(steps));
        uint32x4_t top = vdupq_n_u32(0), off = vdupq_n_u32(0);
        for (u32 i = 0; i < 64; i += 4) {
            const uint32x4_t x = vld1q_u32(in + i);
            const uint32x4_t active = vandq_u32(x, vld1q_u32(w.m + i));
            vst1q_u32(index + i, active);
            top = vmaxq_u32(top, active);
            off = vorrq_u32(off, veorq_u32(x, vaddq_u32(first, vdupq_n_u32(i))));
        }
        is_inside = sharp.stride != 0 && vmaxvq_u32(top) < sharp.records;
        is_row = vmaxvq_u32(off) == 0 && u64{in[0]} + 63 < sharp.records;
    }
};

GCN_INLINE void Put(u32* out, const u32* m, uint32x4_t x) {
    vst1q_u32(out, vbslq_u32(vld1q_u32(m), x, vld1q_u32(out)));
}

/// False: one lane after the other
template <u32 N>
GCN_INLINE bool LoadElements(Wave& w, u32 d, u32 addr, const Sharp& sharp, u32 offset) {
    const Elements at{w, addr, sharp, offset};
    if (!at.is_inside) {
        return false;
    }
    const u64 stride = sharp.stride;
    if (at.is_row && (stride == N * 4 || (stride == 16 && N == 3))) {
        const u8* p = at.base + at.index[0] * stride;
        if (!(w.m[0] & 1)) {
            p = at.base + u64{w.v[addr][0]} * stride;
        }
        for (u32 i = 0; i < 64; i += 4, p += 4 * stride) {
            const u32* const from = reinterpret_cast<const u32*>(p);
            const auto put = [&](const auto& x) {
                for (u32 k = 0; k < N; ++k) {
                    Put(w.v[d + k] + i, w.m + i, x.val[k]);
                }
            };
            if constexpr (N == 1) {
                Put(w.v[d] + i, w.m + i, vld1q_u32(from));
            } else if constexpr (N == 2) {
                put(vld2q_u32(from));
            } else if (stride == 16) {
                put(vld4q_u32(from));
            } else if constexpr (N == 3) {
                put(vld3q_u32(from));
            }
        }
        return true;
    }
    for (u32 i = 0; i < 64; i += 4) {
        const auto element = [&](u32 lane) {
            return reinterpret_cast<const u32*>(at.base + u64{at.index[i + lane]} * stride);
        };
        if constexpr (N == 1) {
            uint32x4_t x = vld1q_dup_u32(element(0));
            x = vld1q_lane_u32(element(1), x, 1);
            x = vld1q_lane_u32(element(2), x, 2);
            x = vld1q_lane_u32(element(3), x, 3);
            Put(w.v[d] + i, w.m + i, x);
        } else {
            const auto load = [&](u32 lane) {
                const u32* const p = element(lane);
                if constexpr (N == 4) {
                    return vld1q_u32(p);
                } else if constexpr (N == 3) {
                    return vcombine_u32(vld1_u32(p), vld1_dup_u32(p + 2));
                } else {
                    return vcombine_u32(vld1_u32(p), vdup_n_u32(0));
                }
            };
            const uint32x4_t e0 = load(0), e1 = load(1), e2 = load(2), e3 = load(3);
            const uint32x4x2_t a = vtrnq_u32(e0, e1), b = vtrnq_u32(e2, e3);
            const auto low = [](uint32x4_t x, uint32x4_t y) {
                return vcombine_u32(vget_low_u32(x), vget_low_u32(y));
            };
            const auto high = [](uint32x4_t x, uint32x4_t y) {
                return vcombine_u32(vget_high_u32(x), vget_high_u32(y));
            };
            Put(w.v[d] + i, w.m + i, low(a.val[0], b.val[0]));
            Put(w.v[d + 1] + i, w.m + i, low(a.val[1], b.val[1]));
            if constexpr (N >= 3) {
                Put(w.v[d + 2] + i, w.m + i, high(a.val[0], b.val[0]));
            }
            if constexpr (N == 4) {
                Put(w.v[d + 3] + i, w.m + i, high(a.val[1], b.val[1]));
            }
        }
    }
    return true;
}

template <u32 N>
GCN_INLINE bool StoreElements(Wave& w, u32 d, u32 addr, const Sharp& sharp, u32 offset) {
    const Elements at{w, addr, sharp, offset};
    if (!at.is_inside) {
        return false;
    }
    const u64 stride = sharp.stride;
    if (at.is_row && ~w.S64(ExecLo) == 0 && (stride == N * 4 || (stride == 16 && N == 3))) {
        u8* p = at.base + at.index[0] * stride;
        for (u32 i = 0; i < 64; i += 4, p += 4 * stride) {
            u32* const to = reinterpret_cast<u32*>(p);
            const auto lanes = [&](u32 k) { return vld1q_u32(w.v[d + k] + i); };
            if constexpr (N == 1) {
                vst1q_u32(to, lanes(0));
            } else if constexpr (N == 2) {
                const uint32x4x2_t x{{lanes(0), lanes(1)}};
                vst2q_u32(to, x);
            } else if constexpr (N == 4) {
                const uint32x4x4_t x{{lanes(0), lanes(1), lanes(2), lanes(3)}};
                vst4q_u32(to, x);
            } else if (stride == 12) {
                const uint32x4x3_t x{{lanes(0), lanes(1), lanes(2)}};
                vst3q_u32(to, x);
            } else {
                for (u32 k = 0; k < 4; ++k) { // the fourth word is somebody else's
                    to[k * 4] = w.v[d][i + k];
                    to[k * 4 + 1] = w.v[d + 1][i + k];
                    to[k * 4 + 2] = w.v[d + 2][i + k];
                }
            }
        }
        return true;
    }
    for (u64 left = w.S64(ExecLo); left != 0; left &= left - 1) {
        const u32 i = std::countr_zero(left);
        u32* const to = reinterpret_cast<u32*>(at.base + u64{at.index[i]} * stride);
        for (u32 k = 0; k < N; ++k) {
            to[k] = w.v[d + k][i];
        }
    }
    return true;
}
#endif

template <u32 N, bool IdxEn, bool OffEn>
GCN_SHARED void Load(Wave& w, u32 d, u32 addr, Sharp sharp, u32 soffset, u32 offset) {
#ifdef __aarch64__
    if constexpr (IdxEn && !OffEn) {
        if (LoadElements<N>(w, d, addr, sharp, soffset + offset)) {
            return;
        }
    }
#endif
    alignas(64) Words64 at[2]; // may be among the targets
    std::memcpy(at[0], w.v[addr], sizeof(at[0]));
    std::memcpy(at[1], w.v[addr + 1], sizeof(at[1]));
    for (u64 left = w.S64(ExecLo); left != 0; left &= left - 1) {
        const u32 i = std::countr_zero(left);
        const u32 index = IdxEn ? at[0][i] : 0;
        const u32 voffset = OffEn ? at[IdxEn][i] : 0;
        u32 x[N]{};
        if (const u8* p = sharp.At<IdxEn, OffEn>(index, voffset, soffset, offset, N * 4)) {
            std::memcpy(x, p, sizeof(x));
        }
        for (u32 k = 0; k < N; ++k) {
            w.v[d + k][i] = x[k];
        }
    }
}
template <u32 N, bool IdxEn, bool OffEn>
GCN_SHARED void Store(Wave& w, u32 d, u32 addr, Sharp sharp, u32 soffset, u32 offset) {
#ifdef __aarch64__
    if constexpr (IdxEn && !OffEn) {
        if (StoreElements<N>(w, d, addr, sharp, soffset + offset)) {
            return;
        }
    }
#endif
    for (u64 left = w.S64(ExecLo); left != 0; left &= left - 1) {
        const u32 i = std::countr_zero(left);
        const u32 index = IdxEn ? w.v[addr][i] : 0;
        const u32 voffset = OffEn ? w.v[addr + IdxEn][i] : 0;
        if (u8* p = sharp.At<IdxEn, OffEn>(index, voffset, soffset, offset, N * 4)) {
            u32 x[N];
            for (u32 k = 0; k < N; ++k) {
                x[k] = w.v[d + k][i];
            }
            std::memcpy(p, x, sizeof(x));
        }
    }
}

GCN_INLINE u32 BfeI(u32 x, u32 y, u32 z) {
    const u32 bits = z & 31;
    return bits == 0 ? 0u : u32(s32(x >> (y & 31) << (32 - bits)) >> (32 - bits));
}

/// Addresses the game never uses: a table that is not there.
GCN_INLINE bool IsNowhere(u64 address) {
    return address < 0x100000 || address >= 0x100'0000'0000ull;
}

template <u32 N>
void LoadTable(Wave& w, u32 d, u64 base, u32 offset) {
    const u64 address = (base & 0xffff'fffffffcull) + offset;
    if (IsNowhere(address)) {
        std::memset(&w.s[d], 0, N * 4);
    } else {
        const auto& access=w.group->access;
        const auto* src=access.resolve ? access.resolve(access.context,address,N*4,true) : nullptr;
        if (!src) {
            w.group->is_lost=true;
            std::memset(&w.s[d],0,N*4);
            return;
        }
        std::memcpy(&w.s[d],src,N*4);
        if (g_table_pages) [[unlikely]] {
            g_table_pages->push_back(address >> 12);
            g_table_pages->push_back((address + N * 4 - 1) >> 12);
        }
    }
}

/// Every lane takes the value of another one of its 32; inactive ones give 0.
inline GCN_SHARED void Swizzle(Wave& w, u32 d, u32 src, u32 and_mask, u32 or_mask, u32 xor_mask) {
    alignas(64) Words64 x;
    GCN_LANES { x[i] = w.v[src][i] & w.m[i]; }
    for (u32 i = 0; i < 64; ++i) {
        const u32 from = (((i & and_mask) | or_mask) ^ xor_mask) + (i & 32);
        w.v[d][i] = w.m[i] ? x[from] : w.v[d][i];
    }
}

template <u32 N>
GCN_SHARED void LoadConst(Wave& w, u32 d, Sharp sharp, u32 offset) {
    const u64 bytes = sharp.stride != 0 ? u64{sharp.records} * sharp.stride : sharp.records;
    for (u32 k = 0; k < N; ++k) {
        u32 x = 0;
        if (u64{offset} + k * 4 + 4 <= bytes) {
            std::memcpy(&x, sharp.base + offset + k * 4, 4);
        }
        w.s[d + k] = x;
    }
}

template <u32 Words, u32 Num>
GCN_SHARED void LdsRead(Wave& w, u32 d, u32 addr, u32 offset0, u32 offset1) {
    const u32 offsets[2] = {offset0, offset1};
    const Group& group = *w.group;
    alignas(64) Words64 at; // the address register may be one of the targets
    std::memcpy(at, w.v[addr], sizeof(at));
    for (u64 left = w.S64(ExecLo); left != 0; left &= left - 1) {
        const u32 i = std::countr_zero(left);
        for (u32 n = 0; n < Num; ++n) {
            const u32 word = (at[i] + offsets[n]) >> 2;
            for (u32 k = 0; k < Words; ++k) {
                w.v[d + n * Words + k][i] = word + k < group.lds_dwords ? group.lds[word + k] : 0;
            }
        }
    }
}
template <u32 Words, u32 Num>
GCN_SHARED void LdsWrite(Wave& w, u32 addr, u32 src0, u32 src1, u32 offset0, u32 offset1) {
    const u32 offsets[2] = {offset0, offset1}, sources[2] = {src0, src1};
    Group& group = *w.group;
    for (u64 left = w.S64(ExecLo); left != 0; left &= left - 1) {
        const u32 i = std::countr_zero(left);
        for (u32 n = 0; n < Num; ++n) {
            const u32 word = (w.v[addr][i] + offsets[n]) >> 2;
            for (u32 k = 0; k < Words; ++k) {
                if (word + k < group.lds_dwords) {
                    group.lds[word + k] = w.v[sources[n] + k][i];
                }
            }
        }
    }
}
template <typename Func>
GCN_SHARED void LdsAtomic(Wave& w, s32 d, u32 addr, u32 src, u32 offset, Func f) {
    Group& group = *w.group;
    for (u64 left = w.S64(ExecLo); left != 0; left &= left - 1) {
        const u32 i = std::countr_zero(left);
        const u32 word = (w.v[addr][i] + offset) >> 2;
        u32 old = 0;
        if (word < group.lds_dwords) {
            old = group.lds[word];
            group.lds[word] = f(old, w.v[src][i]);
        }
        if (d >= 0) {
            w.v[d][i] = old;
        }
    }
}
/// How many of the mask's lanes stand before this one
template <bool High, typename A>
GCN_SHARED void Mbcnt(Wave& w, u32 d, u32 mask, A a) {
    for (u64 left = w.S64(ExecLo); left != 0; left &= left - 1) {
        const u32 i = std::countr_zero(left);
        const u32 lanes = High ? (i < 32 ? 0u : (1u << (i - 32)) - 1) : (i < 32 ? (1u << i) - 1 : ~0u);
        w.v[d][i] = a[i] + std::popcount(mask & lanes);
    }
}

// Four lanes at once: gcn2cpp.py puts operations that follow each other into one loop over them, so
// that what they hand on to each other stays in the processor's registers.
using U4 = u32 __attribute__((ext_vector_type(4)));
using S4 = s32 __attribute__((ext_vector_type(4)));
using F4 = float __attribute__((ext_vector_type(4)));

#define GCN_QUADS(w)                                                                               \
    for (u32 quads_left = (w).quads, i = 0;                                                        \
         quads_left != 0 && (i = u32(std::countr_zero(quads_left)) * 4, true);                     \
         quads_left &= quads_left - 1)

GCN_INLINE F4 AsF(U4 x) {
    return std::bit_cast<F4>(x);
}
GCN_INLINE S4 AsS(U4 x) {
    return std::bit_cast<S4>(x);
}
GCN_INLINE U4 AsU(F4 x) {
    return std::bit_cast<U4>(x);
}
GCN_INLINE U4 AsU(S4 x) { // a comparison's result as well
    return std::bit_cast<U4>(x);
}
GCN_INLINE U4 Dup(u32 x) {
    return U4(x);
}
GCN_INLINE U4 Get(const u32* lanes, u32 i) {
    U4 x;
    std::memcpy(&x, lanes + i, sizeof(x));
    return x;
}
GCN_INLINE U4 Blend(U4 mask, U4 yes, U4 no) {
    return (yes & mask) | (no & ~mask);
}
GCN_INLINE void Keep(u32* lanes, u32 i, U4 m, U4 x) {
    x = Blend(m, x, Get(lanes, i));
    std::memcpy(lanes + i, &x, sizeof(x));
}
/// Four bits of a mask as words of all ones or zeros
GCN_INLINE U4 MaskOf(u64 bits, u32 i) {
    constexpr U4 weights{1, 2, 4, 8};
    return AsU((U4(u32(bits >> i)) & weights) != 0);
}
GCN_INLINE bool Any(U4 mask) {
#ifdef __aarch64__
    return vget_lane_u64(vreinterpret_u64_u16(vmovn_u32(mask)), 0) != 0;
#else
    return __builtin_reduce_or(mask) != 0;
#endif
}
GCN_INLINE u64 BitsOf(U4 mask, u32 i) {
    constexpr U4 weights{1, 2, 4, 8};
    return u64{__builtin_reduce_or(mask & weights)} << i;
}
GCN_INLINE F4 MinF(F4 a, F4 b) {
    return F4{MinF(a[0],b[0]), MinF(a[1],b[1]), MinF(a[2],b[2]), MinF(a[3],b[3])};
}
GCN_INLINE F4 MaxF(F4 a, F4 b) {
    return F4{MaxF(a[0],b[0]), MaxF(a[1],b[1]), MaxF(a[2],b[2]), MaxF(a[3],b[3])};
}
GCN_INLINE F4 Rcp4(F4 x) {
#ifdef __aarch64__
    float32x4_t e = vrecpeq_f32(x);
    e = vmulq_f32(e, vrecpsq_f32(x, e));
    return vmulq_f32(e, vrecpsq_f32(x, e));
#else
    return 1.0f / x;
#endif
}
GCN_INLINE F4 Rsq4(F4 x) {
#ifdef __aarch64__
    float32x4_t e = vrsqrteq_f32(x);
    e = vmulq_f32(e, vrsqrtsq_f32(vmulq_f32(x, e), e));
    return vmulq_f32(e, vrsqrtsq_f32(vmulq_f32(x, e), e));
#else
    return 1.0f / __builtin_elementwise_sqrt(x);
#endif
}
GCN_INLINE U4 ToUint4(F4 x) {
#ifdef __aarch64__
    return vcvtq_u32_f32(x);
#else
    return U4{ToUint(x[0]), ToUint(x[1]), ToUint(x[2]), ToUint(x[3])};
#endif
}

/// A buffer for the elements that the lanes number themselves
struct Buffer {
    Sharp sharp;
    u32 soffset, offset;
    u8* base;
    u32 records; ///< 0: every access goes the long way
    u32 wide;    ///< how many elements have 16 bytes that belong to the buffer

    Buffer() = default;
    GCN_INLINE Buffer(Sharp sharp_, u32 soffset_, u32 offset_)
        : sharp{sharp_}, soffset{soffset_}, offset{offset_}, base{sharp_.base + soffset_ + offset_},
          records{sharp_.stride != 0 ? sharp_.records : 0},
          wide{soffset_ + offset_ + 16 <= sharp_.stride || records == 0 ? records : records - 1} {}
};

/// No byte belongs to both
GCN_INLINE bool IsApart(const Buffer& a, const Buffer& b) {
    const auto end = [](const Buffer& x) {
        return x.sharp.base + u64{x.sharp.records} * std::max(x.sharp.stride, 1u) + x.soffset;
    };
    return end(a) <= b.sharp.base || end(b) <= a.sharp.base;
}

template <u32 N>
struct Quad {
    U4 v[N];
};

template <u32 N>
GCN_SHARED Quad<N> LoadSlowly(const Buffer& b, U4 index, U4 m) {
    Quad<N> r{};
    for (u32 l = 0; l < 4; ++l) {
        const u8* const p = m[l] ? b.sharp.At<true, false>(index[l], 0, b.soffset, b.offset, N * 4)
                                 : nullptr;
        for (u32 k = 0; p && k < N; ++k) {
            u32 x;
            std::memcpy(&x, p + k * 4, 4);
            r.v[k][l] = x;
        }
    }
    return r;
}

template <u32 N>
GCN_INLINE Quad<N> LoadQuad(const Buffer& b, U4 index, U4 m) {
#ifdef __aarch64__
    const uint64x2_t at = vreinterpretq_u64_u32(index & m);
    const u64 low = vgetq_lane_u64(at, 0), high = vgetq_lane_u64(at, 1);
    const u32 i0 = u32(low), i1 = u32(low >> 32), i2 = u32(high), i3 = u32(high >> 32);
    const u32 end = u64(b.soffset)+b.offset+std::max(4u*N, N>=3 ? 16u : 0u)<=b.sharp.stride ? b.records : 0;
    if ((i0 < end) & (i1 < end) & (i2 < end) & (i3 < end)) [[likely]] {
        const u64 stride = b.sharp.stride;
        const auto from = [&](u32 k) { return reinterpret_cast<const u32*>(b.base + k * stride); };
        if constexpr (N == 1) {
            uint32x4_t x = vld1q_dup_u32(from(i0));
            x = vld1q_lane_u32(from(i1), x, 1);
            x = vld1q_lane_u32(from(i2), x, 2);
            x = vld1q_lane_u32(from(i3), x, 3);
            return {{x}};
        } else if constexpr (N == 2) {
            const uint32x4_t a = vcombine_u32(vld1_u32(from(i0)), vld1_u32(from(i1)));
            const uint32x4_t c = vcombine_u32(vld1_u32(from(i2)), vld1_u32(from(i3)));
            return {{vuzp1q_u32(a, c), vuzp2q_u32(a, c)}};
        } else {
            const uint32x4_t e0 = vld1q_u32(from(i0)), e1 = vld1q_u32(from(i1));
            const uint32x4_t e2 = vld1q_u32(from(i2)), e3 = vld1q_u32(from(i3));
            const auto t0 = vreinterpretq_u64_u32(vtrn1q_u32(e0, e1));
            const auto t1 = vreinterpretq_u64_u32(vtrn2q_u32(e0, e1));
            const auto t2 = vreinterpretq_u64_u32(vtrn1q_u32(e2, e3));
            const auto t3 = vreinterpretq_u64_u32(vtrn2q_u32(e2, e3));
            Quad<N> r;
            r.v[0] = vreinterpretq_u32_u64(vtrn1q_u64(t0, t2));
            r.v[1] = vreinterpretq_u32_u64(vtrn1q_u64(t1, t3));
            r.v[2] = vreinterpretq_u32_u64(vtrn2q_u64(t0, t2));
            if constexpr (N == 4) {
                r.v[3] = vreinterpretq_u32_u64(vtrn2q_u64(t1, t3));
            }
            return r;
        }
    }
#endif
    return LoadSlowly<N>(b, index, m);
}

/// Twelve words from the one with this number on: the rows of a matrix, read one by one by the shader
GCN_INLINE Quad<12> LoadRow(const Buffer& b, U4 index, U4 m) {
    Quad<12> r;
#ifdef __aarch64__
    const uint64x2_t at = vreinterpretq_u64_u32(index & m);
    const u64 low = vgetq_lane_u64(at, 0), high = vgetq_lane_u64(at, 1);
    const u32 i0 = u32(low), i1 = u32(low >> 32), i2 = u32(high), i3 = u32(high >> 32);
    const u32 end = !b.offset && !b.soffset && b.records >= 12 ? b.records - 11 : 0;
    if ((b.sharp.stride == 4) & (i0 < end) & (i1 < end) & (i2 < end) & (i3 < end)) [[likely]] {
        const u32* const p = reinterpret_cast<const u32*>(b.base);
        for (u32 k = 0; k < 12; k += 4) {
            const uint32x4_t e0 = vld1q_u32(p + i0 + k), e1 = vld1q_u32(p + i1 + k);
            const uint32x4_t e2 = vld1q_u32(p + i2 + k), e3 = vld1q_u32(p + i3 + k);
            const auto t0 = vreinterpretq_u64_u32(vtrn1q_u32(e0, e1));
            const auto t1 = vreinterpretq_u64_u32(vtrn2q_u32(e0, e1));
            const auto t2 = vreinterpretq_u64_u32(vtrn1q_u32(e2, e3));
            const auto t3 = vreinterpretq_u64_u32(vtrn2q_u32(e2, e3));
            r.v[k] = vreinterpretq_u32_u64(vtrn1q_u64(t0, t2));
            r.v[k + 1] = vreinterpretq_u32_u64(vtrn1q_u64(t1, t3));
            r.v[k + 2] = vreinterpretq_u32_u64(vtrn2q_u64(t0, t2));
            r.v[k + 3] = vreinterpretq_u32_u64(vtrn2q_u64(t1, t3));
        }
        return r;
    }
#endif
    for (u32 k = 0; k < 12; ++k) {
        r.v[k] = LoadQuad<1>(b, index + k, m).v[0];
    }
    return r;
}

template <u32 N>
GCN_SHARED void StoreSlowly(const Buffer& b, U4 index, U4 m, const Quad<N>& x) {
    for (u32 l = 0; l < 4; ++l) {
        u8* const p = m[l] ? b.sharp.At<true, false>(index[l], 0, b.soffset, b.offset, N * 4)
                           : nullptr;
        for (u32 k = 0; p && k < N; ++k) {
            const u32 word = x.v[k][l];
            std::memcpy(p + k * 4, &word, 4);
        }
    }
}

template <u32 N>
GCN_INLINE void StoreQuad(const Buffer& b, U4 index, U4 m, const Quad<N>& x) {
#ifdef __aarch64__
    const uint64x2_t at = vreinterpretq_u64_u32(index | ~m); // inactive: never inside
    const u64 low = vgetq_lane_u64(at, 0), high = vgetq_lane_u64(at, 1);
    const u32 i0 = u32(low), i1 = u32(low >> 32), i2 = u32(high), i3 = u32(high >> 32);
    const u32 end = u64(b.soffset)+b.offset+4u*N<=b.sharp.stride ? b.records : 0;
    if ((i0 < end) & (i1 < end) & (i2 < end) & (i3 < end)) [[likely]] {
        const u64 stride = b.sharp.stride;
        const auto to = [&](u32 k) { return reinterpret_cast<u32*>(b.base + k * stride); };
        if constexpr (N == 1) {
            vst1q_lane_u32(to(i0), x.v[0], 0);
            vst1q_lane_u32(to(i1), x.v[0], 1);
            vst1q_lane_u32(to(i2), x.v[0], 2);
            vst1q_lane_u32(to(i3), x.v[0], 3);
        } else {
            const auto e01 = vreinterpretq_u64_u32(vzip1q_u32(x.v[0], x.v[1]));
            const auto e23 = vreinterpretq_u64_u32(vzip2q_u32(x.v[0], x.v[1]));
            const auto word = [](u32* p) { return reinterpret_cast<uint64_t*>(p); };
            if constexpr (N == 4) {
                const auto f01 = vreinterpretq_u64_u32(vzip1q_u32(x.v[2], x.v[3]));
                const auto f23 = vreinterpretq_u64_u32(vzip2q_u32(x.v[2], x.v[3]));
                vst1q_u64(word(to(i0)), vtrn1q_u64(e01, f01));
                vst1q_u64(word(to(i1)), vtrn2q_u64(e01, f01));
                vst1q_u64(word(to(i2)), vtrn1q_u64(e23, f23));
                vst1q_u64(word(to(i3)), vtrn2q_u64(e23, f23));
            } else {
                const auto put = [&]<int L>(u32* p, uint64x2_t two) {
                    vst1q_lane_u64(word(p), two, L & 1);
                    if constexpr (N == 3) {
                        vst1q_lane_u32(p + 2, x.v[2], L);
                    }
                };
                put.template operator()<0>(to(i0), e01);
                put.template operator()<1>(to(i1), e01);
                put.template operator()<2>(to(i2), e23);
                put.template operator()<3>(to(i3), e23);
            }
        }
        return;
    }
#endif
    StoreSlowly<N>(b, index, m, x);
}

} // namespace Gcn
