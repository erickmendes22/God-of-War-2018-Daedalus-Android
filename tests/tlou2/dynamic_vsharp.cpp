// SPDX-License-Identifier: GPL-2.0-or-later
#include "shader_recompiler/ir/passes/tlou2_dynamic_vsharp.h"
#include <cassert>
#include <random>
#include <cstdio>
using namespace Shader;
using namespace Shader::IR;
// Evaluate actual emitted address IR, without touching guest memory.
static u64 Eval(Value v) {
    if(v.IsImmediate()) {
        if(v.Type()==Type::U1)return v.U1();
        if(v.Type()==Type::U32)return v.U32();
        if(v.Type()==Type::U64)return v.U64();
        std::abort();
    }
    auto* op=v.Inst();
    const auto a=[&](unsigned i){return Eval(op->Arg(i));};
    switch(op->GetOpcode()) {
    case Opcode::ConvertU64U32: case Opcode::UnpackUint2x32: return a(0);
    case Opcode::LaneId:return 7;
    case Opcode::PackUint2x32: {
        auto* vec=op->Arg(0).Inst();
        return Eval(vec->Arg(0))|(Eval(vec->Arg(1))<<32);
    }
    case Opcode::IAdd64:return a(0)+a(1);
    case Opcode::IAdd32:return u32(a(0)+a(1));
    case Opcode::ISub64:return a(0)-a(1);
    case Opcode::IMul64:return a(0)*a(1);
    case Opcode::BitwiseAnd64:case Opcode::BitwiseAnd32:return a(0)&a(1);
    case Opcode::ShiftLeftLogical64:return a(0)<<a(1);
    case Opcode::ShiftRightLogical64:case Opcode::ShiftRightLogical32:return a(0)>>a(1);
    case Opcode::IEqual32:case Opcode::IEqual64:return a(0)==a(1);
    case Opcode::INotEqual32:case Opcode::INotEqual64:return a(0)!=a(1);
    case Opcode::ULessThan64:return a(0)<a(1);
    case Opcode::ULessThanEqual64:return a(0)<=a(1);
    case Opcode::LogicalAnd:return a(0)&&a(1);
    case Opcode::SelectU64:return a(0)?a(1):a(2);
    case Opcode::BitFieldUExtract:return (a(0)>>a(1))&((1ull<<a(2))-1);
    case Opcode::ReadConst:return a(0)+4*a(1);
    default:std::fprintf(stderr,"Unexpected %u\n",unsigned(op->GetOpcode()));std::abort();
    }
}
static u64 Reference(u64 base,u32 stride,u32 records,u32 flags,u32 index,u32 vo,u32 so,
                     u32 instruction_offset,unsigned component,bool scalar,bool idx,bool offen,bool swizzle) {
    if(!base || flags>>30)return 0;
    u64 offset;
    if(scalar)offset=u64(index)*4;
    else {
        const u64 lane_index=(idx?u64(index):0)+((flags>>23)&1?7:0);
        const u64 b=u64(so)+instruction_offset+(offen?u64(vo):0);
        if(swizzle) {
            const u64 is=8ull<<((flags>>21)&3),es=2ull<<((flags>>19)&3);
            offset=(lane_index/is*stride+b/es*es)*is+lane_index%is*es+b%es;
        } else offset=lane_index*stride+b;
    }
    offset+=component*4;
    const u64 address=base+offset,bytes=u64(records)*(stride?stride:1);
    return offset+4<=bytes && address<(1ull<<40) && !(address&3)?address:0;
}
int main(){
    std::mt19937_64 gen(64);
    unsigned passed=0,lost=0,invalid=0;
    for(unsigned n=0;n<12000;++n) {
        Common::ObjectPool<Inst> pool(128);
        Block block(pool);IREmitter ir(block);
        const bool scalar=n%3==0,idx=n%2,offen=n%5,swizzle=n%7==0;
        const u64 base=n%31==0?0:n%17==0?((1ull<<40)-32):(0x1900000000ull+(gen()%0x10000)*4);
        const u32 stride=n%11==0?0:(gen()%64)*4;
        const u32 records=n%13==0?0:n%19==0?0xffffffffu:2048;
        const u32 flags=(n%37==0?1u<<30:0)|((gen()%4)<<21)|((gen()%4)<<19)|(n%7==0?1u<<23:0);
        const u32 lo=u32(base),hi=u32(base>>32)|(stride<<16)|(swizzle?1u<<31:0);
        const u32 index=n%23==0?0xffffffffu:gen()%519,vo=(gen()%63)*4,so=(gen()%9)*4,imm=12;
        const auto desc=ir.CompositeConstruct(ir.Imm32(lo),ir.Imm32(hi),ir.Imm32(records),ir.Imm32(flags));
        BufferInstInfo inf{};inf.index_enable.Assign(idx);inf.voffset_enable.Assign(offen);inf.inst_offset.Assign(imm);
        const Value original=scalar?Value{ir.ReadConstBuffer(desc,ir.Imm32(index),inf)}:
            ir.LoadBufferU32(4,desc,ir.CompositeConstruct(ir.Imm32(index),ir.Imm32(vo),ir.Imm32(so)),inf);
        auto actual=Tlou2::DynamicVsharpRead(ir,*original.Inst());
        assert(!actual.IsEmpty());
        for(unsigned i=0;i<(scalar?1:4);++i){
            const auto v=scalar?actual:actual.Inst()->Arg(i);
            const auto got=Eval(v),expected=Reference(base,stride,records,flags,index,vo,so,imm,i,scalar,idx,offen,swizzle);
            assert(got==expected);
            ++passed;lost+=got!=0;invalid+=got==0;
        }
    }
    assert(lost&&invalid);
    std::printf("R63 null fallback: %u valid reads lost; R64 actual IR: %u/%u addresses exact (%u invalid safely zeroed)\n",lost,passed,passed,invalid);
}
