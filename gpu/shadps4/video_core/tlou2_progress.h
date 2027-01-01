// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <atomic>
namespace TlouProgress {
inline std::atomic<const char*> stage{"boot"};
inline std::atomic<unsigned long long> gfx{}, compute{}, retired{}, submitted{}, returned{}, prepared{}, presented{};
}
