// SPDX-License-Identifier: GPL-2.0-or-later
#include "shader_recompiler/ir/passes/tlou2_fog.h"
#include <cassert>
#include "shader_recompiler/ir/passes/tlou2_sample_index.h"
#include "shader_recompiler/ir/passes/tlou2_cube.h"
#include "shader_recompiler/tlou2_table_limits.h"
#include "shader_recompiler/ir/passes/tlou2_phi.h"
#include "shader_recompiler/ir/passes/tlou2_split.h"
#include "shader_recompiler/ir/passes/tlou2_buffer_phi.h"
#include "shader_recompiler/ir/passes/tlou2_scalar_table.h"
#include "shader_recompiler/ir/passes/tlou2_raw_srt.h"
#include "shader_recompiler/ir/passes/tlou2_hdr.h"
#include "shader_recompiler/ir/passes/tlou2_srt_offset.h"
#include "shader_recompiler/ir/passes/tlou2_srt_range.h"
#include <array>
#include <cstdio>
#include "srt_fixture.inc"

#include "shader_recompiler/frontend/tlou2_vertex.h"
#include "shader_recompiler/frontend/tlou2_addr64.h"
#include "shader_recompiler/frontend/tlou2_interp.h"
#include "shader_recompiler/backend/spirv/tlou2_per_vertex.h"
#include <csignal>
#include <sys/mman.h>
#include <unistd.h>

__thread sigjmp_buf* runtime_fault_recover = nullptr;
static void Recover(int sig) {
    if (runtime_fault_recover) siglongjmp(*runtime_fault_recover,1);
    _exit(128+sig);
}
// Host fixture doesn't link the Android guest memory reader.
void Shader::Info::RefreshGowTable(const Shader::ImageResource&) { std::abort(); }
static void TestFreshSnapshot(bool active) {
    Shader::Info info{};
    std::array<u32, 2> root{7, 9};
    info.user_data = root;
    info.srt_info.flattened_bufsize_dw = 32;
    info.flattened_ud_buf.assign(32, 0xdeadbeefu);
    info.RefreshFlatBuf();
    assert(info.flattened_ud_buf[0] == 7 && info.flattened_ud_buf[1] == 9);
    if (active) {
        for (size_t i=2; i<info.flattened_ud_buf.size(); ++i)
            assert(info.flattened_ud_buf[i] == 0);
    } else {
        assert(info.flattened_ud_buf[31] == 0xdeadbeefu);
    }
}
static void TestVertex() {
    using namespace Shader;
    Info vs{};
    std::array<u32,4> data{};
    vs.user_data = data;
    AmdGpu::Buffer desc{};
    desc.data_format = 4;
    desc.num_records = 64;
    std::memcpy(data.data(), &desc, sizeof(desc));
    Gcn::VertexAttribute attr{};
    attr.sgpr_base = IR::NumScalarRegs;
    Gcn::FetchShaderData fetch{};
    fetch.attributes.push_back(attr);
    {
        Tlou2::VertexScope snapshot;
        assert(snapshot.Capture(vs,fetch,[](auto b){ return b.data_format == 4; }));
        data.fill(0);
        assert(attr.GetSharp(vs).num_records == 64);
    }
    assert(!attr.GetSharp(vs).num_records);
    assert(!Tlou2::ReadVertex(vs,3,0,desc));
    assert(!Tlou2::ReadVertex(vs,0,0,desc));
    assert(!Tlou2::ReadVertex(vs,IR::NumScalarRegs,1,desc));
#ifdef MAP_32BIT
    const auto page = sysconf(_SC_PAGESIZE);
    auto* mapping = mmap(nullptr,page,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS|MAP_32BIT,-1,0);
    assert(mapping!=MAP_FAILED);
    std::memcpy(data.data(),&mapping,sizeof(mapping));
    std::memcpy(mapping,&desc,sizeof(desc));
    assert(Tlou2::ReadVertex(vs,0,0,desc) && desc.num_records==64);
    assert(!mprotect(mapping,page,PROT_NONE));
    struct sigaction sa{}, prev{};
    sa.sa_handler = Recover;
    sa.sa_flags = SA_NODEFER;
    assert(!sigaction(SIGSEGV,&sa,&prev));
    sigjmp_buf prior;
    if (sigsetjmp(prior, 0)) std::abort();
    runtime_fault_recover=&prior;
    assert(!Tlou2::ReadVertex(vs,0,0,desc));
    assert(runtime_fault_recover==&prior);
    runtime_fault_recover=nullptr;
    assert(!sigaction(SIGSEGV,&prev,nullptr));
    assert(!munmap(mapping,page));
#endif
}

using namespace Shader;
using namespace Shader::IR;
// Evaluate only the scalar operations in the emitted HDR guard. Optional
// binary input consists of RGB float32 triples without headers.
static float EvalGreen(Value v,const std::array<float,3>& rgb) {
    if (v.IsImmediate()) return v.F32();
    auto* op=v.Inst();
    auto child=[&](int index){return EvalGreen(op->Arg(index),rgb);};
    switch(op->GetOpcode()) {
    case Opcode::CompositeExtractF32x4: return rgb.at(op->Arg(1).U32());
    case Opcode::FPAdd32: return child(0)+child(1);
    case Opcode::FPMul32: return child(0)*child(1);
    case Opcode::FPMax32: return std::max(child(0),child(1));
    case Opcode::FPOrdGreaterThan32: return child(0)>child(1);
    case Opcode::SelectF32: return child(0) ? child(1) : child(2);
    default: std::abort();
    }
}
static void TestFogTable(bool active) {
    struct Snapshot {
        std::array<u32, 8 * 17> words{};
        std::span<const u32> FlatUserData() const { return words; }
    } snapshot;
    ImageResource resource{};
    resource.table.count = 17;
    auto slot = [&](unsigned i, bool volume, bool invalid=false) {
        auto image = AmdGpu::Image::Null(false);
        image.type = u64(volume ? AmdGpu::ImageType::Color3D : AmdGpu::ImageType::Color2D);
        image.base_address = (i+1)*16;
        image.depth = volume ? 63 : 0;
        image.width = 127;
        image.height = 71;
        image.pitch = 127;
        image.last_level = invalid ? 15 : 0;
        std::memcpy(snapshot.words.data()+8*i, &image, sizeof(image));
    };
    slot(0,false);
    auto cube=AmdGpu::Image::Null(false);
    cube.type=u64(AmdGpu::ImageType::Cube);
    cube.base_address=32;
    cube.width=cube.height=cube.pitch=127;
    std::memcpy(snapshot.words.data()+8,&cube,sizeof(cube));
    assert(!resource.GetSharp(snapshot).IsCube());
    resource.is_cube_table=true;
    assert(resource.GetSharp(snapshot).IsCube()==active);
    resource.is_cube_table=false;
    for (u32 i=1;i<=7;i++) slot(i,true);
    assert(resource.GetSharp(snapshot).Address() == (active ? 8192u : 4096u));
    assert(resource.GetTableSharp(snapshot, 7).Address() == 32768);
    // A structurally plausible but unmapped volume must not win the type
    // vote or shift the indices of the remaining entries.
    g_tlou2_table_image_valid=[](const AmdGpu::Image& image,bool) {
        return image.GetType()!=AmdGpu::ImageType::Color3D;
    };
    assert(resource.GetSharp(snapshot).Address()==4096u);
    assert(bool(resource.GetTableSharp(snapshot,7))==!active);
    g_tlou2_table_image_valid=nullptr;
    assert(!resource.GetTableSharp(snapshot, 8));
    resource.is_written = true;
    assert(resource.NumBindings(snapshot) == 17);
    assert(!resource.GetTableSharp(snapshot, 16));
    assert(!resource.GetTableSharp(snapshot, 17));
    snapshot.words.fill(0);
    slot(0,true);
    for (u32 i=1;i<=6;i++) slot(i,false);
    assert(resource.GetSharp(snapshot).Address() == (active ? 8192u : 4096u));
    snapshot.words.fill(0);
    slot(0,false,true);
    slot(1,true);
    assert(resource.GetSharp(snapshot).Address() == (active ? 8192u : 4096u));
    snapshot.words.fill(0);
    assert(!resource.GetSharp(snapshot));
    slot(0,false);
    snapshot.words[4] &= ~(0x3fffu << 13);
    assert(bool(resource.GetTableSharp(snapshot,0)) == !active);
    puts("Fog volume, stale 2D and 3D descriptors, null sink and holes OK");
}

static void TestShaderResources() {
    Shader::Info info{};
    static_assert(Shader::ImageResource::MipBindings(0, 15) == 16);
    static_assert(Shader::ImageResource::MipBindings(7, 7) == 1);
    static_assert(Shader::ImageResource::MipBindings(15, 0) == 1);
    info.buffers.resize(64);
    info.images.resize(96);
    info.samplers.resize(32);
    info.fmasks.resize(8);
    for (bool packed : {false, true}) {
        Shader::PushData push{};
        push.motion_param = 0xabcd;
        push.scene_size = 0x1234;
        const auto count = packed ? 64u : 40u;
        const auto mask = packed ? 15u : 255u;
        assert(push.OffsetCapacity(packed) == count);
        for (unsigned round = 0; round <= mask; ++round) {
            for (unsigned i = count; i--;) push.AddOffset(i, (i + round) & mask, packed);
            for (unsigned i = 0; i < count; ++i) {
                const auto bit = i * (packed ? 4u : 8u);
                unsigned word{};
                std::memcpy(&word, push.buf_offsets.data() + (bit / 32) * 4, 4);
                assert(((word >> (bit % 32)) & mask) == ((i + round) & mask));
            }
            assert(push.motion_param == 0xabcd && push.scene_size == 0x1234);
        }
    }
}

