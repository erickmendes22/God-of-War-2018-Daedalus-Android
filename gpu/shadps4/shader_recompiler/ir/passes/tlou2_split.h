// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <atomic>
#include <optional>
#include <vector>
#include <unordered_set>
#include "shader_recompiler/ir/ir_emitter.h"
#include "shader_recompiler/ir/program.h"
#include "shader_recompiler/tlou2_gpu.h"

namespace Shader::Tlou2 {
// Edge selection may turn the entire offset chain into constants after the
// main folding pass. Evaluate it in guest u32 arithmetic before SRT discovery.
inline constexpr std::optional<u32> FoldOffset(IR::Opcode op, u32 a, u32 b) {
    using IR::Opcode;
    switch (op) {
    case Opcode::IAdd32: return a+b;
    case Opcode::ISub32: return a-b;
    case Opcode::IMul32: return a*b;
    case Opcode::UMin32: return a<b ? a : b;
    case Opcode::UMax32: return a>b ? a : b;
    case Opcode::ShiftRightLogical32: if (b<32) return a>>b; break;
    case Opcode::ShiftLeftLogical32: if (b<32) return a<<b; break;
    case Opcode::BitwiseAnd32: return a&b;
    case Opcode::BitwiseOr32: return a|b;
    case Opcode::BitwiseXor32: return a^b;
    default: break;
    }
    return std::nullopt;
}

// Based on Boboetto/TLOU2-ARM-Launcher a1903eef. A varying offset cannot
// be folded to a single CPU-side table index. Read each predecessor's value
// separately, preserving the original control-flow choice in shader IR.
inline unsigned SplitOffsetReads(IR::Program& program, auto allowed, const std::unordered_set<const IR::Inst*>* protected_reads=nullptr) {
    using namespace IR;
    if (!Enabled() || program.post_order_blocks.empty()) return 0;
    auto* entry = program.post_order_blocks.back();
    // An address add can turn an offset phi into (phi >> 2) + field.
    // Rebuild only pure, single-input expressions with one literal on
    // each incoming edge. Do not hoist loads, predicates or a loop back edge.
    struct Candidate {
        Inst* read;
        Inst* phi;
        std::vector<std::pair<Opcode,u32>> path;
    };
    std::vector<Candidate> reads;
    for (auto* block : program.blocks) {
        for (auto& op : *block) {
            if (op.GetOpcode()!=Opcode::ReadConst || (protected_reads && protected_reads->contains(&op))) continue;
            auto* base = op.Arg(0).TryInst();
            auto* index = op.Arg(1).TryInst();
            Candidate candidate{&op,nullptr,{}};
            while (index && index->GetOpcode()!=Opcode::Phi && candidate.path.size()<6) {
                const auto code=index->GetOpcode();
                if (code!=Opcode::UMin32 && code!=Opcode::UMax32 && code!=Opcode::IAdd32 && code!=Opcode::ISub32 && code!=Opcode::IMul32 &&
                    code!=Opcode::ShiftRightLogical32 && code!=Opcode::ShiftLeftLogical32 &&
                    code!=Opcode::BitwiseAnd32 && code!=Opcode::BitwiseOr32 && code!=Opcode::BitwiseXor32) break;
                const bool swap=index->Arg(0).IsImmediate() &&
                    (code==Opcode::UMin32 || code==Opcode::UMax32 || code==Opcode::IAdd32 || code==Opcode::IMul32 || code==Opcode::BitwiseAnd32 ||
                     code==Opcode::BitwiseOr32 || code==Opcode::BitwiseXor32);
                if (!index->Arg(swap ? 0 : 1).IsImmediate()) break;
                const u32 literal=index->Arg(swap ? 0 : 1).U32();
                if ((code==Opcode::ShiftRightLogical32 || code==Opcode::ShiftLeftLogical32) &&
                    literal>=32) break;
                candidate.path.emplace_back(code,literal);
                index=index->Arg(swap ? 1 : 0).TryInst();
            }
            if (!base || !index || index->GetOpcode()!=Opcode::Phi ||
                index->NumArgs()<2 || index->GetParent()==entry) continue;
            if (base->GetParent()!=entry) {
                // Only the pair construction is local. Both source registers
                // must already dominate all predecessor edges.
                const auto available=[&](Value v) {
                    auto* def=v.TryInst();
                    return def && def->GetParent()==entry && def->GetOpcode()==Opcode::GetUserData;
                };
                if (base->GetOpcode()!=Opcode::CompositeConstructU32x2 ||
                    !available(base->Arg(0)) || !available(base->Arg(1))) continue;
            }
            bool legal=true, varying=false;
            for (size_t i=0; i<index->NumArgs(); ++i) {
                auto* pred=index->PhiBlock(i);
                auto offset=index->Arg(i);
                auto* def=offset.TryInst();
                if (!pred || pred==index->GetParent() ||
                    (def && (def->GetOpcode()==Opcode::Phi || !allowed(def)))) {
                    legal=false;
                    break;
                }
                varying |= offset!=index->Arg(0);
            }
            if (legal && varying) {
                candidate.phi=index;
                reads.push_back(std::move(candidate));
            }
        }
    }
    for (const auto& [read,index,path] : reads) {
        auto base=read->Arg(0);
        if (base.Inst()->GetParent()!=entry) {
            IREmitter ir{*entry,entry->end()};
            base=ir.CompositeConstruct(base.Inst()->Arg(0),base.Inst()->Arg(1));
        }
        auto* join=index->GetParent();
        auto& result=*join->PrependNewInst(join->begin(),Opcode::Phi);
        result.SetFlags(Type::U32);
        for (size_t i=0; i<index->NumArgs(); ++i) {
            auto* pred=index->PhiBlock(i);
            auto offset=index->Arg(i);
            for (auto it=path.rbegin();it!=path.rend();++it) {
                if (offset.IsImmediate()) {
                    if (auto word=FoldOffset(it->first,offset.U32(),it->second)) {
                        offset=Value{*word};
                        continue;
                    }
                }
                auto& step=*pred->PrependNewInst(pred->end(),it->first,{offset,Value{it->second}});
                offset=Value{&step};
            }
            IREmitter ir{*pred,pred->end()};
            const auto word=offset.IsImmediate() ? ir.Imm32(offset.U32()) : U32{offset};
            result.AddPhiOperand(pred,ir.ReadConst(base,word));
        }
        read->ReplaceUsesWithAndRemove(Value{&result});
    }
    return static_cast<unsigned>(reads.size());
}
} // namespace Shader::Tlou2
