// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <span>
#include "shader_recompiler/frontend/instruction.h"

namespace Shader::Tlou2 {
// A location cannot be both an interpolated varying and a PerVertex input
// in one SPIR-V module. Use the existing manual interpolation path only at
// locations with both GCN consumers, and only with a real vertex-param path.
inline u32 MixedInterpolationMask(std::span<const Gcn::GcnInst> instructions,
                                  bool enabled,bool vertex_params) {
    if (!enabled || !vertex_params) return 0;
    u32 smooth=0,mov=0;
    for (const auto& inst:instructions) {
        switch (inst.opcode) {
        case Gcn::Opcode::V_INTERP_P1_F32:
        case Gcn::Opcode::V_INTERP_P2_F32:
            if(inst.control.vintrp.attr<32) smooth|=1u<<inst.control.vintrp.attr;
            break;
        case Gcn::Opcode::V_INTERP_MOV_F32:
            if(inst.control.vintrp.attr<32) mov|=1u<<inst.control.vintrp.attr;
            break;
        default:break;
        }
    }
    return smooth&mov;
}
} // namespace Shader::Tlou2
