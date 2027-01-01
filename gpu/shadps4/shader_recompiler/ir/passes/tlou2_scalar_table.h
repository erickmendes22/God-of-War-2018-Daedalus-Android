// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <bit>
#include <cstdint>
#include <optional>
#include <limits>
#include <unordered_set>
#include "shader_recompiler/ir/microinstruction.h"

namespace Shader::Tlou2 {
// Recovered design of R50 BoundScalarTable / EmitReadConst from the R51 ELF.
// Unlike the former affine-only proof, this is based on an inclusive range;
// it also proves masked/capped values and acyclic Phi/Select merges.
struct ScalarRange {
    u32 first, last;
    u32 stride=1;
    bool operator==(const ScalarRange&) const = default;
};
constexpr u32 ScalarTableMaxWords = 256;
constexpr u32 ScalarTableMaxOffset = 0x3fffffffu;
inline std::optional<ScalarRange> ScalarRangeImpl(IR::Value v, unsigned depth,
    unsigned& budget, std::unordered_set<const IR::Inst*>& active) {
    using namespace IR;
    if (!budget || depth>=24) return {};
    --budget;
    if (v.IsImmediate()) {
        if (v.Type()!=Type::U32) return {};
        return ScalarRange{v.U32(),v.U32()};
    }
    auto* inst=v.TryInst();
    if (!inst || !active.insert(inst).second) return {};
    struct Pop { std::unordered_set<const Inst*>& set; const Inst* p;
        ~Pop() { set.erase(p); } } pop{active,inst};
    const auto bound=[&](Value x) { return ScalarRangeImpl(x,depth+1,budget,active); };
    const auto op=inst->GetOpcode();
    const auto literal=[](Value x)->std::optional<u32> {
        return x.IsImmediate() && x.Type()==Type::U32 ? std::optional{x.U32()} : std::nullopt;
    };
    const auto checked=[](u64 first,u64 last)->std::optional<ScalarRange> {
        if (last>UINT32_MAX || first>last) return {};
        return ScalarRange{u32(first),u32(last)};
    };
    if (op==Opcode::Phi || op==Opcode::SelectU32) {
        const unsigned begin=op==Opcode::Phi?0:1;
        std::optional<ScalarRange> result;
        for(unsigned i=begin;i<inst->NumArgs();++i) {
            // A direct self edge retains the previous value; it adds no
            // new member to the range. A computed back edge still fails
            // the recursion guard unless independently bounded.
            if (op==Opcode::Phi && inst->Arg(i).TryInst()==inst) continue;
            auto a=bound(inst->Arg(i)); if (!a) return {};
            if (!result) result=a;
            else {result->first=std::min(result->first,a->first); result->last=std::max(result->last,a->last);}
        }
        return result;
    }
    if (op==Opcode::BitFieldUExtract) {
        auto off=literal(inst->Arg(1)), width=literal(inst->Arg(2));
        if (!off || !width || *off>=32 || *width>32-*off) return {};
        if (!*width) return ScalarRange{0,0};
        return ScalarRange{0,*width==32?UINT32_MAX:(1u<<*width)-1};
    }
    // Architectural ranges, not a guess at which lane is executing.
    if (op==Opcode::LaneId) return ScalarRange{0,63};
    if (op==Opcode::GetAttributeU32) {
        const auto attr=inst->Arg(0).Attribute();
        if (attr==Attribute::LocalInvocationId || attr==Attribute::LocalInvocationIndex)
            return ScalarRange{0,1023};
    }
    if (op==Opcode::BallotFindLsb) {
        const auto mask=inst->Arg(0);
        if (mask.IsImmediate() && mask.Type()==Type::U64 && mask.U64()) {
            const u32 lane=std::countr_zero(mask.U64());
            return ScalarRange{lane,lane};
        }
        const auto* ballot=mask.TryInst();
        if (ballot && ballot->GetOpcode()==Opcode::Ballot &&
            ballot->Arg(0).IsImmediate() && ballot->Arg(0).U1())
            return ScalarRange{0,63};
        // Empty masks or unknown predicates do not prove an index.
        return {};
    }
    if (op==Opcode::ReadFirstLane) return bound(inst->Arg(0));
    if (op==Opcode::ReadLane) {
        auto lane=literal(inst->Arg(1));
        if (lane && *lane<64) return bound(inst->Arg(0));
        return {};
    }
    if (op==Opcode::ConvertU16U32) return ScalarRange{0,65535};
    if (inst->NumArgs()!=2) return {};
    auto a=inst->Arg(0), b=inst->Arg(1);
    auto x=literal(a), y=literal(b);
    // A literal cap proves a finite range even when the other value
    // depends on a loop or a lane that cannot be evaluated on the CPU.
    if (op==Opcode::BitwiseAnd32 || op==Opcode::UMin32) {
        if (x && y) {
            const u32 n=op==Opcode::BitwiseAnd32?*x&*y:std::min(*x,*y);
            return ScalarRange{n,n};
        }
        if (x || y) return ScalarRange{0,x?*x:*y};
    }
    auto p=bound(a), q=bound(b);
    if (op==Opcode::ShiftRightLogical32 && y && *y<32 && !p)
        return ScalarRange{0,UINT32_MAX>>*y};
    if (!p || !q) return {};
    switch(op) {
    case Opcode::IAdd32: return checked(u64(p->first)+q->first,u64(p->last)+q->last);
    case Opcode::ISub32:
        if (p->first>=q->last) return ScalarRange{p->first-q->last,p->last-q->first};
        return {};
    case Opcode::IMul32: return checked(u64(p->first)*q->first,u64(p->last)*q->last);
    case Opcode::ShiftLeftLogical32:
        if (y && *y<32) return checked(u64(p->first)<<*y,u64(p->last)<<*y);
        return {};
    case Opcode::ShiftRightLogical32:
        if (y && *y<32) return ScalarRange{p->first>>*y,p->last>>*y};
        return {};
    case Opcode::ShiftRightArithmetic32:
        if (y && *y<32 && p->last<=INT32_MAX)
            return ScalarRange{p->first>>*y,p->last>>*y};
        return {};
    case Opcode::UMin32: return ScalarRange{std::min(p->first,q->first),std::min(p->last,q->last)};
    case Opcode::UMax32: return ScalarRange{std::max(p->first,q->first),std::max(p->last,q->last)};
    case Opcode::BitwiseAnd32: return ScalarRange{0,std::min(p->last,q->last)};
    case Opcode::BitwiseOr32: return checked(std::max(p->first,q->first),u64(p->last)+q->last);
    default: return {};
    }
}
inline std::optional<ScalarRange> BoundScalarTable(IR::Value v, u32 max_words = ScalarTableMaxWords) {
    unsigned budget=128;
    std::unordered_set<const IR::Inst*> active;
    auto r=ScalarRangeImpl(v,0,budget,active);
    if (!r || r->last>ScalarTableMaxOffset) return {};
    // Recover the affine stride, as in the R51 table layout. Only operations
    // already proven not to wrap by ScalarRangeImpl are considered. This
    // captures sparse records without reading the unrelated intervening data.
    u64 stride=1;
    auto cursor=v;
    for (unsigned depth=0;depth<24;++depth) {
        const auto* inst=cursor.TryInst();
        if (!inst || inst->NumArgs()!=2) break;
        auto a=inst->Arg(0), b=inst->Arg(1);
        const auto op=inst->GetOpcode();
        if ((op==IR::Opcode::IAdd32 || op==IR::Opcode::IMul32) && a.IsImmediate())
            std::swap(a,b);
        if (!b.IsImmediate() || b.Type()!=IR::Type::U32) break;
        const u32 k=b.U32();
        if (op==IR::Opcode::IMul32 && k) stride*=k;
        else if (op==IR::Opcode::ShiftLeftLogical32 && k<32) stride<<=k;
        else if (op!=IR::Opcode::IAdd32 && op!=IR::Opcode::ISub32) break;
        if (stride>ScalarTableMaxOffset) {stride=1;break;}
        cursor=a;
    }
    // Over-approximated bounds must still lie on the same affine grid.
    if ((r->last-r->first)%stride) stride=1;
    r->stride=u32(stride);
    if ((r->last-r->first)/r->stride>=max_words) return {};
    return r;
}
} // namespace Shader::Tlou2
