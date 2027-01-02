// SPDX-FileCopyrightText: Copyright 2025 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <cstring>
#include <span>
#include <bit>
#include <algorithm>
#include "shader_recompiler/tlou2_gpu.h"
#include "common/types.h"
#include "shader_recompiler/ir/type.h"
#include "video_core/amdgpu/resource.h"

#include <boost/container/static_vector.hpp>

namespace Shader {

static constexpr u32 NUM_USER_DATA_REGS = 16;
static constexpr u32 NUM_IMAGES = 96;
static constexpr u32 NUM_BUFFERS = 64;
static constexpr u32 NUM_SAMPLERS = 32;
static constexpr u32 NUM_FMASKS = 8;

using SharpLocation = u16;

constexpr SharpLocation UNKNOWN_LOCATION = std::numeric_limits<u16>::max();

template <typename T>
struct SharpFetch {
    static constexpr std::size_t N = sizeof(T) / sizeof(u32);
    static_assert(N <= 8);

    std::array<u32, N> immediates;
    std::array<SharpLocation, N> offsets;
    std::array<u32, N> clear_masks{};
    u8 load_mask;

    bool operator==(const SharpFetch&) const = default;

    template <u32 num_dwords = N>
        requires(num_dwords <= N)
    constexpr bool Fetch(std::span<const u32> flatbuf, T* out) const {
        u8 mask = load_mask;
        for (u32 i = 0; i < num_dwords; i++) {
            if (((load_mask >> i)&1) && (offsets[i] == UNKNOWN_LOCATION || offsets[i]>=flatbuf.size())) {
                return false;
            }
        }
        std::array<u32, num_dwords> out_dw;
        for (u32 i = 0; i < num_dwords; i++) {
            out_dw[i] = ((mask & 1) ? flatbuf[offsets[i]] : immediates[i]) & ~clear_masks[i];
            mask >>= 1;
        }
        std::memcpy(out, out_dw.data(), sizeof(out_dw));
        return true;
    }
};

enum class SharpFetchPostOp : u8 {
    None,
    // For buffers
    BitwiseOrDw1WithImm,
    OffsetByProgramBase,
    // For images,
    ConvertCubeTo2DArray,
    BitwiseAndDw1WithImm,
    // For samplers
    DisableAnisoIfSingleLod,
    ForceRepeatXyzClamp,
    ForceLastTexelXyClamp,
    ClearAnisoRatioAndThreshold,
    // A scalar-memory pointer, not a native V# descriptor.
    RawSrtPointer,
    // Two independently snapshotted ADDR64 bases (VGPR absolute/V#).
    RawSrtSumPointer,
};

enum class BufferType : u8 {
    Guest,
    Flatbuf,
    BdaPagetable,
    FaultBuffer,
    GdsBuffer,
    SharedMemory,
    ClipPlanes,
};

struct BufferResource {
    SharpFetch<AmdGpu::Buffer> sharp_fetch{};
    IR::Type used_types{};
    BufferType buffer_type{};
    bool is_written{};
    bool is_formatted{};
    SharpFetchPostOp post_op{};
    u32 post_op_dw1_mask{};

    bool IsSpecial() const noexcept {
        return buffer_type != BufferType::Guest;
    }

