// SPDX-License-Identifier: GPL-2.0-or-later
// Adapted from Boboetto/TLOU2-ARM-Launcher 3fe8e3f9, shadPS4 CFG.
#pragma once
#include <algorithm>
#include <span>
#include "shader_recompiler/frontend/instruction.h"

namespace Shader::Gcn {
// S_ANDN2_B64 updates the remaining work mask and SCC for the whole wave.
// Lanes waiting outside the vector scope must see this iteration's result.
// Work strictly inside one block and preserve its byte length and end PC.
inline u32 HoistServedMask(std::span<GcnInst> code, std::span<u32> pc, u32 first, u32 last) {
    if (last >= code.size() || pc.size() <= last || first >= last) return 0;
    const u32 start = first;
    auto scalar = [](const InstOperand& op) { return op.field == OperandField::ScalarGPR; };
    for (u32 pos = first + 1; pos < last; ++pos) {
        const auto& mask = code[pos];
        if (mask.opcode != Opcode::S_ANDN2_B64 || mask.src_count < 2 || !mask.dst_count ||
            !scalar(mask.src[0]) || !scalar(mask.src[1]) || !scalar(mask.dst[0])) continue;
        auto conflicts = [&](const InstOperand& op) {
            if (op.field == OperandField::Scc) return true;
            if (!scalar(op)) return false;
            for (u32 reg : {mask.src[0].code, mask.src[1].code, mask.dst[0].code})
                if (op.code <= reg + 1 && reg <= op.code + 1) return true;
            return false;
        };
        auto independent = [&](const GcnInst& prev) {
            if (prev.category != InstCategory::VectorALU && prev.opcode != Opcode::S_MOV_B32 &&
                prev.opcode != Opcode::S_MOV_B64) return false;
            if (prev.src_count > prev.src.size() || prev.dst_count > prev.dst.size()) return false;
            return std::none_of(prev.src.begin(),prev.src.begin()+prev.src_count,conflicts) &&
                   std::none_of(prev.dst.begin(),prev.dst.begin()+prev.dst_count,conflicts);
        };
        if (!std::all_of(code.begin()+first,code.begin()+pos,independent)) continue;
        std::rotate(code.begin()+first,code.begin()+pos,code.begin()+pos+1);
        for (u32 j=first;j<=pos;++j) pc[j+1]=pc[j]+code[j].length;
        ++first;
    }
    return first-start;
}
} // namespace Shader::Gcn
