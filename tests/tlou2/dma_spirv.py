#!/usr/bin/env python3
# Generate SPIR-V using the production helper bodies and Sirit, then validate.
import pathlib, subprocess, tempfile, sys
root=pathlib.Path(__file__).resolve().parents[2]
sirit=pathlib.Path(sys.argv[1]).resolve()
validator=sys.argv[2]
p=root/'gpu/shadps4/shader_recompiler/backend/spirv'
c=(p/'spirv_emit_context.cpp').read_text()
h=(p/'spirv_emit_context.h').read_text()
functions=c[c.index('Id EmitContext::DefineGetBdaPointer()'):c.index('void EmitContext::DefineFunctions()')]
read=h[h.index('    Id EmitDwordMemoryRead('):h.index('    Id EmitSharedMemoryAccess(')]
code=r'''
#include <sirit/sirit.h>
#include <array>
#include <fstream>
#include <cstdint>
using Sirit::Id;
using u64=uint64_t; using u32=uint32_t;
struct EmitContext : Sirit::Module {
    std::array<Id,3> U1{},U32{}; Id U64{}, u32_zero_value{},u32_one_value{},u64_zero_value{},false_value{},true_value{},physical_pointer_type_u32{},get_bda_pointer{};
    struct {unsigned sparse_page_shift;} profile{14};
    enum class PointerType{U64,U32};
    struct Buf {Id id,ptr; auto Alias(PointerType) const {return std::pair{id,ptr};}};
    std::array<Buf,2> buffers;
    unsigned bda_pagetable_index=0,fault_buffer_index=1;
    EmitContext() : Module(0x00010500) {}
    Id ConstU32(u32 v){return Constant(U32[1],v);}
    Id EmitFlatbufferLoad(Id){return u32_zero_value;}
    Id DefineGetBdaPointer();
    Id DefineReadConst(bool);
'''
end=r'''
    Buf MakeBuffer(Id elem,u32 binding,u32 stride) {
        Id ary=TypeRuntimeArray(elem);
        Decorate(ary,spv::Decoration::ArrayStride,stride);
        Id st=TypeStruct(ary);
        Decorate(st,spv::Decoration::Block);
        MemberDecorate(st,0,spv::Decoration::Offset,0U);
        Id var=AddGlobalVariable(TypePointer(spv::StorageClass::StorageBuffer,st),spv::StorageClass::StorageBuffer);
        Decorate(var,spv::Decoration::Binding,binding);
        Decorate(var,spv::Decoration::DescriptorSet,0U);
        return {var,TypePointer(spv::StorageClass::StorageBuffer,elem)};
    }
    void Generate(unsigned shift,const char* name){
        profile.sparse_page_shift=shift;
        AddCapability(spv::Capability::Shader);
        AddCapability(spv::Capability::Int64);
        AddCapability(spv::Capability::PhysicalStorageBufferAddresses);
        AddExtension("SPV_KHR_physical_storage_buffer");
        SetMemoryModel(spv::AddressingModel::PhysicalStorageBuffer64,spv::MemoryModel::GLSL450);
        U1[1]=TypeBool(); U32[1]=TypeInt(32,false); U32[2]=TypeVector(U32[1],2); U64=TypeInt(64,false);
        u32_zero_value=ConstU32(0);u32_one_value=ConstU32(1);u64_zero_value=Constant(U64,u64(0));
        false_value=ConstantFalse(U1[1]);true_value=ConstantTrue(U1[1]);
        physical_pointer_type_u32=TypePointer(spv::StorageClass::PhysicalStorageBuffer,U32[1]);
        buffers[0]=MakeBuffer(U64,0,8);buffers[1]=MakeBuffer(U32[1],1,4);
        get_bda_pointer=DefineGetBdaPointer(); auto dyn=DefineReadConst(true);auto imm=DefineReadConst(false);
        auto t=TypeVoid();auto main=OpFunction(t,spv::FunctionControlMask::MaskNone,TypeFunction(t));AddLabel();
        auto base=OpCompositeConstruct(U32[2],ConstU32(0x1000),u32_zero_value);
        auto x=OpFunctionCall(U32[1],dyn,base,ConstU32(0x40000000),true_value);
        auto y=OpFunctionCall(U32[1],imm,base,u32_one_value,u32_zero_value);
        OpStore(OpAccessChain(buffers[1].ptr,buffers[1].id,u32_zero_value,u32_zero_value),OpIAdd(U32[1],x,y));OpReturn();OpFunctionEnd();
        AddEntryPoint(spv::ExecutionModel::GLCompute,main,"main",buffers[0].id,buffers[1].id);
        AddExecutionMode(main,spv::ExecutionMode::LocalSize,1U,1U,1U);
        auto binary=Assemble();std::ofstream out(name,std::ios::binary);out.write(reinterpret_cast<const char*>(binary.data()),binary.size()*4);
    }
};
'''
with tempfile.TemporaryDirectory() as tmp:
    t=pathlib.Path(tmp)
    file=t/'test.cpp';file.write_text(code+read+end+functions+'\nint main(int argc,char**argv){EmitContext a,b;a.Generate(14,argv[1]);b.Generate(16,argv[2]);}\n')
    sources=[str(sirit/'src/sirit.cpp'),str(sirit/'src/stream.cpp')]+[str(x) for x in (sirit/'src/instructions').glob('*.cpp')]
    subprocess.run(['g++','-std=c++20','-O0','-I'+str(sirit/'include'),'-I'+str(sirit/'src'),'-I'+str(sirit/'externals/SPIRV-Headers/include'),str(file),*sources,'-o',str(t/'test')],check=True)
    outputs=[str(t/'page16.spv'),str(t/'page64.spv')]
    subprocess.run([str(t/'test'),*outputs],check=True)
    for out in outputs:subprocess.run([validator,'--target-env','vulkan1.2',out],check=True)
    print('Production dynamic SRT SPIR-V: Vulkan 1.2 validation passed at 16 and 64 KiB pages')
