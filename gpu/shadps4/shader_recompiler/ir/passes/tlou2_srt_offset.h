// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <bit>
#include <utility>
#include "shader_recompiler/ir/ir_emitter.h"

namespace Shader::Tlou2 {
// Match nested constant scales without evaluating arbitrary shader values at a
// few guessed indices. Keep rounded, lane-selected and composite expressions
// intact as the index. This is a fallback for the original table matcher.
inline bool SplitNestedSrtOffset(IR::Value value, IR::Value& index, u32& offset, u32& stride, u32 minimum_stride=32) {
    u64 bytes = 0, scale = 4;
    for (unsigned depth = 0; depth < 24; ++depth) {
        if (value.IsImmediate()) return false;
        if (scale >= minimum_stride && scale <= 65535 && !(scale & 3) &&
            bytes <= 0xffffffdfu && !(bytes & 3)) {
            index = value;
            offset = static_cast<u32>(bytes);
            stride = static_cast<u32>(scale);
            return true;
        }
        auto* op = value.TryInst();
        if (!op || op->NumArgs() != 2) return false;
        auto a = op->Arg(0), b = op->Arg(1);
        const auto kind = op->GetOpcode();
        if (kind == IR::Opcode::IAdd32 || kind == IR::Opcode::IMul32 ||
            kind == IR::Opcode::BitwiseOr32) {
            if (a.IsImmediate()) std::swap(a, b);
        }
        if (!b.IsImmediate() || a.IsImmediate()) return false;
        const u32 k = b.U32();
        switch (kind) {
        case IR::Opcode::IAdd32:
            bytes += scale * k;
            if (bytes > 0xffffffdfu) return false;
            break;
        case IR::Opcode::IMul32:
            if (!k || k > 65535 || scale * k > 65535) return false;
            scale *= k;
            break;
        case IR::Opcode::ShiftLeftLogical32:
            if (k >= 16 || (scale << k) > 65535) return false;
            scale <<= k;
            break;
        case IR::Opcode::ShiftRightLogical32:
            if (scale != 4 || k != 2) return false;
            scale = 1;
            break;
        case IR::Opcode::BitwiseOr32: {
            auto* inner = a.TryInst();
            if (!inner || inner->NumArgs() != 2) return false;
            auto x = inner->Arg(0), y = inner->Arg(1);
            u32 zero_bits = 0;
            if (inner->GetOpcode() == IR::Opcode::ShiftLeftLogical32 &&
                y.IsImmediate() && y.U32() < 32) {
                zero_bits = y.U32();
            } else if (inner->GetOpcode() == IR::Opcode::IMul32) {
                if (x.IsImmediate()) std::swap(x,y);
                if (!y.IsImmediate() || !y.U32()) return false;
                zero_bits = std::countr_zero(y.U32());
            } else return false;
            if (k >= (1u << zero_bits)) return false;
            bytes += scale * k;
            if (bytes > 0xffffffdfu) return false;
            break;
        }
        default:
            return false;
        }
        value = a;
    }
    return false;
}
} // namespace Shader::Tlou2
