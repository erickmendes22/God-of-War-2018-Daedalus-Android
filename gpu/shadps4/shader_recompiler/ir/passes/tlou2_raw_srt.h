// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "shader_recompiler/ir/passes/tlou2_scalar_table.h"
#include "shader_recompiler/ir/passes/tlou2_phi.h"
#include "shader_recompiler/ir/ir_emitter.h"
#include "shader_recompiler/ir/program.h"

namespace Shader::Tlou2 {
// The Linux fork reads unresolved scalar data directly from guest memory.
// On Android use a normal synchronized storage-buffer binding when the
// pointer is invariant and its maximum access is proven. No sparse DMA,
// page-fault retry, or speculative heap mapping is needed in this case.
struct RawSrtWord {
    u32 value{};
    bool from_flat{};
    bool operator==(const RawSrtWord&) const = default;
};

// Distinguish a literal address word from a flattened slot. A literal 0
// is valid (not a failure), and slots may vary between draw snapshots.
inline std::optional<RawSrtWord> ResolveRawSrtWord(IR::Value value, const Info& info,
                                                  unsigned depth=0) {
    using namespace IR;
    if (depth>=16) return {};
    if (value.IsImmediate()) {
        if (value.Type()==Type::U32) return RawSrtWord{value.U32(),false};
        return {};
    }
    auto* op=value.TryInst();
    if (!op) return {};
    const auto resolve=[&](Value v) { return ResolveRawSrtWord(v,info,depth+1); };
    if (op->GetOpcode()==Opcode::SelectU32) {
        const auto a=resolve(op->Arg(1)), b=resolve(op->Arg(2));
        return a && b && a==b ? a : std::nullopt;
    }
    if (op->GetOpcode()==Opcode::Phi) {
        const auto entry=UniformSharpIndex(op,[&](Value a,Value b) {
            const auto x=resolve(a), y=resolve(b);
            return x && y && x==y;
        });
        return entry?resolve(*entry):std::nullopt;
    }
    if (op->GetOpcode()==Opcode::ReadFirstLane) return resolve(op->Arg(0));
    if (op->GetOpcode()==Opcode::GetUserData) {
        const u32 slot=u32(op->Arg(0).ScalarReg());
        if (slot<NUM_USER_DATA_REGS && slot<info.UserData().size())
            return RawSrtWord{slot,true};
    }
    if (op->GetOpcode()==Opcode::ReadConst || op->GetOpcode()==Opcode::ReadConstBuffer) {
        const u32 slot=op->GetOpcode()==Opcode::ReadConst?op->Flags<u32>():
            op->Flags<BufferInstInfo>().flatbuf_off_dw.Value();
        // Every slot in a sparse scalar table is data, not an invariant word.
        const bool in_table=std::ranges::any_of(info.scalar_tables,[slot](const auto& t) {
            return slot>=t.slot && u64(slot)-t.slot<t.count;
        });
        if (slot>=NUM_USER_DATA_REGS && slot<info.FlatUserData().size() &&
            slot<UNKNOWN_LOCATION && !in_table) return RawSrtWord{slot,true};
    }
    return {};
}

inline std::optional<u32> StableScalarWord(IR::Value value, const Info& info, unsigned depth=0) {
    const auto word=ResolveRawSrtWord(value,info,depth);
    return word && word->from_flat?std::optional{word->value}:std::nullopt;
}

inline std::optional<BufferResource> MakeRawSrtDescriptor(RawSrtWord lo, RawSrtWord hi,
                                                          u32 bytes) {
    if ((!lo.from_flat && (lo.value & 3)) ||
        (!hi.from_flat && (hi.value & 0xff00u)) ||
        (!lo.from_flat && !hi.from_flat && !lo.value && !(hi.value & 0xff))) return {};
    BufferResource desc{};
    desc.used_types=IR::Type::U32;
    desc.buffer_type=BufferType::Guest;
    desc.post_op=SharpFetchPostOp::RawSrtPointer;
    const std::array words{lo,hi};
    for (unsigned i=0;i<2;++i) {
        if (words[i].from_flat) {
            if (words[i].value>=UNKNOWN_LOCATION) return {};
            desc.sharp_fetch.offsets[i]=u16(words[i].value);
            desc.sharp_fetch.load_mask|=1u<<i;
        } else desc.sharp_fetch.immediates[i]=words[i].value;
    }
    desc.sharp_fetch.clear_masks[1]=0xffffff00u;
    desc.sharp_fetch.immediates[2]=bytes;
    return desc;
}

struct RawSrtPlan {
    std::array<BufferResource,4> descriptors{};
    std::array<IR::Block*,4> predecessors{};
    IR::Value condition{};
    unsigned count{};
    bool phi{};
};

inline std::optional<RawSrtPlan> PlanRawSrtRead(const IR::Inst& read, const Info& info) {
    using namespace IR;
    if (read.GetOpcode()!=Opcode::ReadConst || read.Flags<u32>()) return {};
    const auto* pair=read.Arg(0).TryInst();
    if (!pair || pair->GetOpcode()!=Opcode::CompositeConstructU32x2) return {};
    constexpr u32 max_bytes=64u<<20;
    const auto range=BoundScalarTable(read.Arg(1),max_bytes/4);
    if (!range || range->last>=max_bytes/4) return {};
    const u32 bytes=(range->last+1)*4;
    std::array<std::optional<RawSrtWord>,2> stable{
        ResolveRawSrtWord(pair->Arg(0),info),ResolveRawSrtWord(pair->Arg(1),info)};
    RawSrtPlan plan;
    if (stable[0] && stable[1]) {
        const auto desc=MakeRawSrtDescriptor(*stable[0],*stable[1],bytes);
        if (!desc) return {};
        plan.descriptors[0]=*desc;plan.count=1;return plan;
    }
    // A pointer is one correlated pair, not two independent choices.
    // Lower read-only, bounded alternatives and preserve the actual GPU
    // condition/edge. Do not infer a branch from the current CPU snapshot.
    std::array<const Inst*,2> varying{};
    const Inst* first=nullptr;
    for (unsigned w=0;w<2;++w) {
        if (stable[w]) continue;
        const auto* op=pair->Arg(w).TryInst();
        if (!op || (op->GetOpcode()!=Opcode::SelectU32 && op->GetOpcode()!=Opcode::Phi))
            return {};
        if (first && first->GetOpcode()!=op->GetOpcode()) return {};
        if (!first) first=op;
        varying[w]=op;
    }
    plan.phi=first->GetOpcode()==Opcode::Phi;
    if (plan.phi) {
        if (first->GetParent()!=read.GetParent() ||
            first->NumArgs()<2 || first->NumArgs()>4) return {};
        plan.count=first->NumArgs();
        for (unsigned side=0;side<plan.count;++side) {
            auto* pred=first->PhiBlock(side);
            if (!pred || pred==first->GetParent()) return {};
            for (unsigned j=0;j<side;++j) if (plan.predecessors[j]==pred) return {};
            plan.predecessors[side]=pred;
        }
    } else {plan.count=2;plan.condition=first->Arg(0);}
    for (unsigned side=0;side<plan.count;++side) {
        std::array<RawSrtWord,2> words{};
        for (unsigned w=0;w<2;++w) {
            if (stable[w]) {words[w]=*stable[w];continue;}
            const auto* op=varying[w];
            unsigned arg=side+1;
            if (plan.phi) {
                if (op->GetParent()!=first->GetParent() || op->NumArgs()!=plan.count)
                    return {};
                arg=0;
                while (arg<plan.count && op->PhiBlock(arg)!=plan.predecessors[side]) ++arg;
                if (arg==plan.count) return {};
                for (unsigned j=arg+1;j<plan.count;++j)
                    if (op->PhiBlock(j)==plan.predecessors[side]) return {};
            } else if (op->Arg(0)!=plan.condition) return {};
            const auto word=ResolveRawSrtWord(op->Arg(arg),info);
            if (!word) return {};
            words[w]=*word;
        }
        const auto desc=MakeRawSrtDescriptor(words[0],words[1],bytes);
        if (!desc) return {};
        plan.descriptors[side]=*desc;
    }
    return plan;
}

// Prove a byte offset has no sub-dword bits. The bounded range check
// separately proves that the sum cannot wrap.
inline bool DwordAligned(IR::Value v,unsigned depth=0) {
    using namespace IR;
    if (depth>=16) return false;
    if (v.IsImmediate()) return v.Type()==Type::U32 && !(v.U32()&3);
    const auto* op=v.TryInst();
    if (!op || op->NumArgs()!=2) return false;
    const auto a=op->Arg(0),b=op->Arg(1);
    switch (op->GetOpcode()) {
    case Opcode::ShiftLeftLogical32:
        return b.IsImmediate() && b.U32()>=2 && b.U32()<32;
    case Opcode::BitwiseAnd32:
    case Opcode::IMul32:
        return DwordAligned(a,depth+1)||DwordAligned(b,depth+1);
    case Opcode::IAdd32:
    case Opcode::ISub32:
    case Opcode::BitwiseOr32:
        return DwordAligned(a,depth+1)&&DwordAligned(b,depth+1);
    default:return false;
    }
}

struct Addr64Carry {
    RawSrtWord lo,hi;
    IR::Value displacement;
};
// VGPR address construction from V_ADD_I32 / V_ADDC_U32. The unsigned
// comparison must be of the exact low result against an actual addend.
// Only that carry proves the two 32-bit operations are one 64-bit sum.
inline std::optional<Addr64Carry> SplitAddr64Carry(IR::Value low,IR::Value high,
                                                   const Info& info) {
    using namespace IR;
    const auto* l=low.TryInst();const auto* h=high.TryInst();
    if (!l || !h || l->GetOpcode()!=Opcode::IAdd32 || h->GetOpcode()!=Opcode::IAdd32)
        return {};
    for (unsigned side=0;side<2;++side) {
        const auto* select=h->Arg(side).TryInst();
        if (!select || select->GetOpcode()!=Opcode::SelectU32 ||
            !select->Arg(1).IsImmediate() || select->Arg(1).U32()!=1 ||
            !select->Arg(2).IsImmediate() || select->Arg(2).U32()!=0) continue;
        const auto* cmp=select->Arg(0).TryInst();
        if (!cmp || cmp->GetOpcode()!=Opcode::ULessThan32 || cmp->Arg(0)!=low ||
            (cmp->Arg(1)!=l->Arg(0) && cmp->Arg(1)!=l->Arg(1))) continue;
        auto high_base=h->Arg(1-side);
        if (const auto* add=high_base.TryInst();add && add->GetOpcode()==Opcode::IAdd32) {
            for (unsigned j=0;j<2;++j)
                if (add->Arg(j).IsImmediate() && add->Arg(j).U32()==0) {
                    high_base=add->Arg(1-j);break;
                }
        }
        const auto hi=ResolveRawSrtWord(high_base,info);
        if (!hi) continue;
        for (unsigned j=0;j<2;++j) {
            const auto lo=ResolveRawSrtWord(l->Arg(j),info);
            const auto disp=l->Arg(1-j);
            if (lo && DwordAligned(disp) && BoundScalarTable(disp,64u<<20))
                return Addr64Carry{*lo,*hi,disp};
        }
    }
    return {};
}

struct Addr64Plan {
    RawSrtPlan resources;
    IR::Value displacement;
    IR::Value scalar;
};
inline std::optional<BufferResource> MakeAddr64SumDescriptor(
    const std::array<RawSrtWord,4>& words,u32 bytes) {
    BufferResource desc{};
    desc.used_types=IR::Type::U32;
    desc.buffer_type=BufferType::Guest;
    desc.post_op=SharpFetchPostOp::RawSrtSumPointer;
    desc.post_op_dw1_mask=bytes;
    for (unsigned i=0;i<4;++i) {
        if (words[i].from_flat) {
            if (words[i].value>=UNKNOWN_LOCATION) return {};
            desc.sharp_fetch.offsets[i]=u16(words[i].value);
            desc.sharp_fetch.load_mask|=1u<<i;
        } else desc.sharp_fetch.immediates[i]=words[i].value;
    }
    // Preserve both raw bases; validation happens on each actual snapshot,
    // not on the compilation-time values of their dynamic words.
    return desc;
}
inline std::optional<Addr64Plan> PlanAddr64Read(const IR::Inst& read,const Info& info) {
    using namespace IR;
    if (read.GetOpcode()!=Opcode::ReadConst || read.Flags<u32>() ||
        !read.Arg(1).IsImmediate() || read.Arg(1).U32()>15) return {};
    const auto* unpack=read.Arg(0).TryInst();
    if (!unpack || unpack->GetOpcode()!=Opcode::UnpackUint2x32) return {};
    const auto* sum=unpack->Arg(0).TryInst();
    if (!sum || sum->GetOpcode()!=Opcode::IAdd64) return {};
    const auto* pair_sum=sum->Arg(0).TryInst();
    const auto* extend=sum->Arg(1).TryInst();
    if (!pair_sum || pair_sum->GetOpcode()!=Opcode::IAdd64 ||
        !extend || extend->GetOpcode()!=Opcode::ConvertU64U32) return {};
    const auto scalar=extend->Arg(0);
    std::array<const Inst*,2> pair{};
    for (unsigned i=0;i<2;++i) {
        const auto* pack=pair_sum->Arg(i).TryInst();
        if (!pack || pack->GetOpcode()!=Opcode::PackUint2x32) return {};
        pair[i]=pack->Arg(0).TryInst();
        if (!pair[i] || pair[i]->GetOpcode()!=Opcode::CompositeConstructU32x2)
            return {};
    }
    constexpr u32 max_bytes=64u<<20;
    for (unsigned i=0;i<2;++i) {
        // Either the V# or the VGPR pair is the invariant base. The other
        // must be a provably zero-high, dword-aligned finite displacement.
        auto lo=ResolveRawSrtWord(pair[i]->Arg(0),info);
        auto high=pair[i]->Arg(1);
        bool masked_high=false;
        if (const auto* mask=high.TryInst();mask && mask->GetOpcode()==Opcode::BitwiseAnd32 &&
            mask->Arg(1).IsImmediate() && mask->Arg(1).U32()==0xffff) {
            high=mask->Arg(0);masked_high=true;
        }
        auto hi=ResolveRawSrtWord(high,info);
        auto disp=pair[1-i]->Arg(0);
        auto disp_hi=pair[1-i]->Arg(1);
        if (const auto* mask=disp_hi.TryInst();mask && mask->GetOpcode()==Opcode::BitwiseAnd32 &&
            mask->Arg(0).IsImmediate() && mask->Arg(1).IsImmediate())
            disp_hi=Value{mask->Arg(0).U32()&mask->Arg(1).U32()};
        if (!disp_hi.IsImmediate() || disp_hi.U32()!=0) continue;
        if ((!lo || !hi) && !masked_high && disp.IsImmediate() && disp.U32()==0) {
            if (const auto carry=SplitAddr64Carry(pair[i]->Arg(0),high,info)) {
                lo=carry->lo;hi=carry->hi;disp=carry->displacement;
            }
        }
        if (!lo || !hi || !DwordAligned(disp) || !DwordAligned(scalar)) continue;
        const auto a=BoundScalarTable(disp,max_bytes);
        const auto b=BoundScalarTable(scalar,max_bytes);
        if (!a || !b) continue;
        const u64 bytes=u64(a->last)+b->last+4ull*(read.Arg(1).U32()+1);
        if (bytes>max_bytes) continue;
        auto descriptor=MakeRawSrtDescriptor(*lo,*hi,u32(bytes));
        if (!descriptor || (!masked_high && !hi->from_flat && (hi->value&0xffffff00u)))
            continue;
        // Unlike V# high, the absolute VGPR high word has no flag bits.
        if (!masked_high) descriptor->post_op_dw1_mask=0xffffff00u;
        RawSrtPlan plan{};
        plan.descriptors[0]=*descriptor;plan.count=1;
        return Addr64Plan{plan,disp,scalar};
    }
    // Two independently invariant bases can still be addressed correctly
    // when the V# is not a compile-time zero. Snapshot all four words;
    // the shader's bounded per-lane displacement remains on the GPU.
    auto vglo=ResolveRawSrtWord(pair[0]->Arg(0),info);
    auto vghi=ResolveRawSrtWord(pair[0]->Arg(1),info);
    Value disp{0u};
    if (!vglo || !vghi) {
        const auto carry=SplitAddr64Carry(pair[0]->Arg(0),pair[0]->Arg(1),info);
        if (!carry) return {};
        vglo=carry->lo;vghi=carry->hi;disp=carry->displacement;
    }
    const auto vlo=ResolveRawSrtWord(pair[1]->Arg(0),info);
    auto vbhigh=pair[1]->Arg(1);
    if (const auto* mask=vbhigh.TryInst();mask && mask->GetOpcode()==Opcode::BitwiseAnd32 &&
        mask->Arg(1).IsImmediate() && mask->Arg(1).U32()==0xffff) vbhigh=mask->Arg(0);
    const auto vhi=ResolveRawSrtWord(vbhigh,info);
    if (!vlo || !vhi || !DwordAligned(disp) || !DwordAligned(scalar)) return {};
    const auto a=BoundScalarTable(disp,max_bytes);
    const auto b=BoundScalarTable(scalar,max_bytes);
    if (!a || !b) return {};
    const u64 bytes=u64(a->last)+b->last+4ull*(read.Arg(1).U32()+1);
    if (bytes>max_bytes) return {};
    const auto desc=MakeAddr64SumDescriptor({*vglo,*vghi,*vlo,*vhi},u32(bytes));
    if (!desc) return {};
    RawSrtPlan plan{};plan.descriptors[0]=*desc;plan.count=1;
    return Addr64Plan{plan,disp,scalar};
}

inline std::optional<BufferResource> RawSrtDescriptor(const IR::Inst& read, const Info& info) {
    const auto plan=PlanRawSrtRead(read,info);
    return plan && plan->count==1?std::optional{plan->descriptors[0]}:std::nullopt;
}

inline bool SameRawSrtPointer(const BufferResource& a,const BufferResource& b) {
    if (a.post_op==SharpFetchPostOp::RawSrtSumPointer ||
        b.post_op==SharpFetchPostOp::RawSrtSumPointer)
        return a.post_op==b.post_op && a.sharp_fetch==b.sharp_fetch;
    return a.post_op==b.post_op && a.post_op_dw1_mask==b.post_op_dw1_mask &&
        a.sharp_fetch.load_mask==b.sharp_fetch.load_mask &&
        a.sharp_fetch.offsets==b.sharp_fetch.offsets &&
        a.sharp_fetch.immediates[0]==b.sharp_fetch.immediates[0] &&
        a.sharp_fetch.immediates[1]==b.sharp_fetch.immediates[1];
}

inline u32 LowerRawSrtReads(IR::Program& program) {
    using namespace IR;
    if (!Enabled()) return 0;
    auto& info=program.info;
    u32 lowered=0;
    for (auto* block:program.post_order_blocks) {
        for (auto it=block->begin();it!=block->end();) {
            auto& read=*it++;
            if (!read.HasUses() || read.GetOpcode()!=Opcode::ReadConst) continue;
            auto plan=PlanRawSrtRead(read,info);
            Value index=read.Arg(1);
            IREmitter ir{*block,Block::InstructionList::s_iterator_to(read)};
            std::optional<Addr64Plan> addr64;
            if (!plan) {
                addr64=PlanAddr64Read(read,info);
                if (addr64) plan=addr64->resources;
            }
            if (!plan) continue;
            // Commit bindings only if the entire correlated plan fits.
            auto buffers=info.buffers;
            std::array<u32,4> binding{};
            bool valid=true;
            for (unsigned side=0;side<plan->count;++side) {
                const auto& desc=plan->descriptors[side];
                auto found=std::ranges::find_if(buffers,[&](const auto& old) {
                    return SameRawSrtPointer(old,desc);
                });
                binding[side]=std::distance(buffers.begin(),found);
                if (found==buffers.end()) {
                    if (buffers.size()>=NUM_BUFFERS-4) {valid=false;break;}
                    buffers.push_back(desc);
                } else if (desc.post_op==SharpFetchPostOp::RawSrtSumPointer) {
                    found->post_op_dw1_mask=std::max(found->post_op_dw1_mask,desc.post_op_dw1_mask);
                } else {
                    found->sharp_fetch.immediates[2]=std::max(found->sharp_fetch.immediates[2],
                                                          desc.sharp_fetch.immediates[2]);
                }
            }
            if (!valid) continue;
            info.buffers=std::move(buffers);
            if (addr64) {
                const auto byte_offset=ir.IAdd(U32{addr64->displacement},U32{addr64->scalar});
                const auto dword=ir.ShiftRightLogical(byte_offset,ir.Imm32(2));
                index=ir.IAdd(U32{dword},U32{read.Arg(1)});
            }
            std::array<U32,4> values;
            for (unsigned side=0;side<plan->count;++side)
                values[side]=ir.ReadConstBuffer(ir.Imm32(binding[side]),U32{index},{});
            Value result=values[plan->count-1];
            if (plan->phi) {
                // This phase runs after SSA repair. Insert the selector in
                // the existing merge with exactly the original predecessors.
                auto& selector=*block->PrependNewInst(block->begin(),Opcode::Phi);
                selector.SetFlags(Type::U32);
                for (unsigned side=0;side<plan->count;++side)
                    selector.AddPhiOperand(plan->predecessors[side],Value{side});
                for (unsigned side=plan->count-1;side-->0;)
                    result=ir.Select(ir.IEqual(U32{&selector},ir.Imm32(side)),values[side],result);
            } else if (plan->count==2)
                result=ir.Select(U1{plan->condition},values[0],values[1]);
            read.ReplaceUsesWithAndRemove(result);
            ++lowered;
        }
    }
    return lowered;
}
// Count only unresolved reads that remain live after resource lowering and DCE.
inline u32 CountLiveRawSrtReads(const IR::Program& program) {
    u32 count=0;
    for (const auto* block:program.post_order_blocks)
        for (const auto& inst:*block)
            if (inst.GetOpcode()==IR::Opcode::ReadConst && !inst.Flags<u32>() &&
                inst.HasUses()) ++count;
    return count;
}
} // namespace Shader::Tlou2
