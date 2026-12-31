// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>

namespace Gow246 {
// Fragment programs observed writing the packed normal attachment after
// b60e605c and before lighting. The same decal VS also draws colour-only
// layers, so matching on vertex program or target count alone is unsafe.
constexpr bool NormalLayer(std::uint64_t fragment) {
    switch (fragment) {
    case 0xe0d0c62e:
    case 0xa097f8c8:
    case 0xe5accb7f:
    case 0x790e08a0:
    case 0xaffbf38f:
    case 0xe2a74f56:
        return true;
    default:
        return false;
    }
}
}
