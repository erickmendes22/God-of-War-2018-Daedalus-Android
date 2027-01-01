"""Exercise production swizzle lowering with a scalar IR and production blend mapping."""
from pathlib import Path
from tempfile import TemporaryDirectory
import subprocess

root = Path(__file__).resolve().parents[2] / "gpu/shadps4"
ds = (root/"shader_recompiler/frontend/translate/data_share.cpp").read_text()
regs = (root/"video_core/amdgpu/regs_color.h").read_text()
cache = (root/"video_core/renderer_vulkan/vk_pipeline_cache.cpp").read_text()
quad = ds[ds.index("            std::array<u32, 4> readers"):]
quad = quad[:quad.index("            SetDst")]
blend = cache[cache.index("static AmdGpu::BlendControl BlendOf"):cache.index("static u32 MapOutputs")]
program = r'''
#include <array>
#include <cassert>
using u32=unsigned;
namespace Shader::Tlou2 { bool enabled=true; bool Enabled(){return enabled;} }
namespace AmdGpu {
''' + regs[regs.index("struct BlendControl {"):regs.index("struct ColorControl {")] + r'''
u32 NumComponents(u32 fmt){return fmt;}
struct ColorBuffer {
    u32 count=1, target=3;
    u32 GetDataFmt() const {return count;}
    ColorBuffer Swizzle() const{return *this;}
    u32 Map(int) const{return target;}
};
}
''' + blend + r'''
namespace IR {
struct U32 {
    u32 value=~0u;
    bool IsEmpty()const{return value==~0u;}
};
}
struct Builder {
    u32 lane;
    u32 Imm32(u32 v){return v;}
    u32 LaneId(){return lane;}
    IR::U32 BitwiseAnd(u32 a,u32 b){return {a&b};}
    IR::U32 QuadBroadcast(u32,u32 src){return {(lane&~3u)+src};}
    IR::U32 BitFieldExtract(u32 x,IR::U32 y,u32 width){return {(x>>y.value)&((1u<<width)-1)};}
    bool INotEqual(IR::U32 x,u32 y){return x.value!=y;}
    IR::U32 Select(bool b,IR::U32 x,IR::U32 y){return b?x:y;}
};
int main(){
    for(u32 offset0=0;offset0<256;++offset0)for(u32 l=0;l<64;++l){
        Builder ir{l};u32 src=0;
''' + quad + r'''
        assert(result.value==(l&~3u)+((offset0>>(2*(l%4)))&3));
    }
    using B=AmdGpu::BlendControl;
    using F=B::BlendFactor;
    B b{};b.enable=b.separate_alpha_blend=1;
    b.alpha_src_factor=F::SrcColor;b.alpha_dst_factor=F::OneMinusDstAlpha;
    b.alpha_func=B::BlendFunc::Max;
    const auto a=BlendOf({},b);
    assert(a.color_src_factor==F::SrcAlpha && a.color_dst_factor==F::OneMinusDstColor);
    assert(a.color_func==B::BlendFunc::Max);
    assert(BlendOf({4,3},b)==b && BlendOf({1,0},b)==b);
    b.separate_alpha_blend=0;b.color_src_factor=F::ConstantColor;
    assert(BlendOf({},b).color_src_factor==F::ConstantAlpha);
    Shader::Tlou2::enabled=false;assert(BlendOf({},b)==b);
}
'''
with TemporaryDirectory() as d:
    subprocess.run(["c++","-std=c++20","-x","c++","-","-o",d+"/quad"],input=program,text=True,check=True)
    subprocess.run([d+"/quad"],check=True)
print("256 selectors x 64 lanes and alpha-only targets OK")

# Evaluate the actual offset generation with a scalar SPIR-V builder.
spv = (root/"shader_recompiler/backend/spirv/spirv_emit_context.cpp").read_text()
fn = spv[spv.index("void EmitContext::DefineBufferProperties()"):]
fn = fn[:fn.index("\n}")+2].replace("EmitContext::","")
program = r'''
#include <cassert>
#include <array>
using Id=unsigned;
using u32=unsigned;
namespace Shader::Tlou2 { bool enabled=true; bool Enabled(){return enabled;} }
namespace IR { enum class Type:u32{U8=1,U16=2,U32=4,U64=8};
u32 operator|(Type a, Type b){return u32(a)|u32(b);}
u32 operator&(u32 a, Type b){return a&u32(b);} }
namespace PushData { constexpr u32 BufOffsetIndex=8;
constexpr u32 OffsetCapacity(bool packed){return packed?64:40;}
constexpr u32 OffsetBits(bool packed){return packed?4:8;} }
namespace spv::StorageClass {constexpr Id PushConstant=0;}
namespace fmt {int format(const char*,unsigned){return 0;}}
enum class BufferType{Guest,Other};
enum class PointerSize{B8,B16,B32,B64};
struct Buffer {
    u32 binding;BufferType buffer_type;
    u32 offsets[4]{999,999,999,999};
    u32& Offset(PointerSize n){return offsets[u32(n)];}
};
std::array<Buffer,1> buffers;
struct {struct {u32 used_types;} buffers[1];} info;
struct {bool needs_buffer_offsets,packed_buffer_offsets;} profile;
Id U32[2],push_data_block,words[12];
bool True(u32 x){return x!=0;}
Id ConstU32(u32 x){return x;}
Id TypePointer(Id,Id){return 0;}
Id OpAccessChain(Id,Id,Id h,Id c){assert(h>=8 && h<=10 && c<(h==10?2:4));return (h-8)*4+c;}
Id OpLoad(Id,Id i){return words[i];}
Id OpBitFieldUExtract(Id,Id v,Id offset,Id n){return (v>>offset)&((1u<<n)-1);}
Id OpShiftRightLogical(Id,Id v,Id n){return v>>n;}
void Name(Id,int){}
''' + fn + r'''
int main(){
    for(bool packed:{false,true})
    for(u32 b=0;b<(packed?64:40);b++)for(u32 off=0;off<(packed?16:256);off++){
        profile.packed_buffer_offsets=packed;
        u32 bit=b*(packed?4:8);
        words[bit/32]=off<<(bit%32);
        auto& buf=buffers[0];
        info.buffers[0].used_types=15;
        for(bool full:{false,true}){
            buf=Buffer{b,BufferType::Guest};
            profile.needs_buffer_offsets=full;
            DefineBufferProperties();
            assert(buf.offsets[0]==off && buf.offsets[1]==off/2);
            assert(buf.offsets[2]==(full?off/4:999));
            assert(buf.offsets[3]==(full?off/8:999));
        }
        profile.needs_buffer_offsets=false;
        buf=Buffer{b,BufferType::Other};
        DefineBufferProperties();assert(buf.offsets[0]==999);
        buf=Buffer{b,BufferType::Guest};
        Shader::Tlou2::enabled=false;
        DefineBufferProperties();assert(buf.offsets[0]==999);
        Shader::Tlou2::enabled=true;
        info.buffers[0].used_types=4;
        DefineBufferProperties();assert(buf.offsets[0]==999);
    }
}
'''
with TemporaryDirectory() as d:
    subprocess.run(["c++","-std=c++20","-x","c++","-","-o",d+"/offset"],input=program,text=True,check=True)
    subprocess.run([d+"/offset"],check=True)
print("40 x 256 and 64 x 16 buffer offsets and profile guards OK")
