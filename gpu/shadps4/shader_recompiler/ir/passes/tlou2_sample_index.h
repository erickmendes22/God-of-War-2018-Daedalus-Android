// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "shader_recompiler/ir/ir_emitter.h"

namespace Shader::Tlou2 {
// Both 0x5135f988 variants read the same 32-entry table (72288, stride 32).
// Linux and R35 saturate its lane indices. R36's zero-on-overflow gave
// 0/160 nonzero samples across these outputs versus 156/160 on R35.
inline IR::U32 SampleIndex(IR::IREmitter& emit, IR::U32 lane, u64 hash, u32 count,
                           bool written, bool tlou) {
    const bool saturate = count==32 &&
        (hash==0x5135f988c8256b0bULL || hash==0x5135f988a8172b41ULL);
    if (tlou && !written && !saturate) return lane;
    return emit.UMin(lane,emit.Imm32(count-1));
}
} // namespace Shader::Tlou2
