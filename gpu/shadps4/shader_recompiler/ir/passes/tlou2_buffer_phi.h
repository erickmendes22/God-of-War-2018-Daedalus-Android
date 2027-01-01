// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <array>
#include <vector>
#include <unordered_map>
#include "shader_recompiler/ir/ir_emitter.h"
#include "shader_recompiler/ir/program.h"
#include "shader_recompiler/ir/passes/tlou2_scalar_table.h"
#include "shader_recompiler/ir/passes/tlou2_srt_offset.h"
#include "shader_recompiler/tlou2_gpu.h"

namespace Shader::Tlou2 {
inline IR::Value SelectBufferValue(IR::IREmitter& ir, IR::U1 cond, IR::Value a, IR::Value b) {
    using namespace IR;
        unsigned n=0;
        switch (a.Type()) {
        case Type::U32x2: case Type::F32x2: n=2; break;
        case Type::U32x3: case Type::F32x3: n=3; break;
        case Type::U32x4: case Type::F32x4: n=4; break;
        default: return ir.Select(cond,a,b);
        }
        std::array<Value,4> components;
        for (unsigned i=0;i<n;++i)
            components[i]=ir.Select(cond,ir.CompositeExtract(a,i),ir.CompositeExtract(b,i));
        return ir.CompositeConstruct(std::span<const Value>{components}.first(n));
}

// Rebuild only uniform branch-local SRT words as in the Linux resource
// discovery pass; preserve the full correlated V#/T#/S# selection.
inline unsigned SplitSharpPhis(IR::Program& program, unsigned budget, bool images) {
    using namespace IR;
    if (!Enabled() || !budget || program.post_order_blocks.empty()) return 0;
    auto* entry=program.post_order_blocks.back();
    const auto can_rebuild=[&](Value v,auto&& self,unsigned depth)->bool {
        if (v.IsImmediate()) return v.Type()==Type::U32;
        if (!depth) return false;
        const auto* def=v.TryInst();
        if (!def) return false;
        switch (def->GetOpcode()) {
        case Opcode::GetUserData:
            return u32(def->Arg(0).ScalarReg())<NUM_USER_DATA_REGS;
        case Opcode::ReadConst:
            return def->Arg(1).IsImmediate() && def->Arg(1).Type()==Type::U32 &&
                   self(def->Arg(0),self,depth-1);
        case Opcode::CompositeConstructU32x2:
            return self(def->Arg(0),self,depth-1) && self(def->Arg(1),self,depth-1);
        default: return false;
        }
    };
    const auto stable=[&](Value v){return can_rebuild(v,can_rebuild,6);};
    const auto rebuild=[&](Block& block,Block::iterator at,Value v,auto&& self,
                            std::unordered_map<const Inst*,Value>& memo)->Value {
        if (v.IsImmediate()) return v;
        const auto* def=v.TryInst();
        if (def->GetParent()==entry) return v;
        if (const auto found=memo.find(def); found!=memo.end()) return found->second;
        std::array<Value,2> args;
        for (unsigned i=0;i<def->NumArgs();++i)
            args[i]=self(block,at,def->Arg(i),self,memo);
        auto& copy=*block.PrependNewInst(at,*def);
        for (unsigned i=0;i<def->NumArgs();++i) copy.SetArg(i,args[i]);
        return memo.emplace(def,Value{&copy}).first->second;
    };
    std::vector<Inst*> candidates;
    for (auto* block:program.blocks)
        for (auto& inst:*block)
            switch (inst.GetOpcode()) {
            case Opcode::LoadBufferU32:
            case Opcode::LoadBufferU32x2:
            case Opcode::LoadBufferU32x3:
            case Opcode::LoadBufferU32x4:
            case Opcode::LoadBufferF32:
            case Opcode::LoadBufferF32x2:
            case Opcode::LoadBufferF32x3:
            case Opcode::LoadBufferF32x4:
            case Opcode::LoadBufferFormatF32:
                if (!images) candidates.push_back(&inst);
                break;
            case Opcode::ImageSampleRaw:
            case Opcode::ImageRead:
                if (images) candidates.push_back(&inst);
                break;
            default: break;
            }
    unsigned count=0;
    for (auto* load:candidates) {
        auto* handle=load->Arg(0).TryInst();
        auto* block=load->GetParent();
        if (!handle) continue;
        using Words=std::array<Value,12>;
        Words words{};
        unsigned word_count=0;
        const auto append=[&](Value v) {
            const auto* part=v.TryInst();
            if (!part || part->GetOpcode()!=Opcode::CompositeConstructU32x4) return false;
            for (unsigned i=0;i<4;++i) words[word_count++]=part->Arg(i);
            return true;
        };
        bool high=false, sampler=false;
        if (images) {
            if (handle->GetOpcode()!=Opcode::ImageHandle || !append(handle->Arg(0))) continue;
            high=handle->Arg(1).TryInst()!=nullptr;
            if (high && !append(handle->Arg(1))) continue;
            sampler=load->GetOpcode()==Opcode::ImageSampleRaw;
            if (sampler && !append(load->Arg(1))) continue;
        } else if (!append(load->Arg(0))) continue;
        const unsigned retained=handle->UseCount()>1 ||
            (sampler && load->Arg(1).Inst()->UseCount()>1) ? 1u : 0u;
        const auto clone=[&](Block::iterator at, Words& row,
                              std::unordered_map<const Inst*,Value>& memo) {
            for (unsigned w=0;w<word_count;++w)
                row[w]=rebuild(*block,at,row[w],rebuild,memo);
            const auto part=[&](unsigned off) {
                return Value{&*block->PrependNewInst(at,Opcode::CompositeConstructU32x4,
                    {row[off],row[off+1],row[off+2],row[off+3]})};
            };
            auto binding=part(0);
            if (images)
                binding=Value{&*block->PrependNewInst(at,Opcode::ImageHandle,
                    {binding,high?part(4):Value{}})};
            const auto sample=sampler?part(high?8:4):Value{};
            auto& copy=*block->PrependNewInst(at,*load);
            copy.SetArg(0,binding);
            if (sampler) copy.SetArg(1,sample);
            return Value{&copy};
        };
        std::array<Words,2> selected{};
        Value condition{};
        bool has_select=false, select_valid=true;
        for (unsigned w=0;w<word_count;++w) {
            const auto word=words[w];
            if (stable(word)) {selected[0][w]=selected[1][w]=word;continue;}
            const auto* sel=word.TryInst();
            if (!sel || sel->GetOpcode()!=Opcode::SelectU32 ||
                !stable(sel->Arg(1)) || !stable(sel->Arg(2)) ||
                (has_select && condition!=sel->Arg(0))) {
                select_valid=false;break;
            }
            condition=sel->Arg(0);has_select=true;
            selected[0][w]=sel->Arg(1);selected[1][w]=sel->Arg(2);
        }
        if (has_select && select_valid && budget>=1+retained) {
            const auto at=Block::InstructionList::s_iterator_to(*load);
            std::array<Value,2> results;
            std::unordered_map<const Inst*,Value> memo;
            for (unsigned side=0;side<2;++side)
                results[side]=clone(at,selected[side],memo);
            IREmitter ir(*block,at);
            load->ReplaceUsesWithAndRemove(SelectBufferValue(ir,U1{condition},results[0],results[1]));
            ++count;
            budget-=1+retained;
            continue;
        }
        if (block==entry) continue;
        Inst* first=nullptr;
        std::array<Inst*,12> phis{};
        bool valid=true;
        for (unsigned i=0;i<word_count;++i) {
            auto word=words[i];
            if (stable(word)) continue;
            auto* phi=word.TryInst();
            // ReadFirstLane cannot be dropped here: it may choose another lane.
            if (!phi || phi->GetOpcode()!=Opcode::Phi || phi->GetParent()!=block ||
                phi->NumArgs()<2 || phi->NumArgs()>4 ||
                (first && phi->NumArgs()!=first->NumArgs())) { valid=false; break; }
            if (!first) first=phi;
            phis[i]=phi;
        }
        if (!valid || !first) continue;
        const unsigned n=first->NumArgs();
        if (n-1+retained>budget) continue;
        std::array<Words,4> descriptors;
        for(unsigned side=0;side<n && valid;++side) {
            auto* pred=first->PhiBlock(side);
            if (!pred || pred==block) { valid=false; break; }
            for(unsigned j=0;j<side;++j)
                if (first->PhiBlock(j)==pred) valid=false;
            for(unsigned w=0;w<word_count && valid;++w) {
                if (!phis[w]) { descriptors[side][w]=words[w]; continue; }
                unsigned arg=0;
                while(arg<n && phis[w]->PhiBlock(arg)!=pred) ++arg;
                if (arg==n || !stable(phis[w]->Arg(arg))) { valid=false; break; }
                // Reject duplicated predecessor labels in any component.
                for(unsigned j=arg+1;j<n;++j)
                    if (phis[w]->PhiBlock(j)==pred) valid=false;
                descriptors[side][w]=phis[w]->Arg(arg);
            }
        }
        if (!valid) continue;
        auto& selector=*block->PrependNewInst(block->begin(),Opcode::Phi);
        selector.SetFlags(Type::U32);
        for(unsigned side=0;side<n;++side)
            selector.AddPhiOperand(first->PhiBlock(side),Value{side});
        const auto at=Block::InstructionList::s_iterator_to(*load);
        std::array<Value,4> results;
        std::unordered_map<const Inst*,Value> memo;
        for(unsigned side=0;side<n;++side)
            results[side]=clone(at,descriptors[side],memo);
        IREmitter ir(*block,at);
        auto value=results[n-1];
        for(unsigned side=n-1;side-- > 0;)
            value=SelectBufferValue(ir,ir.IEqual(U32{&selector},ir.Imm32(side)),results[side],value);
        load->ReplaceUsesWithAndRemove(value);
        budget-=n-1+retained;
        ++count;
    }
    return count;
}
inline unsigned SplitBufferSharpPhis(IR::Program& program, unsigned budget=NUM_BUFFERS-4) {
    return SplitSharpPhis(program,budget,false);
}
inline unsigned SplitImageSharpPhis(IR::Program& program, unsigned budget) {
    // Read-only operations. Do not duplicate stores or atomics.
    return SplitSharpPhis(program,budget,true);
}
// Bachata's 4-dword/16-byte table match expands individual V# records
// before the walker assigns slots. Only read-only loads with a finite,
// proven index domain can use this bounded Android version.
inline unsigned SplitBoundedBufferTableReads(IR::Program& program, unsigned budget) {
    using namespace IR;
    if (!Enabled() || !budget) return 0;
    std::vector<Inst*> candidates;
    for (auto* block:program.blocks)
        for (auto& inst:*block)
            switch (inst.GetOpcode()) {
            case Opcode::LoadBufferU32:
            case Opcode::LoadBufferU32x2:
            case Opcode::LoadBufferU32x3:
            case Opcode::LoadBufferU32x4:
            case Opcode::LoadBufferF32:
            case Opcode::LoadBufferF32x2:
            case Opcode::LoadBufferF32x3:
            case Opcode::LoadBufferF32x4:
            // Formatted loads can have different result interpretation
            // across entries; leave those to the existing resource path.
                candidates.push_back(&inst); break;
            default: break;
            }
    unsigned changed=0;
    for (auto* load:candidates) {
        const auto* handle=load->Arg(0).TryInst();
        if (!handle || handle->GetOpcode()!=Opcode::CompositeConstructU32x4) continue;
        Value table{},index{};
        u32 first{};
        bool valid=true;
        for (unsigned w=0;w<4;++w) {
            const auto* word=handle->Arg(w).TryInst();
            if (!word || word->GetOpcode()!=Opcode::ReadConst) {valid=false;break;}
            const auto base=word->Arg(0);
            const auto* pair=base.TryInst();
            if (!pair || pair->GetOpcode()!=Opcode::CompositeConstructU32x2) {valid=false;break;}
            // The pointer must be the exact same pair, not two unrelated
            // memory roots that happen to have an identical index.
            Value idx;u32 bytes{},stride{};
            if (!SplitNestedSrtOffset(word->Arg(1),idx,bytes,stride,16) ||
                stride!=16 || (bytes&3)) {valid=false;break;}
            if (!w) {table=base;index=idx;first=bytes;}
            else if (base!=table || idx!=index || bytes!=u64(first)+4*w) {valid=false;break;}
        }
        if (!valid) continue;
        const auto range=BoundScalarTable(index,24);
        if (!range) continue;
        const u32 count=(range->last-range->first)/range->stride+1;
        if (count<2 || count>24 || count-1>budget ||
            u64(first)+u64(range->last)*16+12>0xfffffffcu) continue;
        auto* block=load->GetParent();
        const auto at=Block::InstructionList::s_iterator_to(*load);
        IREmitter ir{*block,at};
        std::array<Value,24> results;
        for (u32 i=0;i<count;++i) {
            const u32 word_offset=(first+16*(range->first+i*range->stride))/4;
            std::array<Value,4> words;
            for (u32 w=0;w<4;++w)
                words[w]=ir.ReadConst(table,ir.Imm32(word_offset+w));
            auto& sharp=*block->PrependNewInst(at,Opcode::CompositeConstructU32x4,
                {words[0],words[1],words[2],words[3]});
            auto& copy=*block->PrependNewInst(at,*load);
            copy.SetArg(0,Value{&sharp});
            results[i]=Value{&copy};
        }
        // The range proof means an index selects exactly one entry.
        auto result=results[count-1];
        for (u32 i=count-1;i-->0;)
            result=SelectBufferValue(ir,ir.IEqual(U32{index},ir.Imm32(range->first+i*range->stride)),
                                     results[i],result);
        load->ReplaceUsesWithAndRemove(result);
        budget-=count-1;
        ++changed;
    }
    return changed;
}
} // namespace Shader::Tlou2