    constexpr AmdGpu::Buffer GetSharp(const auto& info) const noexcept {
        AmdGpu::Buffer buffer;
        if (!sharp_fetch.Fetch(info.FlatUserData(), &buffer)) {
            return AmdGpu::Buffer::Null();
        }
        if (post_op == SharpFetchPostOp::RawSrtSumPointer) {
            std::array<u32,4> raw{};
            std::memcpy(raw.data(),&buffer,sizeof(raw));
            // VGPR high is a full 32-bit address word; the V# high uses
            // only the low 16 bits in ADDR64 (40-bit guest aperture).
            if ((raw[1]&0xffffff00u) || (raw[3]&0xff00u)) return AmdGpu::Buffer::Null();
            const u64 va=(u64(raw[1])<<32)|raw[0];
            const u64 vb=(u64(raw[3]&0xff)<<32)|raw[2];
            const u64 base=va+vb,bytes=post_op_dw1_mask;
            if (!base || (base&3) || !bytes || bytes>(64u<<20) ||
                base>=(1ull<<40) || bytes>(1ull<<40)-base)
                return AmdGpu::Buffer::Null();
            buffer={};
            buffer.base_address=base;
            buffer.num_records=bytes;
        } else if (post_op == SharpFetchPostOp::RawSrtPointer) {
            // GCN scalar pointers carry a 48-bit address. V# supports 40 bits;
            // reject rather than truncate an address outside that aperture.
            const auto flat = info.FlatUserData();
            const auto hi_slot = sharp_fetch.offsets[1];
            const u32 high=(sharp_fetch.load_mask & 2)
                ? flat[hi_slot] : sharp_fetch.immediates[1];
            const u32 invalid_high_mask=post_op_dw1_mask?post_op_dw1_mask:0xff00u;
            if ((high & invalid_high_mask) || !buffer.base_address || (buffer.base_address & 3u)) {
                return AmdGpu::Buffer::Null();
            }
        } else if (post_op == SharpFetchPostOp::BitwiseOrDw1WithImm) {
            reinterpret_cast<u32*>(&buffer)[1] |= post_op_dw1_mask;
        } else if (post_op == SharpFetchPostOp::OffsetByProgramBase) {
            buffer.base_address += info.ProgramBase();
        }
        if (!buffer.Valid()) {
            return AmdGpu::Buffer::Null();
        }
        return buffer;
    }
};
using BufferResourceList = boost::container::static_vector<BufferResource, NUM_BUFFERS>;

enum class MipStorageFallbackMode : u16 {
    None,
    DynamicIndex,
    ConstantIndex,
};

// Byte offsets, except for the slots in the flattened per-draw snapshot.
struct GowImageTable {
    u32 offset{};
    u16 stride{};
    u16 pointer{};
    u16 flat{};
    u8 count{};
    bool buffer{};
    // Separate SRT loads are not guaranteed to have adjacent flat slots.
    // UNKNOWN_LOCATION keeps the legacy contiguous representation.
    std::array<u16,3> pointer_tail{UNKNOWN_LOCATION,UNKNOWN_LOCATION,UNKNOWN_LOCATION};
    u32 PointerWord(u32 word) const noexcept {
        if (!word) return pointer;
        return pointer_tail[word-1]==UNKNOWN_LOCATION ? u32(pointer)+word : pointer_tail[word-1];
    }
    bool PointerFits(u32 limit) const noexcept {
        for (u32 i=0;i<(buffer?4u:2u);++i)
            if (PointerWord(i)>=limit) return false;
        return true;
    }
    bool operator==(const GowImageTable&) const = default;
};

// Renderer installs a read-only validation hook before submitting draws.
// Without it (offline IR tests) only structural validation is possible.
using TableImageValidator = bool (*)(const AmdGpu::Image&, bool storage);
inline std::atomic<TableImageValidator> g_tlou2_table_image_valid{nullptr};

struct ImageResource {
    SharpFetch<AmdGpu::Image> sharp_fetch{};
    bool is_depth{};
    bool is_atomic{};
    bool is_array{};
    bool is_written{};
    bool is_r128{};
    /// gow3: read other than by normalized sampling without offsets (texel loads, size
    /// queries, offsets): needs the native-size image, not a reduced scene proxy.
    bool needs_native{};
    u8 constant_mip_index{};
    MipStorageFallbackMode mip_fallback_mode{};
    SharpFetchPostOp post_op{};
    u32 post_op_dw1_mask{};

    GowImageTable table{};
    bool is_cube_table{};

    AmdGpu::Image GetTableSharp(const auto& info, u32 slot) const noexcept {
        const auto flat = info.FlatUserData();
        const size_t start = table.flat + 8u * slot;
        if (slot >= table.count || start + 8 > flat.size()) return AmdGpu::Image::Null(is_depth);
        AmdGpu::Image image{};
        std::memcpy(&image, flat.data() + start, sizeof(image));
        // Bachata GetTableSharp checks the encoded pitch in eight-texel
        // groups before admitting a slot. Keep the stricter bind-time checks.
        if (Tlou2::Enabled() &&
            (((image.pitch & 0x3ff8u) + 8u <= image.width) ||
             image.Pitch() < image.width + 1u || image.base_array > image.last_array ||
             (image.IsTiled() && image.Pitch() % 8u) ||
             image.GetDataFmt() == AmdGpu::DataFormat::FormatInvalid ||
             image.GetDataFmt() == AmdGpu::DataFormat::Format32_32_32 ||
             image.GetNumberFmt() == AmdGpu::NumberFormat::Ubscaled))
            return AmdGpu::Image::Null(is_depth);
        image = FinishSharp(image);
        if (Tlou2::Enabled() && image) {
            const auto validate = g_tlou2_table_image_valid.load(std::memory_order_acquire);
            if (validate && !validate(image, is_written))
                return AmdGpu::Image::Null(is_depth);
        }
        return image;
    }

