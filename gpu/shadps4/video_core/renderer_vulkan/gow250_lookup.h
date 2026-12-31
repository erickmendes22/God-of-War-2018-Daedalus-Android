// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <cstddef>

namespace Gow250 {

// VS bindings start after FS resources. On material switches the same
// vertex program can alternate between several previously compiled starts.
template <class Program, class Bindings, class Matches>
[[gnu::noinline]] bool Alternate(Program& program, const Bindings& binding, Matches matches) {
    const auto& modules = program.modules;
    const auto& last = modules[program.last_used];
    if (last.spec.start == binding) {
        return false;
    }
    if (modules.size() > 8) {
        return false;
    }
    for (std::size_t i = 0; i < modules.size(); ++i) {
        const auto& candidate = modules[i];
        if (candidate.spec.start != binding) {
            continue;
        }
        // Full equality ignores start for two empty masks and allows null
        // resources. Require a live resource and preserve first-match order.
        if (!candidate.module || candidate.spec.bitset.none() || !matches(candidate.spec)) {
            return false;
        }
        program.last_used = i;
        return true;
    }
    return false;
}

} // namespace Gow250
