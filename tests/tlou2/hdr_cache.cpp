// SPDX-License-Identifier: GPL-2.0-or-later
#include "shader_recompiler/specialization.h"
#include <cassert>
#include "shader_recompiler/frontend/tlou2_mask.h"
using namespace Shader;

struct View {
    bool is_array{}, is_depth{}, is_written{};
    struct { unsigned count{}; } table;
    unsigned NumBindings(const Info&) const { return 1; }
};
int main(int argc, char**) {
    using namespace Shader::Gcn;
    for (unsigned mode=0; mode<8; ++mode) {
        std::array<GcnInst,5> code{};
        std::array<u32,6> pc{0,4,12,16,20,28};
        auto& v=code[1];
        v.category=InstCategory::VectorALU;
        v.opcode=Opcode::V_MOV_B32;
        v.length=8;
        v.src_count=1;
        v.src[0].field=OperandField::ScalarGPR;
        v.src[0].code=20;
        auto& m=code[2];
        m.opcode=Opcode::S_ANDN2_B64;
        m.length=4;
        m.src_count=2;
        m.dst_count=1;
        m.dst[0].field=m.src[0].field=m.src[1].field=OperandField::ScalarGPR;
        m.dst[0].code=4;
        m.src[0].code=4;
        m.src[1].code=10;
        code[3]=m;
        code[4]=v;
        if (mode==1) v.src[0].code=5;
        if (mode==2) v.src[0].code=9;
        if (mode==3) v.src[0].field=OperandField::Scc;
        if (mode==4) v.category=InstCategory::ScalarALU;
        if (mode==5) m.src[0].field=OperandField::Undefined;
        if (mode==6) {v.dst_count=1;v.dst[0]=m.dst[0];}
        if (mode==7) code[3].opcode=Opcode::S_MOV_B32;
        const auto n=HoistServedMask(code,pc,1,4);
        assert(n==(mode==0 ? 2u : mode==7 ? 1u : 0u));
        assert(code[1+n].opcode==Opcode::V_MOV_B32);
        assert(pc[1]==4 && pc[4]==20 && pc[5]==28);
        for (unsigned j=1;j<4;j++) assert(pc[j+1]-pc[j]==code[j].length);
    }
    static_assert(Tlou2::ResolveShape(1280,720,1,1,1,1));
    static_assert(!Tlou2::ResolveShape(1920,1080,1,1,1,1));
    static_assert(!Tlou2::ResolveShape(1280,720,2,1,1,1));
    static_assert(!Tlou2::ResolveShape(1280,720,1,2,1,1));
    static_assert(!Tlou2::ResolveShape(1280,720,1,1,2,1));
    static_assert(!Tlou2::ResolveShape(1280,720,1,1,1,4));
    Info info{};
    View view{};
    auto image = AmdGpu::Image::Null(false);
    image.base_address = 16;
    image.num_format = u64(AmdGpu::NumberFormat::Float);
    auto key = [&](AmdGpu::DataFormat fmt) {
        ImageSpecialization spec{};
        image.data_format = u64(fmt);
        StageSpecialization::ImageFields120(spec,view,image,info);
        return spec;
    };
    const bool active = argc > 1;
    for (auto hash : {0xf74ff20b25ba2971ULL,0x627393331dab8ef9ULL,0x62739333b205bedfULL,1ULL}) {
        info.pgm_hash = hash;
        const auto a = key(AmdGpu::DataFormat::Format10_11_11);
        const auto b = key(AmdGpu::DataFormat::Format16_16_16_16);
        assert((a != b) == (active && hash != 1));
        assert(!b.tlou_packed_hdr);
    }
    info.pgm_hash = Tlou2::ResolveHash;
    for (View v : {View{.is_depth=true}, View{.is_written=true}, View{.table={1}}}) {
        view = v;
        assert(!key(AmdGpu::DataFormat::Format10_11_11).tlou_packed_hdr);
    }
}