    AmdGpu::Image GetSharp(const auto& info) const noexcept {
        if (table.count && Tlou2::Enabled()) {
            // Unused slots can hold yesterday's 2D placeholder or a stale
            // volume. The representative determines the SPIR-V image type.
            AmdGpu::Image first{}, flat{}, volume{};
            u32 planes = 0, volumes = 0;
            for (u32 n = 0; n < table.count; ++n) {
                auto candidate = GetTableSharp(info, n);
                if (!candidate || candidate.GetDataFmt() == AmdGpu::DataFormat::FormatInvalid ||
                    candidate.NumLayers() > 2048) continue;
                const auto type = candidate.GetViewType(is_array);
                const auto extent = std::max({u32(candidate.width + 1), u32(candidate.height + 1),
                    type == AmdGpu::ImageType::Color3D ? u32(candidate.depth + 1) : 1u});
                if (candidate.NumLevels() > u32(std::bit_width(extent))) continue;
                if (is_cube_table && candidate.IsCube() && candidate.width==candidate.height) return candidate;
                if (!first) first = candidate;
                if (type == AmdGpu::ImageType::Color3D) {
                    if (!volumes++) volume = candidate;
                } else if (type == (is_array ? AmdGpu::ImageType::Color2DArray : AmdGpu::ImageType::Color2D)
                           && !AmdGpu::IsInteger(candidate.GetNumberFmt())) {
                    if (!planes++) flat = candidate;
                }
            }
            if (volumes >= 4 && volumes > planes) return volume;
            if (planes) return flat;
            if (first) return first;
        } else {
            for (u32 n = 0; n < table.count; ++n) {
                auto candidate = GetTableSharp(info, n);
                if (candidate) return candidate;
            }
        }
        AmdGpu::Image image{};
        if (table.count || !Fetch(info.FlatUserData(), &image)) {
            return AmdGpu::Image::Null(is_depth);
        }
        // Exclude impossible temporal inputs before selecting a shader variant.
        // The binder would reject these later, after specialization had already
        // inferred an image type from unrelated memory.
        if constexpr (requires { info.pgm_hash; }) {
            if (info.pgm_hash == Tlou2::ResolveHash && Tlou2::Enabled() &&
                !is_written && !is_depth && image.Valid() && image &&
                (image.Pitch() < image.width + 1u || image.base_array > image.last_array ||
                 (image.IsTiled() && image.Pitch() % 8u) ||
                 image.GetDataFmt() == AmdGpu::DataFormat::FormatInvalid ||
                 image.GetDataFmt() == AmdGpu::DataFormat::Format32_32_32 ||
                 image.GetNumberFmt() == AmdGpu::NumberFormat::Ubscaled))
                return AmdGpu::Image::Null(false);
        }
        return FinishSharp(image);
    }

    AmdGpu::Image FinishSharp(AmdGpu::Image image) const noexcept {
        if (table.count && (!image.Valid() || !image)) return AmdGpu::Image::Null(is_depth);
        if (post_op == SharpFetchPostOp::ConvertCubeTo2DArray) {
            image.type = u64(AmdGpu::ImageType::Color2DArray);
            image.depth = (image.depth + 1) * 6 - 1;
        } else if (post_op == SharpFetchPostOp::BitwiseAndDw1WithImm) {
            reinterpret_cast<u32*>(&image)[1] &= post_op_dw1_mask;
        }
        if (!image.Valid()) {
            image = AmdGpu::Image::Null(is_depth);
        } else if (is_depth) {
            const auto data_fmt = image.GetDataFmt();
            if (data_fmt != AmdGpu::DataFormat::Format16 &&
                data_fmt != AmdGpu::DataFormat::Format32) {
                image = AmdGpu::Image::Null(true);
            }
        }
        return image;
    }

    constexpr bool Fetch(std::span<const u32> flatbuf, AmdGpu::Image* out) const {
        if (!is_r128) {
            // Fetch full 8 byte T#
            return sharp_fetch.Fetch(flatbuf, out);
        }
        // Fetch r128 T# and fix pitch
        if (!sharp_fetch.Fetch<4>(flatbuf, out)) {
            return false;
        }
        out->pitch = out->width;
        return true;
    }

    static constexpr u32 MipBindings(u32 base, u32 last) {
        return last >= base ? last - base + 1 : 1;
    }

