"""Compile the production FMASK replacement switch with a scalar IR model."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
source = (root / "gpu/shadps4/shader_recompiler/ir/passes/resource_patching_pass.cpp").read_text()
start = source.index("switch (inst.GetOpcode())", source.index("// Patch image instruction if image is FMask."))
end = source.index("// Track FMask resource", start)
switch = source[start:end] + """
        return;
    }
    default: std::abort();
    }
"""
program = r'''
#include <array>
#include <bit>
#include <cassert>
#include <cstdint>
#include <cstdlib>
#include <type_traits>
using u32=uint32_t;
namespace IR {
enum class Opcode { ImageRead, ImageSampleRaw, ImageQueryLod, ImageQueryDimensions };
using F32=float;
struct Value {
    std::array<u32,4> words{};
    bool fp=false;
    bool U1() const {return words[0]!=0;}
};
struct Inst {
    Opcode opcode;
    bool mip;
    Value replacement;
    Opcode GetOpcode() const {return opcode;}
    Value Arg(unsigned i) const {assert(i==2);return {{u32(mip)}};}
    void ReplaceUsesWith(Value v) {replacement=v;}
};
}
struct Builder {
    template<class T> T Imm32(T x) {return x;}
    template<class T,class U> T BitCast(U u){return std::bit_cast<T>(u);}
    template<class T> u32 word(T x) {return std::bit_cast<u32>(x);}
    template<class T> IR::Value CompositeConstruct(T a,T b,T c,T d) {
        return {{word(a),word(b),word(c),word(d)},std::is_same_v<T,float>};
    }
} ir;
struct Image {u32 width,height,layers; u32 NumLayers()const{return layers;}};
struct ImageResource {bool is_array;};
void patch(IR::Inst& inst, Image image, ImageResource image_res) {
''' + switch + r'''
}
int main(){
    using IR::Opcode;
    for(auto code:{Opcode::ImageRead,Opcode::ImageSampleRaw,Opcode::ImageQueryLod}){
        IR::Inst x{code,false,{}};
        patch(x,{95,53,1},{false});
        assert(x.replacement.fp);
        const auto expected=code==Opcode::ImageQueryLod ?
            std::array<u32,4>{0,0,0,0}:std::array<u32,4>{0x76543210,0xfedcba98,0,0};
        assert(x.replacement.words==expected);
    }
    for(u32 w:{1u,96u,720u,1920u})for(u32 h:{1u,54u,1080u})
    for(bool array:{false,true})for(bool mip:{false,true}){
        IR::Inst x{Opcode::ImageQueryDimensions,mip,{}};
        patch(x,{w-1,h-1,6},{array});
        assert(!x.replacement.fp);
        const std::array<u32,4> expected{w,h,array?6u:0u,u32(mip)};
        assert(x.replacement.words==expected);
    }
}
'''
with tempfile.TemporaryDirectory() as tmp:
    exe=tmp+"/fmask"
    subprocess.run(["c++","-std=c++20","-x","c++","-","-o",exe],input=program,text=True,check=True)
    subprocess.run([exe],check=True)
print("FMASK: 3 vector replacements and 48 dimension/array/mip cases OK")
