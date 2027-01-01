// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <array>
#include "shader_recompiler/ir/opcodes.h"
#include "shader_recompiler/ir/microinstruction.h"

namespace Shader::Tlou2 {
// Adapt the Linux cube table selection to Adreno. The frontend emits
// SelectCubeResult instead of CubeFaceIndex without native cube support.
inline bool CubeCoordinates(const IR::Inst& sample) {
    using IR::Opcode;
    if (sample.GetOpcode()!=Opcode::ImageSampleRaw) return false;
    const auto face=[](const IR::Inst* node,float base) {
        if (!node || node->GetOpcode()!=Opcode::SelectF32) return false;
        const auto a=node->Arg(1), b=node->Arg(2);
        return a.IsImmediate() && b.IsImmediate() && a.F32()==base+1 && b.F32()==base;
    };
    std::array<const IR::Inst*,400> queue;
    size_t n=0;
    const auto add=[&](const IR::Value& value) {
        if (auto* source=value.TryInst(); source && n<queue.size()) queue[n++]=source;
    };
    for (size_t i=2;i<sample.NumArgs();++i) add(sample.Arg(i));
    size_t current=0;
    for (unsigned depth=0;depth<=7 && current<n;++depth) {
        const auto end=n;
        while(current<end) {
            const auto* node=queue[current++];
            switch(node->GetOpcode()) {
            case Opcode::CubeFaceIndex: return true;
            case Opcode::Phi: case Opcode::ImageRead: case Opcode::ImageSampleRaw: continue;
            case Opcode::SelectF32:
                if (face(node->Arg(1).TryInst(),4)) {
                    const auto* xy=node->Arg(2).TryInst();
                    if (xy && xy->GetOpcode()==Opcode::SelectF32 &&
                        face(xy->Arg(1).TryInst(),2) && face(xy->Arg(2).TryInst(),0)) return true;
                }
                break;
            default: break;
            }
            for (size_t i=0;i<node->NumArgs();++i) add(node->Arg(i));
        }
    }
    return false;
}
} // namespace Shader::Tlou2
