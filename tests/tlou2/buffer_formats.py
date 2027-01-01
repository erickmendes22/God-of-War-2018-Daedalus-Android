"""Replay R28's null SNORM_NZ descriptor and exercise the actual conversion rules."""
from pathlib import Path
import subprocess, tempfile
root=Path(__file__).resolve().parents[2]/'gpu/shadps4'
header=(root/'video_core/amdgpu/pixel_format.h').read_text()
lower=(root/'shader_recompiler/ir/passes/lower_buffer_format_to_raw.cpp').read_text()
def section(text,start,end):
    i=text.index(start)
    return text[i:text.index(end,i)]
code = 'using u32=unsigned; namespace AmdGpu {\n'
code += section(header,'enum class DataFormat','enum class NumberClass')
code += section(header,'enum class NumberConversion','union CompMapping')
code += section(header,'constexpr DataFormat RemapDataFormat','constexpr CompMapping RemapSwizzle')
code += section(header,'constexpr NumberConversion MapNumberConversion','constexpr NumberClass GetNumberClass')
code += '}\n'+section(lower,'static constexpr bool SupportsBufferFormat','static void LowerBufferFormatInst')
code += r"""
using namespace AmdGpu;
using D=DataFormat;
using N=NumberFormat;
using C=NumberConversion;
extern "C" unsigned evaluate(unsigned d,unsigned n){
    auto mapped=RemapDataFormat(D(d));
    auto numeric=RemapNumberFormat(N(n),mapped);
    return (u32(MapNumberConversion(N(n),D(d)))<<8) | SupportsBufferFormat(mapped,numeric);
}
"""
if __name__=='__main__':
    function=lower[lower.index('static void LowerBufferFormatInst'):]
    assert function.index('if (!SupportsBufferFormat') < function.index('const auto format_info')
    assert function.index('const auto is_inst_typed') < function.index('if (!SupportsBufferFormat')
    tests=r"""
#include <cassert>
#include <cstdio>
int main(){
    assert(evaluate(0,6)==0);
    unsigned valid=0;
    for(unsigned d=0;d<64;d++)for(unsigned n=0;n<16;n++){
        auto result=evaluate(d,n);
        if(d==0||d>=15) assert(!(result&1));
        if(n==6){
           auto want=(d==1||d==3||d==10)?C::Sint8ToSnormNz:
                     (d==2||d==5||d==12)?C::Sint16ToSnormNz:C::None;
           assert(result>>8==u32(want));
        }
        valid+=result&1;
    }
    assert((evaluate(4,7)&1) && (evaluate(1,0)&1) && !(evaluate(6,0)&1));
    printf("1024 format pairs, %u lowerable, 0/6 and all SnormNz widths OK\n",valid);
}
"""
    with tempfile.TemporaryDirectory() as folder:
        exe=Path(folder)/'formats'
        subprocess.run(['c++','-std=c++20','-O2','-fsanitize=undefined','-fno-sanitize-recover=all',
                        '-x','c++','-','-o',str(exe)],input=code+tests,text=True,check=True)
        subprocess.run([exe],check=True)
