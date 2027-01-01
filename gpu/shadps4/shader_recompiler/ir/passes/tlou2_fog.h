// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "shader_recompiler/ir/ir_emitter.h"
#include "shader_recompiler/ir/program.h"
#include "shader_recompiler/tlou2_gpu.h"

namespace Shader::Tlou2 {
// TLOU2-ARM-Launcher a1903eef: all 17 tile lists together fit 12288 groups.
// Copy users before appending the guard so it never rewrites its own operands.
inline void GuardTileLists(IR::Program& program) {
    if (!Enabled() || (program.info.pgm_hash != 0x4d5a62ba27f4b244ULL &&
                       program.info.pgm_hash != 0x7e4c27a027f4b244ULL)) return;
    unsigned guarded = 0;
    for (auto* block : program.blocks) {
        for (auto it = block->begin(); it != block->end(); ++it) {
            auto& inst = *it;
            if (inst.GetOpcode() != IR::Opcode::ShiftRightLogical32 ||
                !inst.Arg(1).IsImmediate() || inst.Arg(1).U32() != 6) continue;
            const auto uses = inst.Uses();
            IR::IREmitter ir{*block, std::next(it)};
            const IR::U32 groups{IR::Value{&inst}};
            const IR::U32 safe{ir.Select(ir.IGreaterThan(groups, ir.Imm32(12288u), false),
                                         ir.Imm32(0u), groups)};
            for (const auto& [user, index] : uses) user->SetArg(index, safe);
            ++guarded;
        }
    }
    std::fprintf(stderr, "TLOU2 tile counts guarded=%u\n", guarded);
}

// Must run before resource discovery. A dead descriptor must not be fetched.
inline unsigned FoldFogReads(IR::Program& program) {
    if (!FogShader(program.info.pgm_hash) || !Enabled()) return 0;
    unsigned count = 0;
    for (auto* block : program.blocks) {
        for (auto& inst : block->Instructions()) {
            const auto op = inst.GetOpcode();
            if (op != IR::Opcode::LoadBufferU32 && op != IR::Opcode::LoadBufferF32 &&
                op != IR::Opcode::LoadBufferFormatF32) continue;
            IR::IREmitter ir{*block, IR::Block::InstructionList::s_iterator_to(inst)};
            const auto bits = ir.Imm32(FullDepth);
            if (op == IR::Opcode::LoadBufferU32) {
                inst.ReplaceUsesWith(bits);
            } else {
                const auto scalar = ir.BitCast<IR::F32>(bits);
                if (op == IR::Opcode::LoadBufferF32) {
                    inst.ReplaceUsesWith(scalar);
                } else {
                    const auto zero = ir.Imm32(0.f);
                    inst.ReplaceUsesWith(ir.CompositeConstruct(scalar, zero, zero, zero));
                }
            }
            ++count;
        }
    }
    return count;
}
} // namespace Shader::Tlou2
