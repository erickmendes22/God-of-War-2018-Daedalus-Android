// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <bit>
#include <cmath>
#include <cstdint>
#include <span>
#include <vector>

namespace Shader::Arm64Srt {
// Keep the portable cache format: ARM64 code is regenerated from these operations on load.
enum SrtOp : std::uint32_t {
    OpEnd, OpPushImm, OpPushDyn, OpPop, OpCopyImm, OpCopyDyn, OpUserData, OpFlat,
    OpImm, OpAdd, OpSub, OpMul, OpShl, OpShr, OpAnd, OpOr, OpXor, OpNot,
    OpUMin, OpUMax, OpBitFieldUExtract, OpFindILsb32, OpSMin, OpSMax,
    OpUMulHi, OpFloatToSigned, OpSignedToFloat, OpUnsignedToFloat,
    // Portable-only expressions. The native walker falls back on unfamiliar ops.
    OpFPFloor32,
    OpFPTrunc32,
    OpFPAbs32,
    OpFPNeg32,
    OpFPAdd32,
    OpFPSub32,
    OpFPMul32,
    OpFPMin32,
    OpFPMax32,
    OpFPFma32,
    OpSelectF32,
    OpSelectU32,
    OpIEqual32,
    OpINotEqual32,
    OpULessThan32,
    OpUGreaterThan32,
    OpULessThanEqual32,
    OpUGreaterThanEqual32,
    OpLogicalNot,
    OpLogicalAnd,
    OpLogicalOr,
    OpHalfToFloat, OpFloatToHalf, OpSaturate,
    OpFloatToUnsigned, OpSLessThan32, OpSGreaterThan32, OpSLessThanEqual32, OpSGreaterThanEqual32,
    // Portable-only exact low/high pointer words evaluated by the walker.
    OpPushComputed,
    OpBitFieldExactU, OpBitFieldExactS, OpArithmeticShift, OpLogicalXor,

};
// Evaluate typed SRT offsets on bit patterns, preserving NaNs in selects.
inline bool EvaluateOffset(uint32_t op, uint32_t* values, uint32_t& count) {
    unsigned arity;
    switch (op) {
    case OpBitFieldExactU: case OpBitFieldExactS: arity = 3; break;
    case OpArithmeticShift: case OpLogicalXor: arity = 2; break;
    case OpFloatToUnsigned: case OpHalfToFloat: case OpFloatToHalf: case OpSaturate:
    case OpFPFloor32: arity = 1; break;
    case OpFPTrunc32: arity = 1; break;
    case OpFPAbs32: arity = 1; break;
    case OpFPNeg32: arity = 1; break;
    case OpFPAdd32: arity = 2; break;
    case OpFPSub32: arity = 2; break;
    case OpFPMul32: arity = 2; break;
    case OpFPMin32: arity = 2; break;
    case OpFPMax32: arity = 2; break;
    case OpFPFma32: arity = 3; break;
    case OpSelectF32: arity = 3; break;
    case OpSelectU32: arity = 3; break;
    case OpIEqual32: arity = 2; break;
    case OpINotEqual32: arity = 2; break;
    case OpSLessThan32: case OpSGreaterThan32: case OpSLessThanEqual32: case OpSGreaterThanEqual32:
    case OpULessThan32: arity = 2; break;
    case OpUGreaterThan32: arity = 2; break;
    case OpULessThanEqual32: arity = 2; break;
    case OpUGreaterThanEqual32: arity = 2; break;
    case OpLogicalNot: arity = 1; break;
    case OpLogicalAnd: arity = 2; break;
    case OpLogicalOr: arity = 2; break;
    default: return false;
    }
    if (count < arity) return false;
    uint32_t* v = values + count - arity;
    const float a = std::bit_cast<float>(v[0]);
    const float b = arity >= 2 ? std::bit_cast<float>(v[1]) : 0.f;
    const float c = arity >= 3 ? std::bit_cast<float>(v[2]) : 0.f;
    switch (op) {
    case OpBitFieldExactU: case OpBitFieldExactS: {
        const uint32_t offset=v[1], requested=v[2];
        // The IR can encode width 32 (S_BFE has a 7-bit count).
        // Do not turn that width into zero using the host shift mask.
        const uint32_t width=offset<32 ? (requested<32-offset?requested:32-offset) : 0;
        if (!width) { v[0]=0; break; }
        const uint32_t shifted=v[0]>>offset;
        const uint32_t mask=width==32?UINT32_MAX:((1u<<width)-1);
        uint32_t field=shifted&mask;
        if (op==OpBitFieldExactS && width<32 && (field&(1u<<(width-1))))
            field|=~mask;
        v[0]=field;
        break;
    }
    case OpArithmeticShift:
        v[0]=uint32_t(std::bit_cast<int32_t>(v[0])>>(v[1]&31));
        break;
    case OpLogicalXor: v[0]=bool(v[0])!=bool(v[1]); break;
    case OpFloatToUnsigned:
        v[0] = !(a>0.f) ? 0u : a>=4294967296.f ? 0xffffffffu : uint32_t(a);
        break;
    case OpSLessThan32: v[0] = std::bit_cast<int32_t>(v[0]) < std::bit_cast<int32_t>(v[1]); break;
    case OpSGreaterThan32: v[0] = std::bit_cast<int32_t>(v[0]) > std::bit_cast<int32_t>(v[1]); break;
    case OpSLessThanEqual32: v[0] = std::bit_cast<int32_t>(v[0]) <= std::bit_cast<int32_t>(v[1]); break;
    case OpSGreaterThanEqual32: v[0] = std::bit_cast<int32_t>(v[0]) >= std::bit_cast<int32_t>(v[1]); break;
    case OpHalfToFloat:
        v[0] = std::bit_cast<uint32_t>(float(std::bit_cast<_Float16>(uint16_t(v[0]))));
        break;
    case OpFloatToHalf:
        v[0] = std::bit_cast<uint16_t>(static_cast<_Float16>(a));
        break;
    case OpSaturate:
        v[0] = std::bit_cast<uint32_t>(std::fmin(1.f, std::fmax(0.f,a)));
        break;
    case OpFPFloor32: v[0] = std::bit_cast<uint32_t>(std::floor(a)); break;
    case OpFPTrunc32: v[0] = std::bit_cast<uint32_t>(std::trunc(a)); break;
    case OpFPAbs32: v[0] = std::bit_cast<uint32_t>(std::fabs(a)); break;
    case OpFPNeg32: v[0] = std::bit_cast<uint32_t>(-a); break;
    case OpFPAdd32: v[0] = std::bit_cast<uint32_t>(a+b); break;
    case OpFPSub32: v[0] = std::bit_cast<uint32_t>(a-b); break;
    case OpFPMul32: v[0] = std::bit_cast<uint32_t>(a*b); break;
    case OpFPMin32: v[0] = std::bit_cast<uint32_t>(std::fmin(a,b)); break;
    case OpFPMax32: v[0] = std::bit_cast<uint32_t>(std::fmax(a,b)); break;
    case OpFPFma32: v[0] = std::bit_cast<uint32_t>(std::fma(a,b,c)); break;
    case OpSelectF32: v[0] = v[0] ? v[1] : v[2]; break;
    case OpSelectU32: v[0] = v[0] ? v[1] : v[2]; break;
    case OpIEqual32: v[0] = v[0] == v[1]; break;
    case OpINotEqual32: v[0] = v[0] != v[1]; break;
    case OpULessThan32: v[0] = v[0] < v[1]; break;
    case OpUGreaterThan32: v[0] = v[0] > v[1]; break;
    case OpULessThanEqual32: v[0] = v[0] <= v[1]; break;
    case OpUGreaterThanEqual32: v[0] = v[0] >= v[1]; break;
    case OpLogicalNot: v[0] = !v[0]; break;
    case OpLogicalAnd: v[0] = v[0] && v[1]; break;
    case OpLogicalOr: v[0] = v[0] || v[1]; break;
    default: return false;
    }
    count -= arity - 1;
    return true;
}

constexpr std::uint32_t OpZeroed = 0x80000000u, SrtMagic = 0x42545253u;
constexpr std::uint32_t MaxDepth = 64, MaxValues = 32;
constexpr std::uint64_t GuestPointer(std::uint32_t low, std::uint32_t high) {
    return (std::uint64_t(high & 0xffu) << 32) | low;
}
inline bool PopComputedPointer(std::uint32_t* values, std::uint32_t& count,
                               std::uint64_t& address) {
    if (count < 2) return false;
    const auto high = values[--count], low = values[--count];
    address = GuestPointer(low, high);
    return true;
}

// SPIR-V FindILsb returns -1 when no bit is set, unlike CLZ(0).
constexpr std::uint32_t FindLowestBit(std::uint32_t value) {
    return value ? static_cast<std::uint32_t>(__builtin_ctz(value)) : 0xffffffffu;
}

// x0=user data, x1=flattened data, x2=current pointer; x3-x5 are scratch.
// Only caller-saved registers are used. Stack layout: 64 pointers then 32 values.
inline std::vector<std::uint32_t> Compile(std::span<const std::uint32_t> program) {
    using U32 = std::uint32_t;
    constexpr U32 Frame = MaxDepth * 8 + MaxValues * 4;
    if (program.size() < 2 || program[0] != SrtMagic || program.size() > 262144) return {};
    std::vector<U32> out{0xd10003ffu | (Frame << 10), 0xaa0003e2u};
    std::size_t pc = 1;
    U32 depth = 0, count = 0;
    bool valid = true;
    const auto emit = [&](U32 code) { out.push_back(code); };
    const auto next = [&]() -> U32 {
        if (pc >= program.size()) { valid = false; return 0; }
        return program[pc++];
    };
    const auto imm = [&](U32 reg, U32 value) {
        emit(0x52800000u | ((value & 65535) << 5) | reg);
        if (value >> 16) emit(0x72a00000u | ((value >> 16) << 5) | reg);
    };
    const auto load = [&](U32 reg, U32 slot) {
        emit(0xb94003e0u | (((MaxDepth * 8 + slot * 4) / 4) << 10) | reg);
    };
    const auto store = [&](U32 reg, U32 slot) {
        emit(0xb90003e0u | (((MaxDepth * 8 + slot * 4) / 4) << 10) | reg);
    };
    while (valid && pc < program.size()) {
        const U32 word = next(), op = word & ~OpZeroed;
        const bool zero = (word & OpZeroed) != 0;
        if (op == OpEnd) {
            if (depth || count || pc != program.size()) return {};
            emit(0x910003ffu | (Frame << 10)); emit(0xd65f03c0u);
            return out;
        }
        if (op == OpPushImm || op == OpPushDyn || op == OpCopyImm || op == OpCopyDyn) {
            const bool push = op == OpPushImm || op == OpPushDyn;
            const bool dynamic = op == OpPushDyn || op == OpCopyDyn;
            if (dynamic) {
                if (!count) return {};
                load(4, --count);
                emit(0x0b040084u); emit(0x0b040084u); // 32-bit offset << 2, including wrap
            } else {
                imm(4, next() << 2);
            }
            if (push) {
                if (depth == MaxDepth) return {};
                emit(0xf90003e2u | (depth++ << 10));
                emit(zero ? 0xd2800002u : 0xf8646842u);
                if (!zero) emit(0xd3409c42u); // UBFM x2,x2,#0,#39: strip descriptor flags above the guest VA
            } else {
                emit(zero ? 0x52800003u : 0xb8646843u);
                const U32 offset = next();
                if (offset > 262143) return {};
                imm(5, offset * 4); emit(0xb8256823u);
            }
        } else if (op == OpPop) {
            if (!depth) return {};
            emit(0xf94003e2u | (--depth << 10));
        } else if (op == OpImm || op == OpFlat || op == OpUserData) {
            if (count == MaxValues) return {};
            const U32 value = next();
            if (op == OpImm) imm(3, value);
            else {
                if (value > 262143) return {};
                imm(5, value * 4); emit(0xb8656823u);
            }
            store(3, count++);
        } else if (op == OpFindILsb32) {
            if (!count) return {};
            load(3, count - 1);
            emit(0x5ac00063u); // rbit w3, w3
            emit(0x5ac01063u); // clz w3, w3
            emit(0x7100807fu); // cmp w3, #32
            emit(0x5a9f1063u); // csinv w3, w3, wzr, ne
            store(3, count - 1);
        } else if (op == OpFloatToSigned || op == OpSignedToFloat || op == OpUnsignedToFloat) {
            if (!count) return {};
            load(3, count - 1);
            if (op == OpFloatToSigned) {
                emit(0x1e270060u); emit(0x1e380003u); // fmov s0,w3; fcvtzs w3,s0
            } else {
                emit(op == OpSignedToFloat ? 0x1e220060u : 0x1e230060u);
                emit(0x1e260003u); // fmov w3,s0
            }
            store(3, count - 1);
        } else if (op == OpNot) {
            if (!count) return {};
            load(3, count - 1); emit(0x2a2303e3u); store(3, count - 1);
        } else if (op == OpBitFieldUExtract) {
            if (count < 3) return {};
            load(5, --count); load(4, --count); load(3, count - 1);
            emit(0x1ac42463u); imm(4, 1); emit(0x1ac52084u);
            emit(0x51000484u); emit(0x0a040063u); store(3, count - 1);
        } else {
            if (count < 2) return {};
            load(4, --count); load(3, count - 1);
            switch (op) {
            case OpAdd: emit(0x0b040063u); break;
            case OpSub: emit(0x4b040063u); break;
            case OpUMulHi: emit(0x9ba47c63u); emit(0xd360fc63u); break;
            case OpMul: emit(0x1b047c63u); break;
            case OpShl: emit(0x1ac42063u); break;
            case OpShr: emit(0x1ac42463u); break;
            case OpAnd: emit(0x0a040063u); break;
            case OpOr: emit(0x2a040063u); break;
            case OpXor: emit(0x4a040063u); break;
            case OpUMin: emit(0x6b04007fu); emit(0x1a843063u); break;
            case OpUMax: emit(0x6b04007fu); emit(0x1a848063u); break;
            // cmp w3,w4; csel w3,w3,w4,lt / gt (signed descriptor bounds).
            case OpSMin: emit(0x6b04007fu); emit(0x1a84b063u); break;
            case OpSMax: emit(0x6b04007fu); emit(0x1a84c063u); break;
            default: return {};
            }
            store(3, count - 1);
        }
    }
    return {};
}
} // namespace Shader::Arm64Srt
