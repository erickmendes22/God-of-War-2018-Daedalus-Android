// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <cstring>
#include <cstdint>
namespace Gow62 {
// Values form part of the in-memory sampler key. Preserve the existing
// ordinary and G-buffer keys when the same descriptor is used by terrain.
enum class Material : unsigned char { Ordinary, Surface, Snow, Mask540, Mask480, Mask360 };

// Direct, TAA-off presets only. Keep keys separate from colour and comparison samplers.
inline Material MaskPreset269(const char* size, bool temporal) {
    if (!size || temporal) return Material::Ordinary;
    if (!std::strcmp(size,"960x540")) return Material::Mask540;
    if (!std::strcmp(size,"854x480")) return Material::Mask480;
    if (!std::strcmp(size,"640x360")) return Material::Mask360;
    return Material::Ordinary;
}

// One compressed coverage texture, no colour writes. Pairs observed in both
// menu captures. Do not infer coverage from depth-only rendering alone.
constexpr bool MaskPair269(std::uint64_t vs, std::uint64_t ps) {
    switch (vs) {
    case 0xeda26ff7:
        return ps==0xf9886463 || ps==0xa46bb9fb || ps==0x86d83dbb ||
               ps==0xcc4267a6 || ps==0xe07d80b7 || ps==0xc2407f22;
    case 0xba9515f2:
        return ps==0x22432cc5 || ps==0x1ce569d1 || ps==0x7b65da8e || ps==0xa53408c7;
    case 0xab7ca2ff:
        return ps==0xa46bb9fb || ps==0xaf013701 || ps==0x86d83dbb ||
               ps==0x4a57c37a || ps==0x228bb265;
    case 0xd81b9b00: return ps==0xfb3cd7eb || ps==0xb80fddd6;
    case 0x2f0badd7: return ps==0x9cb00c93;
    default: return false;
    }
}

// The smaller viewport already increases implicit LOD. Remove at most the
// positive menu bias, never force a sharper level than the game requested.
constexpr float MaskBias269(Material kind, float menu) {
    const float delta = kind==Material::Mask540 ? 0.4150375f :
                        kind==Material::Mask480 ? 0.5838358f :
                        kind==Material::Mask360 ? 1.f : 0.f;
    return menu > 0.f ? std::max(0.f, menu-delta) : menu;
}
inline bool single_mip(bool enabled, bool depth, bool anisotropic, bool normalized,
                       bool blend, bool linear_min, bool linear_mip, float low, float high) {
    return enabled && !depth && !anisotropic && normalized && blend &&
           linear_min && linear_mip && low < high;
}
// The normal/material pass is sampled before lighting, including at native
// resolution. Preserve interpolation of adjacent mips at LOD boundaries.
// Don't sharpen a footprint when the requested anisotropy was turned off.
struct Material204 {
    bool keep_linear;
    float bias;
};
inline Material204 filter204(bool mrt, bool linear, bool game_aniso, bool enabled_aniso,
                             float guest_bias, float scene_bias, float menu_bias) {
    const bool protect = mrt && linear;
    const bool lost_aniso = protect && game_aniso && !enabled_aniso;
    const float bias = guest_bias + scene_bias + menu_bias;
    return {protect, lost_aniso ? std::max(0.0f, bias) : bias};
}
// Terrain normals are evaluated before lighting. Preserve the requested
// coarser mip setting even when the scene bias is negative. Bound the
// minimum footprint to sqrt(2) texels, without adding a new sampling pass.
inline Material204 filter247(Material kind, bool linear, bool game_aniso, bool enabled_aniso,
                             float guest, float scene, float applied_menu, float requested_menu) {
    auto result = filter204(kind != Material::Ordinary, linear, game_aniso, enabled_aniso,
                            guest, scene, applied_menu);
    if (kind == Material::Snow && linear && !enabled_aniso) {
        result.bias = std::max({result.bias, 0.5f, guest + requested_menu});
    }
    return result;
}
inline float aniso_cap(const char* v) {
    if (!v) return 0;
    if (!std::strcmp(v,"1")) return 1;
    if (!std::strcmp(v,"2")) return 2;
    if (!std::strcmp(v,"4")) return 4;
    return 0;
}
inline float mip_bias(const char* v) {
    if (!v) return 0;
    if (!std::strcmp(v,"1")) return 0.5f;
    if (!std::strcmp(v,"2")) return 1.0f;
    return 0;
}
inline float cap(float requested,float maximum,float limit,bool eligible) {
    return std::clamp(requested,1.0f,eligible && limit>0 ? std::min(maximum,limit) : maximum);
}
}
