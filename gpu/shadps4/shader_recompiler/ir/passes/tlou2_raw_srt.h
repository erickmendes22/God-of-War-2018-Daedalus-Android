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
inline std::optional<u32> StableScalarWord(IR::Value value, const Info& info,
                                          unsigned depth=0) {
    if (depth>=16) return {};
    auto* op=value.TryInst();
    if (!op) return {};
    if (op->GetOpcode()==IR::Opcode::SelectU32) {
        const auto a=StableScalarWord(op->Arg(1),info,depth+1);
        const auto b=StableScalarWord(op->Arg(2),info,depth+1);
        if (a && b && a==b) return a;
        return {};
    }
    if (op->GetOpcode()==IR::Opcode::Phi) {
        const auto entry=IR::UniformSharpIndex(op,[&](IR::Value a,IR::Value b) {
            const auto x=StableScalarWord(a,info,depth+1);
            const auto y=StableScalarWord(b,info,depth+1);
            return x && y && x==y;
        });
        return entry?StableScalarWord(*entry,info,depth+1):std::nullopt;
    }
    if (op->GetOpcode()==IR::Opcode::ReadFirstLane)
        return StableScalarWord(op->Arg(0),info,depth+1);
    if (op->GetOpcode()==IR::Opcode::GetUserData) {
        const u32 slot=u32(op->Arg(0).ScalarReg());
        if (slot<info.UserData().size()) return slot;
    }
    if (op->GetOpcode()==IR::Opcode::ReadConst) {
        const u32 slot=op->Flags<u32>();
        if (slot>=NUM_USER_DATA_REGS && slot<info.FlatUserData().size() &&
            !info.FindScalarTable(slot)) return slot;
    }
    return {};
}

inline std::optional<BufferResource> RawSrtDescriptor(const IR::Inst& read, const Info& info) {
    if (read.GetOpcode()!=IR::Opcode::ReadConst || read.Flags<u32>()) return {};
    const auto* pair=read.Arg(0).TryInst();
    if (!pair || pair->GetOpcode()!=IR::Opcode::CompositeConstructU32x2) return {};
    const auto lo=StableScalarWord(pair->Arg(0),info), hi=StableScalarWord(pair->Arg(1),info);
    if (!lo || !hi || *lo>=UNKNOWN_LOCATION || *hi>=UNKNOWN_LOCATION) return {};
    // Keep the known access range within the same limit used by the Android
    // buffer cache for unbounded V# descriptors. The actual mapped extent
    // is checked again when binding the resource.
    constexpr u32 max_bytes=64u<<20;
    const auto range=BoundScalarTable(read.Arg(1),max_bytes/4);
    if (!range || range->last>=max_bytes/4) return {};
    BufferResource desc{};
    desc.used_types=IR::Type::U32;
    desc.buffer_type=BufferType::Guest;
    desc.post_op=SharpFetchPostOp::RawSrtPointer;
    desc.sharp_fetch.offsets={u16(*lo),u16(*hi),0,0};
    desc.sharp_fetch.load_mask=3;
    desc.sharp_fetch.clear_masks[1]=0xffffff00u;
    desc.sharp_fetch.immediates[2]=(range->last+1)*4;
    return desc;
}

inline u32 LowerRawSrtReads(IR::Program& program) {
    if (!Enabled()) return 0;
    auto& info=program.info;
    u32 lowered=0;
    for (auto* block:program.post_order_blocks) {
        for (auto it=block->begin();it!=block->end();) {
            auto& read=*it++;
            if (!read.HasUses()) continue;
            const auto desc=RawSrtDescriptor(read,info);
            if (!desc) continue;
            const auto found=std::ranges::find_if(info.buffers,[&](const auto& old) {
                return old.post_op==desc->post_op &&
                    old.sharp_fetch.offsets==desc->sharp_fetch.offsets;
            });
            u32 binding=std::distance(info.buffers.begin(),found);
            if (found==info.buffers.end()) {
                // Leave space for flatbuf and any other special resources.
                if (info.buffers.size()>=NUM_BUFFERS-4) continue;
                info.buffers.push_back(*desc);
            } else {
                // All loads share a pointer. Keep the union of proven ranges,
                // avoiding multiple Vulkan bindings for the same table.
                found->sharp_fetch.immediates[2]=std::max(found->sharp_fetch.immediates[2],
                                                        desc->sharp_fetch.immediates[2]);
            }
            IR::IREmitter ir{*block,IR::Block::InstructionList::s_iterator_to(read)};
            read.ReplaceUsesWithAndRemove(ir.ReadConstBuffer(ir.Imm32(binding),IR::U32{read.Arg(1)},{}));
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