    u32 NumBindings(const auto& info) const {
        if (table.count) return table.count;
        const AmdGpu::Image tsharp = GetSharp(info);
        return (mip_fallback_mode == MipStorageFallbackMode::DynamicIndex)
                   ? MipBindings(tsharp.base_level, tsharp.last_level)
                   : 1;
    }
};
using ImageResourceList = boost::container::static_vector<ImageResource, NUM_IMAGES>;

struct SamplerResource {
    SharpFetch<AmdGpu::Sampler> sharp_fetch{};
    SharpFetchPostOp post_op{};
    SharpLocation post_op_tsharp_dw3_off{};
    bool is_depth{};

    constexpr AmdGpu::Sampler GetSharp(const auto& info) const noexcept {
        AmdGpu::Sampler sampler{};
        if (!sharp_fetch.Fetch(info.FlatUserData(), &sampler)) return {};
        if (post_op == SharpFetchPostOp::DisableAnisoIfSingleLod) {
            if (post_op_tsharp_dw3_off>=info.FlatUserData().size()) return {};
            const u32 tsharp_dw3 = info.FlatUserData()[post_op_tsharp_dw3_off];
            if (((tsharp_dw3 >> 12) & 0xff) == 0) {
                sampler.max_aniso.Assign(AmdGpu::AnisoRatio::One);
            }
        } else if (post_op == SharpFetchPostOp::ForceRepeatXyzClamp) {
            sampler.clamp_x.Assign(AmdGpu::ClampMode::Wrap);
            sampler.clamp_y.Assign(AmdGpu::ClampMode::Wrap);
            sampler.clamp_z.Assign(AmdGpu::ClampMode::Wrap);
        } else if (post_op == SharpFetchPostOp::ForceLastTexelXyClamp) {
            sampler.clamp_x.Assign(AmdGpu::ClampMode::ClampLastTexel);
            sampler.clamp_y.Assign(AmdGpu::ClampMode::ClampLastTexel);
            sampler.clamp_z.Assign(AmdGpu::ClampMode::Wrap);
        } else if (post_op == SharpFetchPostOp::ClearAnisoRatioAndThreshold) {
            sampler.max_aniso.Assign(AmdGpu::AnisoRatio::One);
            sampler.aniso_threshold.Assign(0);
        }
        return sampler;
    }
};
using SamplerResourceList = boost::container::static_vector<SamplerResource, NUM_SAMPLERS>;

struct FMaskResource {
    SharpLocation sharp_idx;

    constexpr AmdGpu::Image GetSharp(const auto& info) const noexcept {
        if (size_t(sharp_idx)+sizeof(AmdGpu::Image)/sizeof(u32)>info.FlatUserData().size())
            return AmdGpu::Image::Null(false);
        return info.template ReadUdSharp<AmdGpu::Image>(sharp_idx);
    }
};
using FMaskResourceList = boost::container::static_vector<FMaskResource, NUM_FMASKS>;

struct PushData {
    static constexpr u32 XOffsetIndex = 0;
    static constexpr u32 YOffsetIndex = 1;
    static constexpr u32 XScaleIndex = 2;
    static constexpr u32 YScaleIndex = 3;
    static constexpr u32 UdRegsIndex = 4;
    static constexpr u32 BufOffsetIndex = UdRegsIndex + NUM_USER_DATA_REGS / 4;
    static constexpr u32 MotionParamIndex = BufOffsetIndex + 3;
    static constexpr u32 SceneSizeIndex = MotionParamIndex + 1;

    float xoffset;
    float yoffset;
    float xscale;
    float yscale;
    std::array<u32, NUM_USER_DATA_REGS> ud_regs;
    std::array<u8, 40> buf_offsets;
    u32 motion_param; ///< gow3: object motion parameter index (0: off)
    u32 scene_size; ///< reduced width | height << 16; zero means native pixel coordinates

    // Keep the GOW motion and scene fields at 120 and 124. On mobile, a
    // storage alignment of at most 16 needs only four bits per byte offset.
    static constexpr u32 OffsetCapacity(bool packed) { return packed ? NUM_BUFFERS : 40; }
    static constexpr u32 OffsetBits(bool packed) { return packed ? 4 : 8; }
    void AddOffset(u32 binding, u32 offset, bool packed) {
        const u32 bits = OffsetBits(packed);
        ASSERT(binding < OffsetCapacity(packed) && offset < (1u << bits));
        const u32 shift = (binding * bits) % 8;
        auto& byte = buf_offsets[binding * bits / 8];
        byte = (byte & ~(((1u << bits) - 1) << shift)) | (offset << shift);
    }
};
static_assert(offsetof(PushData, motion_param) == 120 && offsetof(PushData, scene_size) == 124);
static_assert(sizeof(PushData) <= 128,
              "PushData size is greater than minimum size guaranteed by Vulkan spec");

} // namespace Shader
