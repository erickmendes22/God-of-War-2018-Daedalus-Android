// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <array>
#include <optional>
#include "shader_recompiler/ir/microinstruction.h"

namespace Shader::IR {
// A family of phi nodes may forward a single descriptor index through
// several loop headers. Only fold if every external value agrees.
inline std::optional<Value> UniformSharpIndex(Inst* root, auto equivalent) {
    std::array<Inst*, 16> family{root};
    std::optional<Value> entry;
    size_t count = 1;
    for (size_t i = 0; i < count; ++i) {
        auto* phi = family[i];
        if (!phi->NumArgs()) return {};
        for (size_t a = 0; a < phi->NumArgs(); ++a) {
            const auto arg = phi->Arg(a);
            if (auto* next = arg.TryInst(); next && next->GetOpcode() == Opcode::Phi) {
                size_t j = 0;
                while (j < count && family[j] != next) ++j;
                if (j < count) continue;
                if (count == family.size()) return {};
                family[count++] = next;
            } else if (!entry) {
                entry = arg;
            } else if (!equivalent(*entry, arg)) {
                return {};
            }
        }
    }
    return entry;
}
} // namespace Shader::IR
