// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "shader_recompiler/ir/ir_emitter.h"

namespace Shader::Tlou2 {
// Linux MUBUF ADDR64 semantics. Kept in one producer used by the frontend
// and the synthetic compiler fixture.
inline IR::Value Addr64Base(IR::IREmitter& ir, IR::U32 vlow, IR::U32 vhigh,
                            IR::U32 blow, IR::U32 bhigh, IR::U32 soff, u32 imm) {
    const IR::U64 va{ir.PackUint2x32(ir.CompositeConstruct(vlow,vhigh))};
    const IR::U64 base{ir.PackUint2x32(ir.CompositeConstruct(
        blow,ir.BitwiseAnd(bhigh,ir.Imm32(0xffff))))};
    const IR::U32 off{ir.IAdd(soff,ir.Imm32(imm))};
    const IR::U64 address{ir.IAdd(IR::U64{ir.IAdd(va,base)},IR::U64{ir.UConvert(64,off)})};
    return ir.UnpackUint2x32(address);
}
} // namespace Shader::Tlou2
