// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>

namespace Vulkan::TlouColor {
struct Owner {
    std::uint64_t uid{};
    bool pending{};
    void Storage(std::uint64_t image, std::uint64_t shader) {
        if (shader == 0x5135f988a8172b41ULL) {
            uid = image;
            pending = true;
        } else if (image == uid) {
            pending = false;
        }
    }
    // The packed lighting surface becomes a blended decal target next frame.
    // Consume the previous writer only once, even across render pass breaks.
    bool Attachment(std::uint64_t image, std::uint64_t shader, bool decal_layout) {
        if (!pending || image != uid) return false;
        pending = false;
        return shader == 0xd405dc96ULL && decal_layout;
    }
};
inline bool CompleteColorClear(std::uint64_t bytes, std::uint64_t range,
                               unsigned components, const std::uint32_t* values) {
    if (!bytes || bytes != range || !components || components > 4) return false;
    for (unsigned i=0; i<components; ++i) if (values[i]) return false;
    return true;
}
}
