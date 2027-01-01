// SPDX-License-Identifier: GPL-2.0-or-later
#include "shader_recompiler/ir/passes/tlou2_fog.h"
#include <cassert>
#include "shader_recompiler/ir/passes/tlou2_sample_index.h"
#include "shader_recompiler/ir/passes/tlou2_cube.h"
#include "shader_recompiler/tlou2_table_limits.h"
#include "shader_recompiler/ir/passes/tlou2_phi.h"
#include "shader_recompiler/ir/passes/tlou2_split.h"
#include "shader_recompiler/ir/passes/tlou2_hdr.h"
#include <array>
#include <cstdio>
#include "srt_fixture.inc"

#include "shader_recompiler/frontend/tlou2_vertex.h"
#include <csignal>
#include <sys/mman.h>
#include <unistd.h>

__thread sigjmp_buf* runtime_fault_recover = nullptr;
static void Recover(int sig) {
    if (runtime_fault_recover) siglongjmp(*runtime_fault_recover,1);
    _exit(128+sig);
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
        });
        Shader::Tlou2::SrtScope::Before(0xfffffff0,8);
        Shader::Tlou2::SrtScope::Before((1ull<<40)-2,8);
        Shader::Tlou2::SrtScope::Before(0,100);
    }
    Shader::Tlou2::SrtScope::Before(0xfffffff0,8);
    assert(seen==unsigned(active));
    std::puts(active ? "TLOU2 GPU IR OK" : "Original GPU IR OK");
}
