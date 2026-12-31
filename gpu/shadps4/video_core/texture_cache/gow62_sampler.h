// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <cstring>
namespace Gow62 {
// Values form part of the in-memory sampler key. Preserve the existing
// ordinary and G-buffer keys when the same descriptor is used by terrain.
enum class Material : unsigned char { Ordinary, Surface, Snow };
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
