"""Replay the actual invalidation body with synthetic texture ownership."""
from pathlib import Path
import subprocess
import tempfile

root=Path(__file__).resolve().parents[2]
source=(root/'gpu/shadps4/video_core/texture_cache/texture_cache.cpp').read_text()
start=source.index('void TextureCache::InvalidateMemoryFromGPU(')
end=source.index('\n}',start)+2
body=source[start:end].replace('TextureCache::','')
fixture=r'''
#include <cassert>
#include <cstdint>
#include <mutex>
#include <array>
using VAddr=uint64_t; using ImageId=unsigned;
namespace Shader::Tlou2 {bool enabled=true; bool Enabled(){return enabled;}}
namespace ImageFlagBits {enum {GpuModified=1,GpuDirty=2,Aliased=4,StencilDirty=8};}
bool True(unsigned v){return v!=0;}
struct Image {
    struct {VAddr guest_address;size_t size;} info;
    unsigned flags=0, invalidations=0;
    bool Overlaps(VAddr p,size_t n){return p<info.guest_address+info.size && info.guest_address<p+n;}
};
std::array<Image,5> slot_images;
std::mutex mutex;
enum class ReadbackSource {GpuPartialWrite};
void ResolveReadbacks(VAddr,size_t,bool,ReadbackSource){}
template<class F> void ForEachImageInRegion(VAddr p,size_t n,F f){
    for(unsigned i=0;i<slot_images.size();++i) if(slot_images[i].Overlaps(p,n)) f(i,slot_images[i]);
}
void InvalidateAlias(Image& i){++i.invalidations;}
ImageId GetAssociatedDepth(Image&){return 0;}
void reset(){
    slot_images={Image{{0x1000,0x1000}},Image{{0x1000,0x1000},ImageFlagBits::GpuModified},
                 Image{{0x1000,0x1000},ImageFlagBits::Aliased},Image{{0x3000,0x1000}},
                 Image{{0x1400,0x100}}};
}
'''
checks=r'''
int main(){
    reset(); InvalidateMemoryFromGPU(0x1400,0x200);
    assert(slot_images[0].flags&ImageFlagBits::GpuDirty);
    assert(slot_images[0].invalidations==1);
    assert(slot_images[1].flags==ImageFlagBits::GpuModified);
    assert(slot_images[2].flags==ImageFlagBits::Aliased);
    assert(slot_images[3].flags==0);
    assert(slot_images[4].flags&ImageFlagBits::GpuDirty);
    reset(); InvalidateMemoryFromGPU(0x1404,4);
    assert(slot_images[0].flags==0 && slot_images[4].flags==0);
    reset(); InvalidateMemoryFromGPU(0x1200,65ull<<20);
    assert(slot_images[0].flags==0 && slot_images[3].flags==0);
    reset(); Shader::Tlou2::enabled=false; InvalidateMemoryFromGPU(0x1400,0x200);
    assert(slot_images[0].flags==0 && slot_images[4].flags&ImageFlagBits::GpuDirty);
}
'''
with tempfile.TemporaryDirectory() as tmp:
    cpp=Path(tmp)/'texture.cpp'; exe=Path(tmp)/'texture'
    cpp.write_text(fixture+body+checks)
    subprocess.run(['c++','-std=c++20','-O2',str(cpp),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print('Inner GPU copy: uploaded mip invalidated; rendered/alias targets and small/huge writes preserved')
