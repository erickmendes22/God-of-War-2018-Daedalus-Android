// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "shader_recompiler/ir/ir_emitter.h"
#include "shader_recompiler/ir/operand_helper.h"

namespace Shader::Tlou2 {
// Execute unresolved V# reads with the actual GPU-generated descriptor instead
// of substituting a null CPU descriptor. Only untyped dword reads are covered.
// All arithmetic before the physical access is widened; invalid descriptors,
// null pointers and out-of-bounds components never produce a memory request.
inline IR::Value DynamicVsharpRead(IR::IREmitter& ir, const IR::Inst& inst) {
    using namespace IR;
    const auto* sharp=inst.Arg(0).TryInst();
    if (!sharp || sharp->GetOpcode()!=Opcode::CompositeConstructU32x4) return {};
    const auto op=inst.GetOpcode();
    unsigned count=1;
    switch (op) {
    case Opcode::ReadConstBuffer: case Opcode::LoadBufferU32: break;
    case Opcode::LoadBufferU32x2: count=2;break;
    case Opcode::LoadBufferU32x3: count=3;break;
    case Opcode::LoadBufferU32x4: count=4;break;
    default: return {};
    }
    if (op!=Opcode::ReadConstBuffer && inst.Flags<BufferInstInfo>().typed) return {};
    const U32 lo{sharp->Arg(0)}, hi{sharp->Arg(1)}, records{sharp->Arg(2)}, flags{sharp->Arg(3)};
    const auto widen=[&](U32 v){return U64{ir.UConvert(64,v)};};
    const U64 zero=ir.Imm64(u64{0}), four=ir.Imm64(u64{4});
    const U64 base=ir.PackUint2x32(ir.CompositeConstruct(lo,ir.BitwiseAnd(hi,ir.Imm32(0xff))));
    const U32 stride=ir.BitFieldExtract(hi,ir.Imm32(16),ir.Imm32(14));
    const U64 bytes{ir.Select(ir.IEqual(stride,ir.Imm32(0)),widen(records),
                              ir.IMul(widen(stride),widen(records)))};
    const U1 valid=ir.LogicalAnd(ir.INotEqual(base,zero),
        ir.IEqual(ir.ShiftRightLogical(flags,ir.Imm32(30)),ir.Imm32(0)));
    U64 offset=zero;
    if (op==Opcode::ReadConstBuffer) {
        offset=U64{ir.IMul(widen(U32{inst.Arg(1)}),four)};
    } else {
        const auto info=inst.Flags<BufferInstInfo>();
        const U32 add_tid=ir.BitFieldExtract(flags,ir.Imm32(23),ir.Imm32(1));
        U64 index=info.index_enable?widen(GetBufferIndexArg(&inst)):zero;
        index=U64{ir.IAdd(index,U64{ir.Select(ir.INotEqual(add_tid,ir.Imm32(0)),
                                         widen(ir.LaneId()),zero)})};
        U64 byteoff{ir.IAdd(widen(GetBufferSOffsetArg(&inst)),ir.Imm64(u64(info.inst_offset.Value())))};
        if (info.voffset_enable) byteoff=U64{ir.IAdd(byteoff,widen(GetBufferVOffsetArg(&inst)))};
        const U64 linear{ir.IAdd(ir.IMul(index,widen(stride)),byteoff)};
        const U32 idxbits{ir.IAdd(ir.BitFieldExtract(flags,ir.Imm32(21),ir.Imm32(2)),ir.Imm32(3))};
        const U32 elbits{ir.IAdd(ir.BitFieldExtract(flags,ir.Imm32(19),ir.Imm32(2)),ir.Imm32(1))};
        const U64 idxsize{ir.ShiftLeftLogical(ir.Imm64(u64{1}),idxbits)};
        const U64 elsize{ir.ShiftLeftLogical(ir.Imm64(u64{1}),elbits)};
        const U64 idxlow{ir.BitwiseAnd(index,ir.ISub(idxsize,ir.Imm64(u64{1})))};
        const U64 offlow{ir.BitwiseAnd(byteoff,ir.ISub(elsize,ir.Imm64(u64{1})))};
        const U64 major{ir.IAdd(ir.IMul(ir.ShiftRightLogical(index,idxbits),widen(stride)),
                                ir.ISub(byteoff,offlow))};
        const U64 swizzled{ir.IAdd(ir.IMul(major,idxsize),ir.IAdd(ir.IMul(idxlow,elsize),offlow))};
        offset=U64{ir.Select(ir.INotEqual(ir.BitwiseAnd(hi,ir.Imm32(1u<<31)),ir.Imm32(0)),
                             swizzled,linear)};
    }
    std::array<Value,4> values{};
    for (unsigned i=0;i<count;++i) {
        const U64 pos{ir.IAdd(offset,ir.Imm64(u64(i)*4))};
        const U64 address{ir.IAdd(base,pos)};
        const U1 in_bounds=ir.ILessThanEqual(ir.IAdd(pos,four),bytes,false);
        const U1 in_aperture=ir.ILessThan(address,ir.Imm64(u64{1}<<40),false);
        const U1 aligned=ir.IEqual(ir.BitwiseAnd(address,ir.Imm64(u64{3})),zero);
        const U1 accepted=ir.LogicalAnd(valid,ir.LogicalAnd(in_bounds,ir.LogicalAnd(in_aperture,aligned)));
        const U64 safe{ir.Select(accepted,address,zero)};
        values[i]=ir.ReadConst(ir.UnpackUint2x32(safe),ir.Imm32(0));
    }
    return count==1?values[0]:ir.CompositeConstruct(std::span<const Value>{values.data(),count});
}
} // namespace Shader::Tlou2