static void TestArmOffsets() {
    using namespace Shader::Arm64Srt;
    using Shader::Tlou2::FoldOffset;
    static_assert(FoldOffset(Opcode::IAdd32,0xffffffffu,2)==1);
    static_assert(FoldOffset(Opcode::ISub32,0,1)==0xffffffffu);
    static_assert(FoldOffset(Opcode::IMul32,0x80000001u,2)==2);
    static_assert(FoldOffset(Opcode::ShiftLeftLogical32,1,31)==0x80000000u);
    static_assert(FoldOffset(Opcode::ShiftRightLogical32,0x80000000u,31)==1);
    static_assert(FoldOffset(Opcode::BitwiseAnd32,31,15)==15);
    static_assert(!FoldOffset(Opcode::ShiftLeftLogical32,1,32));
    static_assert(!FoldOffset(Opcode::ShiftRightLogical32,1,32));
    static_assert(!FoldOffset(Opcode::Phi,0,0));
    Common::ObjectPool<Inst> pool(128);
    Info info{};
    info.pgm_hash=0x62739333ae681990ULL;
    Program p(info);
    Block entry(pool),left(pool),right(pool),join(pool);
    p.blocks={&entry,&left,&right,&join};
    p.post_order_blocks={&join,&left,&right,&entry};
    IREmitter emit(entry);
    auto reg=emit.GetUserData(static_cast<ScalarReg>(0));
    {
        for (auto hash : {0x5135f988c8256b0bULL,0x5135f988a8172b41ULL}) {
            const auto k=Tlou2::SampleIndex(emit,reg,hash,32,false,true);
            assert(k.TryInst() && k.TryInst()->GetOpcode()==Opcode::UMin32);
            assert(k.TryInst()->Arg(1).U32()==31);
        }
        assert(Tlou2::SampleIndex(emit,reg,0x1234,32,false,true)==reg);
        assert(Tlou2::SampleIndex(emit,reg,0x1234,17,true,true).TryInst()->Arg(1).U32()==16);
        const auto cond=emit.IEqual(reg,emit.Imm32(1u));
        auto face=[&](float f) { return emit.Select(cond,emit.Imm32(f+1),emit.Imm32(f)); };
        auto sample=[&](Value id) {
            return Tlou2::CubeCoordinates(*emit.ImageSampleRaw(reg,reg,id,id,id,id,{}).TryInst());
        };
        assert(!sample(face(4)));
        assert(!sample(emit.Select(cond,face(4),emit.Select(cond,face(0),face(2)))));
        assert(sample(emit.Select(cond,face(4),emit.Select(cond,face(2),face(0)))));
    }
    auto pair=emit.CompositeConstruct(reg,emit.GetUserData(static_cast<ScalarReg>(1)));
    auto& phi=*join.PrependNewInst(join.begin(),Opcode::Phi);
    phi.SetFlags(Type::U32);
    phi.AddPhiOperand(&left,Value{8u});
    phi.AddPhiOperand(&right,Value{64u});
    std::array<Inst*,9> uses{};
    for (unsigned i=0;i<9;++i) {
        auto& shift=*join.PrependNewInst(join.end(),Opcode::ShiftRightLogical32,{Value{&phi},Value{2u}});
        auto& add=*join.PrependNewInst(join.end(),Opcode::IAdd32,{Value{&shift},Value{i}});
        auto& load=*join.PrependNewInst(join.end(),Opcode::ReadConst,{pair,Value{&add}});
        uses[i]=&*join.PrependNewInst(join.end(),Opcode::IAdd32,{Value{&load},Value{1u}});
    }
    assert(Tlou2::SplitOffsetReads(p,[](auto*){return false;})==9);
    ArmFixture::SrtProgram code{SrtMagic,OpPushImm,0};
    for (unsigned i=0;i<9;++i) {
        auto* merged=uses[i]->Arg(0).Inst();
        for (unsigned edge=0;edge<2;++edge) {
            auto offset=merged->Arg(edge).Inst()->Arg(1);
            assert(offset.IsImmediate() && offset.U32()==(edge ? 16u : 2u)+i);
            code.insert(code.end(),{OpCopyImm,offset.U32(),2*i+edge});
        }
    }
    ArmFixture::PassInfo pass;
    auto literal=[&](Opcode op,u32 a,u32 b,SrtOp kind,u32 result) {
        auto& inst=*left.PrependNewInst(left.end(),op,{Value{a},Value{b}});
        ArmFixture::SrtProgram expr;
        assert(ArmFixture::EmitComputeOffsetOp(expr,pass,&inst,kind,2));
        assert(expr==ArmFixture::SrtProgram({OpImm,result}));
        code.insert(code.end(),expr.begin(),expr.end());
        code.insert(code.end(),{OpCopyDyn,18u+result});
    };
    literal(Opcode::IAdd32,2,9,OpAdd,11);
    literal(Opcode::ISub32,7,3,OpSub,4);
    literal(Opcode::IMul32,4,3,OpMul,12);
    literal(Opcode::BitwiseAnd32,19,15,OpAnd,3);
    literal(Opcode::ShiftLeftLogical32,2,2,OpShl,8);
    literal(Opcode::ShiftRightLogical32,64,2,OpShr,16);
    auto& dynamic=*left.PrependNewInst(left.end(),Opcode::IAdd32,{reg,Value{7u}});
    ArmFixture::SrtProgram expr;
    assert(ArmFixture::EmitComputeOffsetOp(expr,pass,&dynamic,OpAdd,2));
    assert(expr==ArmFixture::SrtProgram({OpUserData,0,OpImm,7,OpAdd}));
    code.insert(code.end(),{OpPop,OpEnd});
    const auto native=Compile(code);
    assert(!native.empty());
    if (const char* path=std::getenv("TLOU2_TEST_ARM_CODE")) {
        auto* f=std::fopen(path,"wb");
        assert(f && std::fwrite(native.data(),4,native.size(),f)==native.size());
        std::fclose(f);
    }
    std::puts("SRT: 9 split reads, 18 offsets, 6 literal operations and dynamic encoding OK");
}
int main(int argc, char**) {
    TestShaderResources();
    static_assert(Tlou2::GraphicsTableLimit(16777216,16777216,16777216)==8);
    static_assert(Tlou2::GraphicsTableLimit(96,5000,5000)==0);
    static_assert(Tlou2::GraphicsTableLimit(1024,790,1024)==2);
    static_assert(Tlou2::GraphicsTableLimit(1024,945,1024)==3);
    static_assert(Tlou2::GraphicsTableLimit(1024,5000,95)==0);
    {
        Inst a{Opcode::Phi, 0}, b{Opcode::Phi, 0}, c{Opcode::Phi, 0};
        auto same = [](Value x, Value y) { return x == y; };
        a.AddPhiOperand(nullptr, Value{&b});
        b.AddPhiOperand(nullptr, Value{&c});
        c.AddPhiOperand(nullptr, Value{&a});
        assert(!UniformSharpIndex(&a, same));
        b.AddPhiOperand(nullptr, Value{17u});
        c.AddPhiOperand(nullptr, Value{17u});
        assert(UniformSharpIndex(&a, same)->U32() == 17u);
        a.AddPhiOperand(nullptr, Value{19u});
        assert(!UniformSharpIndex(&a, same));
        a.Invalidate();
        b.Invalidate();
        c.Invalidate();
    }
    const bool active = argc > 1;
    for (unsigned mode=0; mode<8; ++mode) {
        Common::ObjectPool<Inst> pool(128);
        Info info{};
        info.pgm_hash=mode==4 ? 1 : Tlou2::ResolveHash;
        auto image=AmdGpu::Image::Null(false);
        image.type=u64(AmdGpu::ImageType::Color2D);
        image.base_address=16;
        image.width=127;
        image.height=71;
        image.pitch=mode==5 ? 15 : 127;
        image.last_level=(mode==2 || mode==3) ? 2 : 0;
        image.data_format=u64(AmdGpu::DataFormat::Format10_11_11);
        image.num_format=u64(AmdGpu::NumberFormat::Float);
        auto& desc=info.images.emplace_back();
        std::memcpy(desc.sharp_fetch.immediates.data(),&image,sizeof(image));
        assert(bool(desc.GetSharp(info)) == !(active && mode==5));
        Program program(info);
        Block block(pool);
        program.blocks={&block};
        IREmitter ir(block);
        auto uv=ir.CompositeConstruct(ir.Imm32(.25f),ir.Imm32(.75f));
        const auto dx=mode==1 ? ir.Imm32(1u) : ir.GetUserData(ScalarReg(0));
        const auto offset=ir.CompositeConstruct(dx,ir.Imm32(-2));
        auto sample=mode==6 ? ir.ImageSampleImplicitLod(Value{0u},uv,{},offset,{}) :
                    mode==7 ? ir.ImageGather(Value{0u},uv,offset,{}) :
                    ir.ImageSampleExplicitLod(Value{0u},uv,ir.Imm32(mode==2 ? 1.f : 0.f),offset,{});
        const bool lower=active && (mode==0 || mode==3 || mode==6);
        assert(Tlou2::LowerSampleOffsets(program)==unsigned(lower));
        if (lower) {
            assert(sample.Inst()->Arg(3).IsEmpty());
            auto* coords=sample.Inst()->Arg(1).Inst();
            assert(coords->GetOpcode()==Opcode::CompositeConstructF32x2);
            assert(coords->Arg(0).Inst()->GetOpcode()==Opcode::FPAdd32);
            assert(Tlou2::LowerSampleOffsets(program)==0);
        } else assert(sample.Inst()->Arg(1)==uv);
    }
    puts("Signed UV lowering, mip, invalid descriptor, gather and constant paths OK");
    TestFogTable(active);
    TestFreshSnapshot(active);
    static_assert(Tlou2::ContiguousTableBytes(0x4000000,0x2000000,32)==1024);
    static_assert(Tlou2::ContiguousTableBytes(0x2000041,0x2000000,32)==64);
    static_assert(Tlou2::ContiguousTableBytes(0x2000000,0x2000001,32)==0);
    static_assert(Tlou2::ContiguousTableBytes(0x4000000,0x2000000,16)==512);
    static_assert(Tlou2::TableReadFits(64,32,32));
    static_assert(!Tlou2::TableReadFits(64,33,32));
    static_assert(!Tlou2::TableReadFits(64,64,1));
    {
        Common::ObjectPool<Inst> slab(32);
        Block block(slab);
        IREmitter ir(block);
        const auto lane=ir.GetUserData(static_cast<ScalarReg>(0));
        const U32 first{ir.IMul(lane,ir.Imm32(2u))};
        const U32 second{ir.IMul(first,ir.Imm32(4u))};
        const U32 addr{ir.IAdd(second,ir.Imm32(0x800004u))};
        Value extracted;
        u32 offset{}, stride{};
        assert(Tlou2::SplitNestedSrtOffset(addr,extracted,offset,stride));
        assert(extracted==lane && offset==0x2000010u && stride==32);
        const U32 bad{ir.BitwiseOr(second,ir.Imm32(8u))};
        assert(!Tlou2::SplitNestedSrtOffset(bad,extracted,offset,stride));
    }
    for (unsigned mode=0;mode<6;++mode) {
        Common::ObjectPool<Inst> pool(64);
        Info info{};
        info.pgm_hash=mode==1 ? 0x627393331dab8ef9ULL :
                      mode==2 ? 0x62739333b205bedfULL :
                      mode==3 ? 0x62739333b205bed0ULL : 0xf74ff20b25ba2971ULL;
        auto image=AmdGpu::Image::Null(false);
        image.type=u64(AmdGpu::ImageType::Color2D);
        image.base_address=16;
        image.pitch=127;
        image.data_format=u64(mode==4 ? AmdGpu::DataFormat::Format32 :
                                        AmdGpu::DataFormat::Format10_11_11);
        image.num_format=u64(AmdGpu::NumberFormat::Float);
        auto& desc=info.images.emplace_back();
        desc.is_written=mode==5;
        std::memcpy(desc.sharp_fetch.immediates.data(),&image,sizeof(image));
        Program program(info);
        Block block(pool);
        program.blocks={&block};
        auto& read=*block.PrependNewInst(block.end(),Opcode::ImageRead,
                                        {Value{0u},Value{0u},Value{0u},Value{0u}});
        IREmitter ir(block);
        auto use=ir.CompositeExtract(Value{&read},1);
        const unsigned n=Tlou2::GuardHdrReads(program);
        assert(n==unsigned(active && mode<3));
        auto* src=use.Inst()->Arg(0).Inst();
        if (!n) {assert(src==&read);continue;}
        assert(src->Arg(0).Inst()==&read && src->Arg(2).U32()==1);
        assert(src->Arg(1).Inst()->GetOpcode()==Opcode::SelectF32);
        assert(src->Arg(1).Inst()->Arg(2).Inst()->Arg(0).Inst()==&read);
        const auto green=src->Arg(1);
        assert(EvalGreen(green,{0.5f,7424.f,0.25f})==0.375f);
        assert(EvalGreen(green,{324.f,8192.f,156.f})==240.f);
        assert(EvalGreen(green,{0.f,128.f,0.f})==128.f);
        assert(EvalGreen(green,{10.f,160.f,1.f})==160.f);
        assert(EvalGreen(green,{10.f,161.f,1.f})==5.5f);
        assert(EvalGreen(green,{816.f,624.f,352.f})==624.f);
        if (const char* path=std::getenv("TLOU2_TEST_RGB")) {
            FILE* in=std::fopen(path,"rb");
            assert(in);
            unsigned count=0,changed=0;
            std::array<float,3> px;
            while (std::fread(px.data(),sizeof(px),1,in)==1) {
                const float value=EvalGreen(green,px);
                const bool spike=px[1]>128.f && px[1]>16.f*std::max(px[0],px[2]);
                assert(value==(spike ? (px[0]+px[2])*0.5f : px[1]));
                changed+=value!=px[1];
                if (++count%5184==0) {
                    std::printf("HDR replay mode=%u grid=%u changed=%u\n",mode,count/5184,changed);
                    changed=0;
                }
            }
            assert(count && count%5184==0 && !std::ferror(in));
            std::fclose(in);
        }
    }
    for (unsigned mode=0;mode<10;++mode) {
        Common::ObjectPool<Inst> arena(64);
        Info info{};
        Program program(info);
        Block entry(arena), left(arena), right(arena), join(arena);
        program.blocks={&entry,&left,&right,&join};
        program.post_order_blocks={&join,&left,&right,&entry};
        auto& root=mode==7 ? join : mode==2 ? left : entry;
        auto& pair=*root.PrependNewInst(root.end(),Opcode::CompositeConstructU32x2,
                                       {Value{8u},Value{0u}});
        if (mode==7) {
            IREmitter ir(entry);
            pair.SetArg(0,ir.GetUserData(static_cast<ScalarReg>(0)));
            pair.SetArg(1,ir.GetUserData(static_cast<ScalarReg>(1)));
        }
        auto& index=*join.PrependNewInst(join.begin(),Opcode::Phi);
        index.SetFlags(Type::U32);
        index.AddPhiOperand(&left,Value{4u});
        index.AddPhiOperand(mode==3 ? &join : &right,Value{mode==1 ? 4u : 16u});
        Value offset{&index};
        if(mode==8 || mode==9) {
            offset=Value{&*join.PrependNewInst(join.end(),mode==8?Opcode::UMin32:Opcode::UMax32,
                {mode==8?Value{12u}:offset,mode==8?offset:Value{8u}})};
        }
        if(mode==5 || mode==6) {
            offset=Value{&*join.PrependNewInst(join.end(),Opcode::ShiftRightLogical32,{offset,Value{2u}})};
            offset=Value{&*join.PrependNewInst(join.end(),Opcode::IAdd32,{mode==5?offset:Value{9u},mode==5?Value{9u}:offset})};
        }
        auto& read=*join.PrependNewInst(join.end(),Opcode::ReadConst,{Value{&pair},offset});
        auto& add=*join.PrependNewInst(join.end(),Opcode::IAdd32,{Value{&read},Value{1u}});
        if (mode==4) program.post_order_blocks.clear();
        const auto count=Tlou2::SplitOffsetReads(program,[](const Inst*){return false;});
        if (!active || (mode!=0 && mode<5)) {
            assert(!count && add.Arg(0).Inst()==&read);
            continue;
        }
        assert(count==1);
        auto* result=add.Arg(0).Inst();
        assert(result->GetOpcode()==Opcode::Phi && result->NumArgs()==2);
        for (unsigned i=0;i<2;++i) {
            auto* pred=i ? &right : &left;
            auto* load=result->Arg(i).Inst();
            assert(result->PhiBlock(i)==pred && load->GetParent()==pred);
            assert(load->GetOpcode()==Opcode::ReadConst);
            assert(load->Arg(0).Inst()->GetParent()==&entry);
            if (mode==7) assert(load->Arg(0).Inst()->Arg(0)==pair.Arg(0));
            else assert(load->Arg(0).Inst()==&pair);
            auto word=load->Arg(1);
            const auto expected=mode==8 ? (i?12u:4u) : mode==9 ? (i?16u:8u) : (mode==5 || mode==6) ? (i ? 13u : 10u) : (i ? 16u : 4u);
            assert(word.IsImmediate() && word.U32()==expected);
        }
        assert(!Tlou2::SplitOffsetReads(program,[](const Inst*){return true;}));
    }
    // Descriptor PHIs must preserve four correlated words across edges,
    // including cases where component PHIs enumerate predecessors differently.
    for (unsigned mode=0; mode<5; ++mode) {
        Common::ObjectPool<Inst> pool(64);
        Info info{};
        Program program(info);
        Block entry(pool), left(pool), right(pool), join(pool);
        program.blocks={&entry,&left,&right,&join};
        program.post_order_blocks={&join,&left,&right,&entry};
        auto& a=*join.PrependNewInst(join.begin(),Opcode::Phi);
        a.SetFlags(Type::U32);
        a.AddPhiOperand(&left,Value{0x1000u});
        a.AddPhiOperand(&right,Value{0x2000u});
        auto& b=*join.PrependNewInst(join.begin(),Opcode::Phi);
        b.SetFlags(Type::U32);
        b.AddPhiOperand(&right,Value{20u});
        b.AddPhiOperand(mode==1 ? &right : &left,Value{10u});
        Value last{3u};
        if (mode==2) last=Value{&*right.PrependNewInst(right.end(),Opcode::UndefU32)};
        auto& handle=*join.PrependNewInst(join.end(),Opcode::CompositeConstructU32x4,
            {Value{&a},Value{&b},Value{64u},last});
        auto& load=*join.PrependNewInst(join.end(),mode==3 ? Opcode::LoadBufferU32x2 : Opcode::LoadBufferU32,
            {Value{&handle},Value{0u}});
        if (mode==4) program.post_order_blocks.clear();
        auto& use=*join.PrependNewInst(join.end(),mode==3 ? Opcode::CompositeExtractU32x2 : Opcode::IAdd32,
            {Value{&load},Value{0u}});
        const auto count=Tlou2::SplitBufferSharpPhis(program);
        if (!active || mode==1 || mode==2 || mode==4) {
            assert(count==0 && use.Arg(0).Inst()==&load);
            continue;
        }
        assert(count==1 && use.Arg(0).Inst()!=&load);
        unsigned seen=0;
        for (auto& inst:join) {
            if (inst.GetOpcode() != (mode==3?Opcode::LoadBufferU32x2:Opcode::LoadBufferU32)) continue;
            auto* sharp=inst.Arg(0).Inst();
            assert(sharp->Arg(0).U32()==(seen?0x2000u:0x1000u));
            assert(sharp->Arg(1).U32()==(seen?20u:10u));
            assert(sharp->Arg(2).U32()==64u && sharp->Arg(3).U32()==3u);
            ++seen;
        }
        assert(seen==2 && Tlou2::SplitBufferSharpPhis(program)==0);
    }
    // Correlated selects of descriptor words must never mix two V#s.
    for (bool mismatched:{false,true}) {
        Common::ObjectPool<Inst> pool(64);
        Block entry(pool);
        Info info{};
        Program program(info);
        program.blocks={&entry};
        program.post_order_blocks={&entry};
        IREmitter ir(entry);
        auto a=ir.GetUserData(ScalarReg::S0), b=ir.GetUserData(ScalarReg::S1);
        auto cond=ir.IEqual(a,ir.Imm32(1));
        auto other=ir.IEqual(b,ir.Imm32(2));
        auto low=ir.Select(cond,ir.Imm32(0x1000),ir.Imm32(0x2000));
        auto high=ir.Select(mismatched?other:cond,ir.Imm32(10),ir.Imm32(20));
        auto sharp=ir.CompositeConstruct(low,high,ir.Imm32(64),ir.Imm32(3));
        auto& load=*entry.PrependNewInst(entry.end(),Opcode::LoadBufferU32,{sharp,Value{0u}});
        auto result=ir.IAdd(U32{&load},ir.Imm32(1));
        const auto count=Tlou2::SplitBufferSharpPhis(program);
        assert(count==(active && !mismatched ? 1u:0u));
        if (active && !mismatched) {
            unsigned seen=0;
            for (auto& inst:entry) if (inst.GetOpcode()==Opcode::LoadBufferU32) {
                auto* h=inst.Arg(0).Inst();
                assert(h->Arg(0).U32()==(seen?0x2000u:0x1000u));
                assert(h->Arg(1).U32()==(seen?20u:10u));
                ++seen;
            }
            assert(seen==2 && result.Inst()->Arg(0).Inst()->GetOpcode()==Opcode::SelectU32);
        }
    }
    // Rebuild uniform branch-local SRT reads without mixing descriptor words.
    for (unsigned mode=0;mode<3;++mode) {
        Common::ObjectPool<Inst> pool(128);
        Info info{};
        Program program(info);
        Block entry(pool),left(pool),right(pool),join(pool);
        program.blocks={&entry,&left,&right,&join};
        program.post_order_blocks={&join,&left,&right,&entry};
        IREmitter le(left),ri(right),ir(join);
        auto a=le.GetUserData(ScalarReg::S0), b=le.GetUserData(ScalarReg::S1);
        auto c=ri.GetUserData(ScalarReg::S2), d=ri.GetUserData(ScalarReg::S3);
        auto lp=le.CompositeConstruct(a,b), rp=ri.CompositeConstruct(c,d);
        auto lword=le.ReadConst(lp,le.Imm32(4));
        auto rword=ri.ReadConst(rp,mode==1?ri.GetAttributeU32(Attribute::LocalInvocationIndex,0):ri.Imm32(8));
        auto& phi=*join.PrependNewInst(join.begin(),Opcode::Phi);
        phi.SetFlags(Type::U32);phi.AddPhiOperand(&left,lword);phi.AddPhiOperand(&right,rword);
        auto h=ir.CompositeConstruct(U32{&phi},ir.Imm32(0),ir.Imm32(64),ir.Imm32(0));
        auto& load=*join.PrependNewInst(join.end(),Opcode::LoadBufferU32,{h,Value{0u}});
        auto use=ir.IAdd(U32{&load},ir.Imm32(1));
#ifdef TLOU2_BASELINE_R55
        assert(BaselineR55::SplitBufferSharpPhis(program)==0);
        assert(BaselineR55::SharpLocationFromSource(&phi)==u16(Type::U32));
        if (active && mode==0)
            std::puts("R55 vs R56: branch-local V# 0 -> 1; PHI false slot 512 -> rejected");
#endif
        const auto count=Tlou2::SplitBufferSharpPhis(program,mode==2?0:2);
        assert(count==(active && mode==0?1u:0u));
        if (active && mode==0) {
            unsigned seen=0;
            for (auto& inst:join) if (inst.GetOpcode()==Opcode::LoadBufferU32) {
                auto* word=inst.Arg(0).Inst()->Arg(0).Inst();
                assert(word->GetOpcode()==Opcode::ReadConst && word->GetParent()==&join);
                auto* pair=word->Arg(0).Inst();
                assert(pair->GetParent()==&join && word->Arg(1).U32()==(seen?8u:4u));
                assert(pair->Arg(0).Inst()->Arg(0).ScalarReg()==(seen?ScalarReg::S2:ScalarReg::S0));
                ++seen;
            }
            assert(seen==2 && use.Inst()->Arg(0).Inst()->GetOpcode()==Opcode::SelectU32);
        }
        assert(SharpFixture::SharpLocationFromSource(&phi)==UNKNOWN_LOCATION);
        auto* read=lword.Inst();read->SetFlags(u16(42));
        assert(SharpFixture::SharpLocationFromSource(read)==42);
        assert(SharpFixture::SharpLocationFromSource(a.Inst())==0);
        SharpFetch<AmdGpu::Buffer> fetch{};
        fetch.load_mask=1;fetch.offsets[0]=512;
        std::array<u32,16> flat{};
        AmdGpu::Buffer out{};
        assert(!fetch.Fetch(flat,&out));
        fetch.offsets[0]=0;flat[0]=0x12345678;
        assert(fetch.Fetch(flat,&out) && out.base_address==0x12345678);
    }
    // Correlated 12-word T#/S# selects and PHIs, including R128 and
    // sampler-only choices. Reject inconsistent edges and shared-budget overflow.
    for (unsigned mode=0;mode<8;++mode) {
        Common::ObjectPool<Inst> pool(256);
        Info info{};
        Program program(info);
        Block entry(pool),left(pool),right(pool),join(pool);
        program.blocks={&entry,&left,&right,&join};
        program.post_order_blocks={&join,&left,&right,&entry};
        IREmitter ei(entry),ir(join);
        auto ud=ei.GetUserData(ScalarReg::S0);
        auto cond=ei.IEqual(ud,ei.Imm32(1));
        auto other=ei.IEqual(ud,ei.Imm32(2));
        const bool phi_mode=mode==1 || mode==2;
        const auto word=[&](unsigned n) -> Value {
            if (mode==3 && n<8) return Value{100u+n};
            if (!phi_mode) return ir.Select(mode==4 && n==9?other:cond,
                                             ir.Imm32(100+n),ir.Imm32(200+n));
            auto& p=*join.PrependNewInst(join.begin(),Opcode::Phi);
            p.SetFlags(Type::U32);
            if (n%2==0) {
                p.AddPhiOperand(&left,Value{100+n});p.AddPhiOperand(&right,Value{200+n});
            } else {
                p.AddPhiOperand(&right,Value{200+n});
                p.AddPhiOperand(mode==2 && n==9?&right:&left,Value{100+n});
            }
            return Value{&p};
        };
        const auto v4=[&](unsigned n) {
            std::array<Value,4> values;
            for (unsigned i=0;i<4;++i) values[i]=word(n+i);
            return ir.CompositeConstruct(std::span<const Value>{values});
        };
        const auto lo=v4(0);
        const auto hi=mode==5?Value{}:v4(4);
        const auto sa=v4(8);
        const auto h=ir.ImageHandle(lo,hi);
        const auto coord=ir.CompositeConstruct(ir.Imm32(0.f),ir.Imm32(0.f),
                                               ir.Imm32(0.f),ir.Imm32(0.f));
        auto sample=ir.ImageSampleRaw(h,sa,coord,coord,coord,ir.Imm32(0.f),{});
        auto use=ir.CompositeExtract(sample,0);
        if (mode==7) {
            auto second=ir.ImageSampleRaw(h,sa,coord,coord,coord,ir.Imm32(0.f),{});
            (void)ir.CompositeExtract(second,0);
        }
        const auto count=Tlou2::SplitImageSharpPhis(program,mode==6?0:1);
        const bool valid=active && (mode==0 || mode==1 || mode==3 || mode==5);
        assert(count==(valid?1u:0u));
        if (valid) {
            unsigned seen=0;
            for (auto& inst:join) if (inst.GetOpcode()==Opcode::ImageSampleRaw) {
                const auto* handle=inst.Arg(0).Inst();
                const auto assert_part=[&](Value part,unsigned n) {
                    for (unsigned i=0;i<4;++i)
                        assert(part.Inst()->Arg(i).U32()==
                               (mode==3 && n<8?100u:seen?200u:100u)+n+i);
                };
                assert_part(handle->Arg(0),0);
                if (mode!=5) assert_part(handle->Arg(1),4);
                else assert(!handle->Arg(1).TryInst());
                assert_part(inst.Arg(1),8);
                ++seen;
            }
            assert(seen==2 && use.Inst()->Arg(0).Inst()!=sample.Inst());
        }
    }
    // Actual 16-byte V# table pattern in the Bachata flattening path.
    for (unsigned mode=0;mode<4;++mode) {
        Common::ObjectPool<Inst> pool(256);
        Block entry(pool);
        Info info{};
        Program program(info);
        program.blocks={&entry};
        program.post_order_blocks={&entry};
        IREmitter ir(entry);
        auto lo=ir.GetUserData(ScalarReg::S0),hi=ir.GetUserData(ScalarReg::S1);
        auto table=ir.CompositeConstruct(lo,hi);
        auto wrong=ir.CompositeConstruct(hi,lo);
        auto selector=ir.GetUserData(ScalarReg::S2);
        if(mode!=1) selector=ir.IMin(selector,ir.Imm32(3),false);
        auto offset=ir.IMul(selector,ir.Imm32(4));
        std::array<Value,4> words;
        for (u32 i=0;i<4;++i)
            words[i]=ir.ReadConst(mode==2 && i==3?wrong:table,ir.IAdd(offset,ir.Imm32(8+i)));
        auto& handle=*entry.PrependNewInst(entry.end(),Opcode::CompositeConstructU32x4,
                                              {words[0],words[1],words[2],words[3]});
        auto& load=*entry.PrependNewInst(entry.end(),Opcode::LoadBufferU32,{Value{&handle},Value{0u}});
        auto use=ir.IAdd(U32{&load},ir.Imm32(1));
        const auto count=Tlou2::SplitBoundedBufferTableReads(program,mode==3?2:3);
        assert(count==(active && mode==0 ?1u:0u));
        if(active && mode==0) {
            unsigned seen=0;
            for(auto& inst:entry) if(inst.GetOpcode()==Opcode::LoadBufferU32) {
                auto* h=inst.Arg(0).Inst();
                for(unsigned w=0;w<4;++w) {
                    auto* read=h->Arg(w).Inst();
                    assert(read->GetOpcode()==Opcode::ReadConst);
                    assert(read->Arg(1).U32()==8+seen*4+w);
                }
                ++seen;
            }
            assert(seen==4 && use.Inst()->Arg(0).Inst()->GetOpcode()==Opcode::SelectU32);
        }
    }
    // Recovered scalar range semantics: prove bounds without evaluating a
    // lane, and refuse wraparound, unbounded cycles and oversized spans.
    {
        Common::ObjectPool<Inst> pool(64);
        Block entry(pool), left(pool), right(pool);
        IREmitter ir(entry);
        auto v=ir.GetUserData(static_cast<ScalarReg>(0));
        auto mask=ir.BitwiseAnd(v,ir.Imm32(31));
        auto off=ir.IAdd(ir.IMul(mask,ir.Imm32(4)),ir.Imm32(20));
        auto r=Tlou2::BoundScalarTable(off);
        assert(r && r->first==20 && r->last==144 && r->stride==4);
        assert(!Tlou2::BoundScalarTable(v));
        auto min=ir.UMin(v,ir.Imm32(7));
        r=Tlou2::BoundScalarTable(ir.IAdd(min,ir.Imm32(800)));
        assert(r && r->first==800 && r->last==807);
        auto& phi=*entry.PrependNewInst(entry.begin(),Opcode::Phi);
        phi.SetFlags(Type::U32);
        phi.AddPhiOperand(&left,Value{4u});
        phi.AddPhiOperand(&right,Value{12u});
        r=Tlou2::BoundScalarTable(Value{&phi});
        assert(r && r->first==4 && r->last==12);
        phi.SetArg(1,Value{&phi});
        r=Tlou2::BoundScalarTable(Value{&phi});
        assert(r && r->first==4 && r->last==4);
        phi.SetArg(1,ir.IAdd(U32{&phi},ir.Imm32(1)));
        assert(!Tlou2::BoundScalarTable(Value{&phi}));
        auto capped=ir.BitwiseAnd(U32{&phi},ir.Imm32(7));
        r=Tlou2::BoundScalarTable(capped);
        assert(r && r->first==0 && r->last==7);
        assert(!Tlou2::BoundScalarTable(ir.IAdd(mask,ir.Imm32(0xfffffff0))));
        r=Tlou2::BoundScalarTable(ir.IMul(mask,ir.Imm32(256)));
        assert(r && r->first==0 && r->last==7936 && r->stride==256);
        assert(!Tlou2::BoundScalarTable(ir.BitwiseAnd(v,ir.Imm32(511))));
        assert(!Tlou2::BoundScalarTable(ir.IMul(mask,ir.Imm32(0x80000000))));
        r=Tlou2::BoundScalarTable(ir.LaneId());
        assert(r && r->last==63);
        r=Tlou2::BoundScalarTable(ir.BallotFindLsb(ir.Ballot(ir.Imm1(true))));
        assert(r && r->first==0 && r->last==63);
        assert(!Tlou2::BoundScalarTable(ir.BallotFindLsb(ir.Ballot(ir.Imm1(false)))));
        r=Tlou2::BoundScalarTable(ir.BallotFindLsb(ir.Imm64(u64{1}<<48)));
        assert(r && r->first==48 && r->last==48);
        auto lid=ir.GetAttributeU32(Attribute::LocalInvocationIndex,0);
        assert(!Tlou2::BoundScalarTable(lid));
        r=Tlou2::BoundScalarTable(lid,1024);
        assert(r && r->first==0 && r->last==1023);
    }
    {
        Common::ObjectPool<Inst> pool(64);
        Block entry(pool);
        IREmitter ir(entry);
        Info info{};
        std::array<u32,4> data{0x12340000,0x12,0,0};
        info.user_data=data;
        info.flattened_ud_buf.assign(data.begin(),data.end());
        auto low=ir.GetUserData(ScalarReg::S0);
        auto high=ir.GetUserData(ScalarReg::S1);
        auto pointer=ir.CompositeConstruct(low,high);
        {
            static_assert(Tlou2::SampledTableCount(0x306c42603ba4ae00ULL,true,false,false,0,0,32)==64);
            static_assert(Tlou2::SampledTableCount(0x306c42603ba4ae00ULL,false,false,false,0,0,32)==32);
            static_assert(Tlou2::SampledTableCount(0x306c42603ba4ae00ULL,true,false,false,0,32,32)==32);
            static_assert(Tlou2::TableBudgetUnits(64)==3 && Tlou2::TableBudgetUnits(32)==1);
            // The old matcher rejects two valid words at unrelated flat slots.
            // Verify all 8 descriptor reads have the same pointer and index.
            auto high2=ir.GetUserData(ScalarReg::S3);
            auto scattered=ir.CompositeConstruct(low,high2);
            auto varying=ir.GetUserData(ScalarReg::S2);
            auto base_offset=ir.IMul(varying,ir.Imm32(8));
            Optimization::SharpReference sharp{};
            sharp.num_dwords=8;
            for (u32 i=0;i<8;++i)
                sharp.dwords[i]=ir.ReadConst(scattered,ir.IAdd(base_offset,ir.Imm32(i)));
            Optimization::SrtGvnTable values;
            const auto match=TableFixture::MatchSharpTable(sharp,values);
            assert(bool(match.layout.count)==active);
            if (active) {
                assert(match.layout.PointerWord(0)==0 && match.layout.PointerWord(1)==3);
                assert(match.layout.PointerFits(4) && !match.layout.PointerFits(3));
                sharp.dwords[7]=ir.ReadConst(pointer,ir.IAdd(base_offset,ir.Imm32(7)));
                Optimization::SrtGvnTable mismatched;
                assert(!TableFixture::MatchSharpTable(sharp,mismatched).layout.count);
            }
            auto count=ir.GetUserData(ScalarReg::S7);
            auto control=ir.GetUserData(ScalarReg::S9);
            auto buffer=ir.CompositeConstruct(low,high2,count,control);
            for (u32 i=0;i<8;++i)
                sharp.dwords[i]=ir.ReadConstBuffer(buffer,ir.IAdd(base_offset,ir.Imm32(i)),{});
            Optimization::SrtGvnTable buffer_values;
            const auto vm=TableFixture::MatchSharpTable(sharp,buffer_values);
            assert(bool(vm.layout.count)==active);
            if (active) {
                assert(vm.layout.buffer && vm.layout.PointerWord(0)==0 &&
                    vm.layout.PointerWord(1)==3 && vm.layout.PointerWord(2)==7 &&
                    vm.layout.PointerWord(3)==9 && vm.layout.PointerFits(10) &&
                    !vm.layout.PointerFits(9));
                std::array<u32,16> snapshot{};
                snapshot[0]=0x12340000; snapshot[3]=0x01940012;
                snapshot[7]=32;
                const u64 raw=u64(snapshot[vm.layout.PointerWord(0)]) |
                    (u64(snapshot[vm.layout.PointerWord(1)])<<32);
                assert((raw&0xffffffffffull)==0x1212340000ull &&
                    ((raw>>48)&0x3fff)==404 &&
                    snapshot[vm.layout.PointerWord(2)]==32);
            }
        }
        auto cond=ir.IEqual(low,ir.Imm32(0));
        auto alternate=ir.GetUserData(ScalarReg::S0);
        auto& selected=*entry.PrependNewInst(entry.end(),Opcode::SelectU32,{cond,low,alternate});
        assert(Tlou2::StableScalarWord(Value{&selected},info)==0);
        auto& notstable=*entry.PrependNewInst(entry.end(),Opcode::SelectU32,{cond,low,high});
        assert(!Tlou2::StableScalarWord(Value{&notstable},info));
        auto index=ir.BitwiseAnd(ir.GetUserData(ScalarReg::S2),ir.Imm32(1023));
        {
            auto varying=ir.BitwiseAnd(ir.GetAttributeU32(Attribute::LocalInvocationIndex,0),ir.Imm32(3));
            auto sparse=ir.IAdd(ir.IMul(varying,ir.Imm32(4)),ir.Imm32(2));
            auto target=ir.ReadConst(pointer,sparse);
            ArmFixture::PassInfo pass;
            ArmFixture::SrtProgress progress;
            ArmFixture::SrtProgram words{Arm64Srt::SrtMagic};
            const bool resolved=ArmFixture::VisitComputedPointer(target.Inst(),pass,words,progress);
            assert(resolved==active);
            if (active) {
                assert(pass.scalar_tables.size()==1 && pass.dst_off_dw==20);
                const auto& table=pass.scalar_tables.front();
                assert(table.first==2 && table.stride==4 && table.count==4 && table.slot==16);
                assert(target.Inst()->Flags<u16>()==16 && progress.indexed==1);
                assert(std::ranges::count(words,u32(Arm64Srt::OpPushComputed))>=1);
                auto descriptor=ir.ReadConst(pointer,sparse);
                pass.non_scalar_reads.insert(descriptor.Inst());
                const auto previous=words;
                assert(!ArmFixture::VisitComputedPointer(descriptor.Inst(),pass,words,progress));
                assert(words==previous && pass.dst_off_dw==20);
            }
        }
        auto read=ir.ReadConst(pointer,index);
        auto desc=Tlou2::RawSrtDescriptor(*read.Inst(),info);
        assert(desc && desc->GetSharp(info).base_address==0x1212340000ull);
        assert(desc->GetSharp(info).GetSize()==4096);
        info.flattened_ud_buf[1]=0x112;
        assert(!desc->GetSharp(info).GetSize()); // never truncate a 48-bit address
        info.flattened_ud_buf[1]=0x12;
        info.flattened_ud_buf[0]=3;
        assert(!desc->GetSharp(info).GetSize()); // unaligned scalar pointer
        info.flattened_ud_buf.resize(1);
        assert(!desc->GetSharp(info).GetSize()); // incomplete draw snapshot
        auto unbounded=ir.ReadConst(pointer,low);
        assert(!Tlou2::RawSrtDescriptor(*unbounded.Inst(),info));
        auto computed=ir.ReadConst(ir.CompositeConstruct(ir.IAdd(low,index),high),index);
        assert(!Tlou2::RawSrtDescriptor(*computed.Inst(),info));
        info.flattened_ud_buf.assign(data.begin(), data.end());
        auto masked2=ir.BitwiseAnd(ir.GetUserData(ScalarReg::S2),ir.Imm32(2047));
        auto read2=ir.ReadConst(ir.CompositeConstruct(ir.ReadFirstLane(low), high),masked2);
        auto pending_use=ir.IAdd(unbounded,ir.Imm32(1));
        (void)pending_use;
        auto use1=ir.IAdd(read,ir.Imm32(1));
        auto use2=ir.IAdd(read2,ir.Imm32(2));
        IR::Program program{info};
        program.post_order_blocks.push_back(&entry);
        assert(Tlou2::CountLiveRawSrtReads(program)==3);
        assert(Tlou2::LowerRawSrtReads(program)==(active?2u:0u));
        assert(Tlou2::CountLiveRawSrtReads(program)==(active?1u:3u));
        if (active) {
            assert(info.buffers.size()==1);
            assert(info.buffers[0].GetSharp(info).GetSize()==8192);
            for(auto use:{use1,use2}) {
                auto* load=use.Inst()->Arg(0).Inst();
                assert(load->GetOpcode()==Opcode::ReadConstBuffer);
                assert(load->Arg(0).U32()==0);
            }
        }
    }
    // Actual IR constructor: the previous u32 argument discarded BufferInstInfo
    // PC and flatbuf offset, despite the stored flag field being 64 bits.
    {
        Common::ObjectPool<Inst> pool(16);
        Block entry(pool);
        IREmitter ir(entry);
        IR::BufferInstInfo metadata{};
        metadata.pc.Assign(0x4321);metadata.flatbuf_off_dw.Assign(0xabcd);
        metadata.sharp_source.Assign(1);
        auto read=ir.ReadConstBuffer(ir.Imm32(1),ir.Imm32(2),metadata);
        const auto restored=read.Inst()->Flags<IR::BufferInstInfo>();
        assert(restored.pc.Value()==0x4321 && restored.flatbuf_off_dw.Value()==0xabcd &&
               restored.sharp_source.Value());
        auto& copy=*entry.PrependNewInst(entry.end(),*read.Inst());
        assert(copy.Flags<IR::BufferInstInfo>().raw==restored.raw);
        // R56's constructor received only the low 32 bits.
        assert((u64(u32(metadata.raw))>>32)==0 && (restored.raw>>32)!=0);
    }
    // Linux mixed varying correction: constant W must not change smooth XY.
    for (auto kind:{Qualifier::Smooth,Qualifier::NoPerspective}) {
        for (auto aux:{Qualifier::None,Qualifier::Centroid,Qualifier::Sample}) {
            Info::Interpolation a{kind,aux};
            a.MarkFlatComponent(active);
            assert(a.primary==(active?kind:Qualifier::Flat));
            assert(a.auxiliary==aux);
            Info::Interpolation b{};
            b.MarkFlatComponent(active);
            assert(b.primary==Qualifier::Flat);
            b={kind,aux};
            assert(b.primary==kind && b.auxiliary==aux);
        }
    }
    // Per-attribute manual interpolation: R60 had only a whole-profile
    // switch and could set an overlapping input to contradictory qualifiers.
    for (u32 smooth=0;smooth<32;++smooth) for(u32 mov=0;mov<32;++mov) {
        using Gcn::Opcode;
        std::array<Gcn::GcnInst,2> insts{};
        insts[0].opcode=Opcode::V_INTERP_P2_F32;
        insts[0].control.vintrp.attr=smooth;
        insts[1].opcode=Opcode::V_INTERP_MOV_F32;
        insts[1].control.vintrp.attr=mov;
        const u32 expected=smooth==mov?1u<<smooth:0;
        assert(Tlou2::MixedInterpolationMask(insts,active,true)==(active?expected:0));
        assert(Tlou2::MixedInterpolationMask(insts,active,false)==0);
        std::swap(insts[0],insts[1]);
        assert(Tlou2::MixedInterpolationMask(insts,active,true)==(active?expected:0));
    }
    {
        struct MockCtx {
            u32 access_indices{},extracts{},loads{};
            u32 ConstU32(u32 v){return v;}
            u32 OpCompositeExtract(u32,u32 value,u32 comp){++extracts;return value+comp;}
            u32 OpAccessChain(u32,u32 id,u32 vertex){access_indices=1;return id+vertex;}
            u32 OpAccessChain(u32,u32 id,u32 vertex,u32 comp){access_indices=2;return id+vertex+comp;}
            u32 OpLoad(u32,u32 ptr){++loads;return ptr;}
        };
        struct Param {
            u32 id=100,pointer_type=1,component_type=2,num_components=1;
            std::array<u32,3> id_array{200,300,400};
            bool is_loaded=false;
        };
        // R60 asserted on scalar inputs (num_components > 1). The actual
        // producer helper now uses exactly one array index, not two.
        for(u32 comps=1;comps<=4;++comps) for(u32 v=0;v<3;++v)
            for(u32 c=0;c<comps;++c) for(bool loaded:{false,true}) {
                Param p{};p.num_components=comps;p.is_loaded=loaded;
                MockCtx ctx{};
                auto value=Backend::SPIRV::ReadPerVertexParam(ctx,p,c,v);
                assert(value==(loaded?p.id_array[v]+c:p.id+v+c));
                assert(ctx.access_indices==(loaded?0u:comps==1?1u:2u));
                assert(ctx.extracts==u32(loaded&&comps>1));
                assert(ctx.loads==u32(!loaded));
            }
    }
    if(active) std::puts("R61 mixed attribute selection: 2048 ordered pairs and scalar/vector per-vertex accesses OK");
    // Exact Linux ADDR64 IR shape: a 64-bit base, a 64-bit VGPR pair,
    // a scalar and immediate byte offset, then a dword read. R57 did not
    // lower these; neither unknown high words nor unsafe offsets are guessed.
    for (unsigned mode=0;mode<8;++mode) {
        Common::ObjectPool<Inst> pool(128);
        Info info{};Block block(pool);Program program(info);
        program.blocks={&block};program.post_order_blocks={&block};
        std::array<u32,16> ud{0x1000,0x12,0x01000000};
        info.user_data=ud;info.flattened_ud_buf.assign(ud.begin(),ud.end());
        IREmitter ir(block);
        auto lo=ir.GetUserData(ScalarReg::S0),hi=ir.GetUserData(ScalarReg::S1);
        auto lane=ir.GetUserData(ScalarReg::S2);
        auto disp=U32{ir.ShiftLeftLogical(ir.BitwiseAnd(lane,ir.Imm32(63)),ir.Imm32(2))};
        Value vlow=disp,vhigh=ir.Imm32(0u),blow=lo,bhigh=hi;
        if (mode==1) {vlow=lo;vhigh=hi;blow=disp;bhigh=ir.Imm32(0u);}
        if (mode==2) vhigh=lane;
        if (mode==3) vlow=ir.IAdd(disp,ir.Imm32(1));
        if (mode==4) vlow=ir.IAdd(lane,ir.Imm32(1));
        if (mode==5) vlow=ir.BitwiseAnd(lane,ir.Imm32(0x7fffffcu));
        if (mode==6) {blow=ir.Imm32(0u);bhigh=ir.Imm32(0u);}
        const auto base=Tlou2::Addr64Base(ir,U32{vlow},U32{vhigh},U32{blow},U32{bhigh},
                                        ir.Imm32(mode==7?2u:4u),4);
        const auto read=ir.ReadConst(base,ir.Imm32(3));
        const auto use=ir.IAdd(read,ir.Imm32(1));
#ifdef TLOU2_BASELINE_R57
        assert(!RawR57::PlanRawSrtRead(*read.Inst(),info));
#endif
        const auto n=Tlou2::LowerRawSrtReads(program);
        const bool valid=mode==0||mode==1;
        assert(n==(active&&valid?1u:0u));
        if (active&&valid) {
            assert(info.buffers.size()==1);
            const auto sharp=info.buffers[0].GetSharp(info);
            assert(sharp.base_address==0x1200001000ull);
            assert(sharp.GetSize()==276);
            info.flattened_ud_buf[1]=0x10012u;
            const auto checked=info.buffers[0].GetSharp(info);
            assert(checked.base_address==(mode==0?0x1200001000ull:1ull));
            const auto* load=use.Inst()->Arg(0).Inst();
            assert(load->GetOpcode()==Opcode::ReadConstBuffer);
            const auto eval=[&](auto&& self,Value word,u32 lane)->u32 {
                if (word.IsImmediate()) return word.U32();
                const auto* op=word.Inst();
                const auto arg=[&](unsigned i){return self(self,op->Arg(i),lane);};
                switch(op->GetOpcode()) {
                case Opcode::GetUserData:return lane;
                case Opcode::IAdd32:return arg(0)+arg(1);
                case Opcode::BitwiseAnd32:return arg(0)&arg(1);
                case Opcode::ShiftLeftLogical32:return arg(0)<<arg(1);
                case Opcode::ShiftRightLogical32:return arg(0)>>arg(1);
                default:std::abort();
                }
            };
            for (u32 lane=0;lane<1024;++lane) {
                const u64 guest=sharp.base_address+4ull*(lane&63)+8+12;
                assert(sharp.base_address+4ull*eval(eval,load->Arg(1),lane)==guest);
                assert(guest+4<=sharp.base_address+sharp.GetSize());
            }
            assert(Tlou2::CountLiveRawSrtReads(program)==0);
        } else assert(info.buffers.empty());
    }
#ifdef TLOU2_BASELINE_R57
    if(active) std::puts("R57 vs R58: 2 bounded ADDR64 address forms lower, 6 unsafe forms rejected");
#endif
    // Reconstructing a pointer made by V_ADD_I32/V_ADDC_U32 must keep the
    // carry across the 4-GiB boundary, not treat the low word as an offset.
    for (unsigned mode=0;mode<7;++mode) {
        Common::ObjectPool<Inst> pool(128);
        Info info{};Block block(pool);Program program(info);
        program.blocks={&block};program.post_order_blocks={&block};
        std::array<u32,16> ud{0xfffffff0u,0x12u,0};
        info.user_data=ud;info.flattened_ud_buf.assign(ud.begin(),ud.end());
        IREmitter ir(block);
        auto lo=ir.GetUserData(ScalarReg::S0),hi=ir.GetUserData(ScalarReg::S1);
        auto lane=ir.GetUserData(ScalarReg::S2);
        U32 disp{ir.ShiftLeftLogical(ir.BitwiseAnd(lane,ir.Imm32(63)),ir.Imm32(2))};
        if(mode==4) disp=lane;
        if(mode==5) disp=ir.IAdd(disp,ir.Imm32(1));
        const auto low=ir.IAdd(lo,disp);
        const auto carry=ir.ILessThan(U32{low},mode==2?hi:mode==1?disp:lo,false);
        const auto carry_word=ir.Select(carry,ir.Imm32(1),ir.Imm32(0));
        const auto high=mode==3?hi:U32{ir.IAdd(U32{ir.IAdd(hi,ir.Imm32(0))},U32{carry_word})};
        const auto base=Tlou2::Addr64Base(ir,U32{low},high,
            mode==6?U32{ir.BitwiseAnd(lane,ir.Imm32(63))}:ir.Imm32(0u),
            ir.Imm32(0),ir.Imm32(4),4);
        const auto read=ir.ReadConst(base,ir.Imm32(3));
        const auto use=ir.IAdd(read,ir.Imm32(1));
#ifdef TLOU2_BASELINE_R58
        assert(!RawR58::PlanAddr64Read(*read.Inst(),info));
#endif
        const bool valid=mode<2;
        assert(Tlou2::LowerRawSrtReads(program)==(active&&valid?1u:0u));
        if(active&&valid) {
            assert(info.buffers.size()==1);
            const auto sharp=info.buffers[0].GetSharp(info);
            assert(sharp.base_address==0x12fffffff0ull && sharp.GetSize()==276);
            const auto* load=use.Inst()->Arg(0).Inst();
            assert(load->GetOpcode()==Opcode::ReadConstBuffer);
            const auto eval=[&](auto&& self,Value word,u32 lane)->u32 {
                if (word.IsImmediate()) return word.U32();
                const auto* op=word.Inst();
                const auto arg=[&](unsigned i){return self(self,op->Arg(i),lane);};
                switch(op->GetOpcode()) {
                case Opcode::GetUserData:return lane;
                case Opcode::IAdd32:return arg(0)+arg(1);
                case Opcode::BitwiseAnd32:return arg(0)&arg(1);
                case Opcode::ShiftLeftLogical32:return arg(0)<<arg(1);
                case Opcode::ShiftRightLogical32:return arg(0)>>arg(1);
                default:std::abort();
                }
            };
            for (u32 lane=0;lane<1024;++lane) {
                const u32 d=(lane&63)*4, lower=ud[0]+d;
                const u32 high=ud[1]+u32(lower<ud[0]);
                const u64 expected=((u64(high)<<32)|lower)+20;
                assert(sharp.base_address+4ull*eval(eval,load->Arg(1),lane)==expected);
            }
            assert(Tlou2::CountLiveRawSrtReads(program)==0);
        } else assert(info.buffers.empty());
    }
#ifdef TLOU2_BASELINE_R58
    if(active) std::puts("R58 vs R59: carry-correlated address resolves both equivalent compare forms; 5 unsafe forms rejected");
#endif
    // A V# base built from user data need not be a literal zero; preserve
    // both bases and validate their sum on each actual draw snapshot.
    for(unsigned mode=0;mode<4;++mode) {
        Common::ObjectPool<Inst> pool(128);Info info{};Block block(pool);Program program(info);
        program.blocks={&block};program.post_order_blocks={&block};
        std::array<u32,16> ud{0xfffffff0u,0x12u,0x1000u,0x20000001u,7};
        info.user_data=ud;info.flattened_ud_buf.assign(ud.begin(),ud.end());
        IREmitter ir(block);
        auto lo=ir.GetUserData(ScalarReg::S0),hi=ir.GetUserData(ScalarReg::S1);
        auto blo=ir.GetUserData(ScalarReg::S2),bhi=ir.GetUserData(ScalarReg::S3);
        auto lane=ir.GetUserData(ScalarReg::S4);
        U32 disp{ir.ShiftLeftLogical(ir.BitwiseAnd(lane,ir.Imm32(63)),ir.Imm32(2))};
        const auto sum=ir.IAdd(lo,disp);
        const auto carry=ir.Select(ir.ILessThan(U32{sum},lo,false),ir.Imm32(1),ir.Imm32(0));
        const auto high=ir.IAdd(hi,U32{carry});
        const auto base=Tlou2::Addr64Base(ir,mode==3?ir.Imm32(0x4000000u):mode?U32{sum}:lo,
            mode==3?ir.Imm32(0u):mode?U32{high}:hi,
            mode==2?U32{ir.BitwiseAnd(blo,ir.Imm32(63))}:blo,bhi,ir.Imm32(4),4);
        auto read=ir.ReadConst(base,ir.Imm32(1));
        (void)ir.IAdd(read,ir.Imm32(1));
        auto read2=ir.ReadConst(base,ir.Imm32(3));
        (void)ir.IAdd(read2,ir.Imm32(1));
#ifdef TLOU2_BASELINE_R59
        assert(!RawR59::PlanAddr64Read(*read.Inst(),info));
#endif
        assert(Tlou2::LowerRawSrtReads(program)==(active&&mode!=2?2u:0u));
        if(active&&mode!=2) {
            assert(info.buffers.size()==1);
            const auto& desc=info.buffers[0];
            assert(desc.post_op==SharpFetchPostOp::RawSrtSumPointer);
            auto sharp=desc.GetSharp(info);
            assert(sharp.base_address==(mode==3?0x104001000ull:0x1400000ff0ull));
            assert(sharp.GetSize()==(mode==1?276u:24u));
            auto& flat=info.flattened_ud_buf;
            flat[2]=0;flat[3]=0; // zero V# on the next draw
            assert(desc.GetSharp(info).base_address==(mode==3?0x4000000ull:0x12fffffff0ull));
            if(mode!=3) {
                flat[1]=0x10012; // full VGPR high is not a flag word
                assert(desc.GetSharp(info).base_address==1);
                flat[1]=0xff;flat[0]=0xfffffff0;flat[2]=0x1000;
                assert(desc.GetSharp(info).base_address==1); // sum escapes aperture
                flat[1]=0x12;flat[0]=0xfffffff1;flat[2]=0;
                assert(desc.GetSharp(info).base_address==1); // misalignment
            }
            assert(Tlou2::CountLiveRawSrtReads(program)==0);
        } else assert(info.buffers.empty());
    }
#ifdef TLOU2_BASELINE_R59
    if(active) std::puts("R59 vs R60: three snapshot base forms resolve six reads; dynamic V# rejected");
#endif
    // GPU-side raw SRT choices: literal/hybrid addresses, correlated
    // select/PHI, reversed predecessor order, transactional budget, and
    // flattened ReadConstBuffer words. No global DMA is needed.
    for (unsigned mode=0;mode<10;++mode) {
        Common::ObjectPool<Inst> pool(256);
        Info info{};
        Block entry(pool),left(pool),right(pool),join(pool);
        Program program(info);
        program.blocks={&entry,&left,&right,&join};
        program.post_order_blocks={&join,&left,&right,&entry};
        std::array<u32,16> ud{0x1000,0x12,0x2000,0x34};
        info.user_data=ud;
        info.flattened_ud_buf.assign(ud.begin(),ud.end());
        info.flattened_ud_buf.resize(32);
        info.flattened_ud_buf[20]=0x4000;
        info.flattened_ud_buf[21]=0x56;
        IREmitter ei(entry),ir(join);
        auto lo=ei.GetUserData(ScalarReg::S0),hi=ei.GetUserData(ScalarReg::S1);
        auto lo2=ei.GetUserData(ScalarReg::S2),hi2=ei.GetUserData(ScalarReg::S3);
        const auto cond=ei.IEqual(lo,ei.Imm32(0));
        const auto other=ei.IEqual(lo2,ei.Imm32(0));
        Value a=lo,b=hi;
        if (mode==0 || mode==6 || mode==7) {
            a=ir.Imm32(mode==7?0x1001u:0x1000u); b=ir.Imm32(0x12u);
        } else if (mode==1) b=ir.Imm32(0x12u);
        else if (mode==2 || mode==4 || mode==5) {
            a=ir.Select(cond,lo,lo2);b=ir.Select(mode==4?other:cond,hi,hi2);
        } else if (mode==3) {
            auto& x=*join.PrependNewInst(join.begin(),Opcode::Phi);
            x.SetFlags(Type::U32);x.AddPhiOperand(&left,lo);x.AddPhiOperand(&right,lo2);
            auto& y=*join.PrependNewInst(join.begin(),Opcode::Phi);
            y.SetFlags(Type::U32);y.AddPhiOperand(&right,hi2);y.AddPhiOperand(&left,hi);
            a=Value{&x};b=Value{&y};
        } else if (mode==8 || mode==9) {
            IR::BufferInstInfo fa{},fb{};
            fa.flatbuf_off_dw.Assign(20);fb.flatbuf_off_dw.Assign(21);
            a=ir.ReadConstBuffer(ir.Imm32(0),ir.Imm32(0),fa);
            b=ir.ReadConstBuffer(ir.Imm32(0),ir.Imm32(1),fb);
            if (mode==9) info.scalar_tables.push_back({19,0,3,1});
        }
        if(mode==5) info.buffers.resize(NUM_BUFFERS-5);
        const auto initial=info.buffers.size();
        auto idx=ir.BitwiseAnd(lo,ir.Imm32(7));
        auto ptr=ir.CompositeConstruct(U32{a},U32{b});
        auto read=ir.ReadConst(ptr,idx);
        auto use=ir.IAdd(read,ir.Imm32(1));
#ifdef TLOU2_BASELINE_R56
        assert(!RawR56::RawSrtDescriptor(*read.Inst(),info));
#endif
        if (mode==6) {
            auto second=ir.ReadConst(ir.CompositeConstruct(ir.Imm32(0x2000u),ir.Imm32(0x12u)),idx);
            (void)ir.IAdd(second,ir.Imm32(1));
        }
        const bool valid=mode==0 || mode==1 || mode==2 || mode==3 || mode==6 || mode==8;
        const auto n=Tlou2::LowerRawSrtReads(program);
        if (n!=(active && valid?(mode==6?2u:1u):0u))
            std::fprintf(stderr,"raw SRT mode=%u active=%d lowered=%u expected=%u\n",mode,active,n,active&&valid?(mode==6?2u:1u):0u);
        assert(n==(active && valid?(mode==6?2u:1u):0u));
        if (active && valid) {
            const unsigned expected=(mode==2||mode==3||mode==6)?2:1;
            assert(info.buffers.size()==initial+expected);
            assert(info.buffers[0].GetSharp(info).base_address==
                (mode==8?0x5600004000ull:0x1200001000ull));
            assert(info.buffers[0].GetSharp(info).GetSize()==32);
            if (expected==2) assert(info.buffers[1].GetSharp(info).base_address==
                (mode==6?0x1200002000ull:0x3400002000ull));
            assert(Tlou2::CountLiveRawSrtReads(program)==0);
            if (mode==2 || mode==3) {
                const auto* sel=use.Inst()->Arg(0).Inst();
                assert(sel->GetOpcode()==Opcode::SelectU32);
                for (unsigned side=0;side<2;++side) {
                    const auto* load=sel->Arg(side+1).Inst();
                    assert(load->GetOpcode()==Opcode::ReadConstBuffer);
                    assert(load->Arg(0).U32()==side && load->Arg(1)==idx);
                }
                if (mode==2) assert(sel->Arg(0)==cond);
                else {
                    const auto* selector=sel->Arg(0).Inst()->Arg(0).Inst();
                    assert(selector->GetOpcode()==Opcode::Phi);
                    assert(selector->PhiBlock(0)==&left && selector->PhiBlock(1)==&right);
                }
            }
        } else assert(info.buffers.size()==initial);
    }
#ifdef TLOU2_BASELINE_R56
    if (active) std::puts("R56 vs R57: 7 bounded raw SRT reads formerly unlowerable now resolve; 4 invalid plans rejected");
#endif
    assert(Tlou2::Enabled() == active);
    if (active) {TestArmOffsets();TestVertex();}
    std::array<uint32_t,17> words{};
    constexpr uint64_t list = 0x123456784418b57bULL;
    for (unsigned n : {0u,127u,128u,129u,0xffffffffu}) {
        words[16]=n;
        assert(Tlou2::InvalidList(list,2,words)==(n>128));
        assert(!Tlou2::InvalidList(list,1,words));
        assert(!Tlou2::InvalidList(list,2,std::span(words).first(16)));
        assert(!Tlou2::InvalidList(list+1,2,words));
    }
    {
        for(auto hash : {0x4d5a62ba27f4b244ULL,0x7e4c27a027f4b244ULL}) {
        Info tile{};
        Common::ObjectPool<Inst> storage(32);
        Block b(storage);
        Program program(tile);
        program.blocks.push_back(&b);
        IREmitter emitter(b);
        auto& shift=*b.PrependNewInst(b.end(), Opcode::ShiftRightLogical32,
            {emitter.Imm32(Tlou2::FullDepth),emitter.Imm32(6u)});
        auto& use=*b.PrependNewInst(b.end(), Opcode::IAdd32,{Value(&shift),emitter.Imm32(1u)});
        tile.pgm_hash=0x4d5a62ba27f4b245ULL;
        Tlou2::GuardTileLists(program);
        assert(use.Arg(0).Inst()==&shift);
        tile.pgm_hash=hash;
        Tlou2::GuardTileLists(program);
        if(active) {
            auto* select=use.Arg(0).Inst();
            assert(select->GetOpcode()==Opcode::SelectU32);
            assert(select->Arg(1).U32()==0 && select->Arg(2).Inst()==&shift);
            assert(select->Arg(0).Inst()->Arg(1).U32()==12288);
        } else assert(use.Arg(0).Inst()==&shift);
        }
    }
    Info info{};
    Common::ObjectPool<Inst> pool(32);
    Block block(pool);
    Program p(info);
    p.blocks.push_back(&block);
    IREmitter ir(block);
    auto load=[&](Opcode op) {
        return &*block.PrependNewInst(block.end(),op,{ir.Imm32(1u),ir.Imm32(0u)});
    };
    auto* u=load(Opcode::LoadBufferU32);
    auto* f=load(Opcode::LoadBufferF32);
    auto* v=load(Opcode::LoadBufferFormatF32);
    auto* other=load(Opcode::LoadBufferU32x2);
    auto use=[&](Inst* inst,Opcode op) {
        return &*block.PrependNewInst(block.end(),op,{Value(inst),ir.Imm32(0u)});
    };
    auto* x=use(u,Opcode::IAdd32);
    auto* y=&*block.PrependNewInst(block.end(),Opcode::FPAdd32,{Value(f),ir.Imm32(0.f)});
    auto* z=use(v,Opcode::CompositeExtractF32x4);
    info.pgm_hash=0x1234567868c5b04eULL;
    assert(Tlou2::FoldFogReads(p)==0);
    info.pgm_hash=0x68c5b04e01234567ULL;
    assert(Tlou2::FoldFogReads(p)==(active?3u:0u));
    assert(Tlou2::FoldFogReads(p)==0);
    assert(other->GetOpcode()==Opcode::LoadBufferU32x2);
    if (active) {
        assert(x->Arg(0).U32()==0xfffc000fu);
        auto* vec=z->Arg(0).Inst();
        assert(vec->GetOpcode()==Opcode::CompositeConstructF32x4);
        for(auto* bitcast : {y->Arg(0).Inst(),vec->Arg(0).Inst()}) {
            assert(bitcast->GetOpcode()==Opcode::BitCastF32U32);
            assert(bitcast->Arg(0).U32()==0xfffc000fu);
        }
        for(unsigned i=1;i<4;i++) assert(vec->Arg(i).F32()==0.f);
    } else {
        assert(x->Arg(0).Inst()==u && y->Arg(0).Inst()==f && z->Arg(0).Inst()==v);
    }
    unsigned seen=0;
    assert(Shader::Tlou2::OrderedFences()==active);
    {
        Shader::Tlou2::SrtScope scope(&seen,[](void *ptr,uint64_t addr,uint64_t size) {
            assert(addr==0xfffffff0 && size==8);
            ++*static_cast<unsigned*>(ptr);
            return false;
        });
        assert(Shader::Tlou2::SrtScope::Before(0xfffffff0,8)==!active);
        Shader::Tlou2::SrtScope::Before((1ull<<40)-2,8);
        Shader::Tlou2::SrtScope::Before(0,100);
    }
    Shader::Tlou2::SrtScope::Before(0xfffffff0,8);
    assert(seen==unsigned(active));
    unsigned snapshots=0;
    u32 data=0;
    {
        Shader::Tlou2::SrtScope scope(&snapshots,[](void*,uint64_t,uint64_t){return false;},
            [](void* context,uint64_t addr,void* dst,uint64_t size){
                assert(addr==0x1000 && size==sizeof(u32));
                ++*static_cast<unsigned*>(context);
                *static_cast<u32*>(dst)=0x12345678;
                return true;
            });
        assert(Shader::Tlou2::SrtScope::TrySnapshot(0x1000,&data,sizeof data)==active);
        assert(!Shader::Tlou2::SrtScope::TrySnapshot((1ull<<40)-1,&data,sizeof data));
        assert(!Shader::Tlou2::SrtScope::TrySnapshot(0x1000,nullptr,sizeof data));
        { Shader::Tlou2::SrtScope inner(&snapshots,[](void*,uint64_t,uint64_t){return false;});
          assert(!Shader::Tlou2::SrtScope::TrySnapshot(0x1000,&data,sizeof data)); }
        assert(Shader::Tlou2::SrtScope::TrySnapshot(0x1000,&data,sizeof data)==active);
    }
    assert(snapshots==2*unsigned(active));
    assert(data==(active?0x12345678u:0u));
    std::puts(active ? "TLOU2 GPU IR OK" : "Original GPU IR OK");
}
