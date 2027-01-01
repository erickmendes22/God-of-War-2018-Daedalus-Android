"""Exercise the production format table and T# predicate without a Vulkan device."""
from pathlib import Path
import re
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2] / "gpu/shadps4/video_core"
formats = (root/"amdgpu/pixel_format.h").read_text()
convert = (root/"renderer_vulkan/liverpool_to_vk.cpp").read_text()
renderer = (root/"renderer_vulkan/vk_rasterizer.cpp").read_text()
table = convert[convert.index("std::span<const SurfaceFormatInfo> SurfaceFormats()"):
                convert.index("vk::Format SurfaceFormat(")]
check = renderer[renderer.index("bool IsKnownFormat("):renderer.index("} // namespace",renderer.index("bool IsKnownFormat("))]
# Retain the actual pair table. Only Vulkan enum names and unrelated format flags are mocked.
names = sorted(set(re.findall(r'vk::Format::(\w+)', table)))
code = r"""
#include <array>
#include <cassert>
#include <cstdio>
#include <cstdint>
#include <span>
#define DEBUG_ASSERT assert
using u32=uint32_t;
namespace AmdGpu {
""" + formats[formats.index('enum class DataFormat'):formats.index('enum class NumberClass')] + '''
''' + formats[formats.index('constexpr bool IsFmask'):formats.index('\n}',formats.index('constexpr bool IsFmask'))+2] + '''
struct Image {
 DataFormat d; NumberFormat n; unsigned width=7,pitch=8,base_array=0,last_array=0;
 DataFormat GetDataFmt() const{return d;}
 NumberFormat GetNumberFmt() const{return n;}
 bool IsTiled() const{return true;}
 unsigned Pitch() const{return pitch;}
};
}
namespace Shader::Tlou2 { bool Enabled(){return true;} }
namespace vk {enum class Format {''' + ','.join(names) + '''};}
namespace LiverpoolToVK {
struct SurfaceFormatInfo { AmdGpu::DataFormat data_format; AmdGpu::NumberFormat number_format; vk::Format vk_format; };
constexpr auto CreateSurfaceFormatInfo(AmdGpu::DataFormat d,AmdGpu::NumberFormat n,vk::Format f){
 return SurfaceFormatInfo{d,n,f};
}
''' + table + '}\n' + check + r'''
int main(){
 using D=AmdGpu::DataFormat;using N=AmdGpu::NumberFormat;
 using namespace LiverpoolToVK;
 assert(!IsUsableSharp({D(44),N(0)},false));
 assert(!IsUsableSharp({D(41),N(14)},false));
 assert(!IsKnownFormat(D(64),N(0),false));
 assert(!IsKnownFormat(D(1),N(16),false));
 assert(!IsKnownFormat(D(~0u),N(~0u),true));
 auto lookup=[](D d,N n){
   for(auto pair:SurfaceFormats())
      if(pair.data_format==d && pair.number_format==n) return pair.vk_format;
   return vk::Format::eUndefined;
 };
 unsigned tested=0;
 for(unsigned d=0;d<64;d++) for(unsigned n=0;n<16;n++) for(bool storage:{true,false}){
    const bool known=lookup(D(d),N(n))!=vk::Format::eUndefined && d &&
       !(d>=44 && d<=56) && (!storage || n!=9 || lookup(D(d),N(0))!=vk::Format::eUndefined);
    assert(IsKnownFormat(D(d),N(n),storage)==known);
    assert(IsUsableSharp({D(d),N(n)},storage)==(known && d!=13));
    ++tested;
 }
 AmdGpu::Image img{D::FormatBc7,N::Srgb};
 assert(IsUsableSharp(img,false));
 img.pitch=1;assert(!IsUsableSharp(img,false));
 img.pitch=9;assert(!IsUsableSharp(img,false));
 img.pitch=8;img.base_array=2;assert(!IsUsableSharp(img,false));
 printf("%u sampled/storage combinations incl. 44/0 and 41/14 OK\n", tested);
}
'''
with tempfile.TemporaryDirectory() as tmp:
    exe=Path(tmp)/'pairs'
    subprocess.run(['c++','-std=c++20','-O2','-fsanitize=undefined','-fno-sanitize-recover=all',
                    '-x','c++','-','-o',str(exe)],input=code,text=True,check=True)
    subprocess.run([exe],check=True)
