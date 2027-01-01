// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <atomic>
#include <cstdio>
#include "shader_recompiler/ir/ir_emitter.h"
#include "shader_recompiler/ir/program.h"
#include "shader_recompiler/tlou2_gpu.h"

namespace Shader::Tlou2 {
// R31 Android trace. The same single-channel spike reaches both downsampling
// passes and the temporal resolve. Do not filter arbitrary colors or UI.
constexpr float HdrFloor=128.f, HdrRatio=16.f;
inline IR::F32 RepairGreen(IR::IREmitter& ir, IR::F32 r, IR::F32 g, IR::F32 b) {
    const auto limit=ir.FPMax(ir.Imm32(HdrFloor),ir.FPMul(ir.FPMax(r,b),ir.Imm32(HdrRatio)));
    const auto neutral=ir.FPMul(ir.FPAdd(r,b),ir.Imm32(0.5f));
    return IR::F32{ir.Select(ir.FPGreaterThan(g,limit),neutral,g)};
}
// Vulkan without maintenance8 permits dynamic offsets for gather only.
// At level zero or with one mip, move the signed texel offset into normalized
// UV. Query the bound view so a resolution change never bakes in an extent.
inline unsigned LowerSampleOffsets(IR::Program& program) {
    using namespace IR;
    const auto& info = program.info;
    if (!Enabled() || !HdrConsumer(info.pgm_hash)) return 0;
    unsigned count = 0;
    for (auto* block : program.blocks) {
        for (auto it = block->begin(); it != block->end(); ++it) {
            auto& inst = *it;
            unsigned arg;
            bool explicit_lod = false;
            switch (inst.GetOpcode()) {
            case Opcode::ImageSampleExplicitLod: explicit_lod = true; [[fallthrough]];
            case Opcode::ImageSampleImplicitLod: arg = 3; break;
            case Opcode::ImageSampleDrefExplicitLod: explicit_lod = true; [[fallthrough]];
            case Opcode::ImageSampleDrefImplicitLod:
            case Opcode::ImageGradient: arg = 4; break;
            default: continue;
            }
            const auto offset = inst.Arg(arg);
            if (offset.IsEmpty() || offset.IsImmediate() || !inst.Arg(0).IsImmediate()) continue;
            const auto* def = offset.Inst();
            if (def->GetOpcode() == Opcode::CompositeConstructU32x2 &&
                def->AreAllArgsImmediates()) continue;
            const auto slot = inst.Arg(0).U32() & 0xffff;
            if (slot >= info.images.size()) continue;
            const auto& desc = info.images[slot];
            if (desc.table.count || desc.is_written) continue;
            const auto image = desc.GetSharp(info);
            if (!image || image.IsCube() ||
                image.GetViewType(desc.is_array) != AmdGpu::ImageType::Color2D) continue;
            if (image.NumLevels() != 1 && !(explicit_lod && inst.Arg(arg-1).IsImmediate() &&
                                            inst.Arg(arg-1).F32() == 0.0f)) continue;
            IREmitter ir{*block,it};
            const auto size = ir.ImageQueryDimension(inst.Arg(0), ir.Imm32(0u), ir.Imm1(false),
                                                      inst.Flags<TextureInstInfo>());
            const auto uv = inst.Arg(1);
            const auto axis = [&](u32 n) {
                const U32 dim{ir.CompositeExtract(size,n)};
                const auto scale = ir.ConvertUToF(32,32,ir.IMax(dim,ir.Imm32(1u),false));
                const auto delta = ir.ConvertSToF(32,32,ir.CompositeExtract(offset,n));
                return F32{ir.FPAdd(F32{ir.CompositeExtract(uv,n)},ir.FPDiv(delta,scale))};
            };
            const auto x = axis(0), y = axis(1);
            inst.SetArg(1,ir.CompositeConstruct(x,y));
            inst.SetArg(arg,Value{});
            ++count;
        }
    }
    if (count)
        std::fprintf(stderr,"TLOU2 UV offset hash=%016llx samples=%u\n",
                     (unsigned long long)info.pgm_hash,count);
    return count;
}

inline unsigned GuardHdrReads(IR::Program& program) {
    using namespace IR;
    auto& info=program.info;
    if (!Enabled() || !HdrConsumer(info.pgm_hash)) return 0;
    unsigned count=0;
    for (auto* block:program.blocks) {
        for (auto it=block->begin();it!=block->end();++it) {
            auto& inst=*it;
            const auto op=inst.GetOpcode();
            if (op!=Opcode::ImageRead && op!=Opcode::ImageSampleImplicitLod &&
                op!=Opcode::ImageSampleExplicitLod) continue;
            if (!inst.Arg(0).IsImmediate() || !inst.HasUses()) continue;
            const auto slot=inst.Arg(0).U32()&0xffff;
            if (slot>=info.images.size()) continue;
            const auto& desc=info.images[slot];
            if (desc.is_depth || desc.table.count || desc.is_written) continue;
            const auto image=desc.GetSharp(info);
            if (!image || image.GetDataFmt()!=AmdGpu::DataFormat::Format10_11_11 ||
                image.GetNumberFmt()!=AmdGpu::NumberFormat::Float) continue;
            const auto users=inst.Uses();
            IREmitter ir{*block,std::next(it)};
            const Value rgba{&inst};
            const F32 r{ir.CompositeExtract(rgba,0)},g{ir.CompositeExtract(rgba,1)},
                      b{ir.CompositeExtract(rgba,2)};
            const auto safe=ir.CompositeInsert(rgba,RepairGreen(ir,r,g,b),1);
            for (const auto& [user,index]:users) user->SetArg(index,safe);
            ++count;
        }
    }
    static std::atomic_uint logs{};
    if (logs.fetch_add(1)<24)
        std::fprintf(stderr,"TLOU2 HDR input hash=%016llx reads=%u\n",
                     (unsigned long long)info.pgm_hash,count);
    return count;
}
}
