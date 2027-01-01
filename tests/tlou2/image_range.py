"""Compare the production overlapping-image copy selector against the previous version."""
import argparse
from pathlib import Path
import subprocess
import tempfile

root=Path(__file__).resolve().parents[2]
parser=argparse.ArgumentParser()
parser.add_argument('--baseline')
args=parser.parse_args()
path='gpu/shadps4/video_core/texture_cache/texture_cache.cpp'
fixture=r'''
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <vector>
using VAddr=uint64_t; using s32=int32_t; using u64=uint64_t;
struct ImageId {
    unsigned index{};
    explicit operator bool() const{return index!=0;}
};
using ImageIds=std::vector<ImageId>;
struct Image {
    struct { VAddr guest_address; size_t guest_size; } info;
    u64 tick_accessed_last;
    bool valid;
    bool SafeToDownload()const{return valid;}
};
namespace Shader::Tlou2 { bool active=true; bool Enabled(){return active;} }
struct Images {
    std::vector<Image> all;
    Image& operator[](ImageId id){return all[id.index];}
};
struct TextureCache {
    Images slot_images;
    template<class F>void ForEachImageInRegion(VAddr addr,size_t size,F f) {
        for(unsigned i=1;i<slot_images.all.size();i++){
            auto& image=slot_images.all[i];
            if(image.info.guest_address<addr+size &&
               addr<image.info.guest_address+image.info.guest_size)f(ImageId{i},image);
        }
    }
    unsigned touched{};
    void TouchImage(Image&){++touched;}
    ImageId FindImageFromRange(VAddr,size_t,bool=true);
};
#define LOG_WARNING(...) ((void)0)
'''
checks=r'''
int main(){
    TextureCache cache;
    cache.slot_images.all={
        {{0,0},0,false},
        {{0x1000,4096},4,true},
        {{0x1000,4096},9,true},
        {{0x1000,4096},11,false},
        {{0x1000,2048},99,true}
    };
    const auto a=cache.FindImageFromRange(0x1000,4096);
    printf("exact_valid=%u expected=2\n",a.index);
#ifdef BASELINE
    assert(a.index==1);
#else
    assert(a.index==2 && cache.touched==1);
    assert(cache.FindImageFromRange(0x1000,4096,false).index==3);
    Shader::Tlou2::active=false;
    assert(cache.FindImageFromRange(0x1000,4096).index==1);
    Shader::Tlou2::active=true;
    assert(cache.FindImageFromRange(0x1000,2048).index==4);
    assert(!cache.FindImageFromRange(0x1000,1024));
#endif
}
'''
def run(revision=None):
    source=subprocess.check_output(['git','-C',str(root),'show',revision+':'+path],text=True) if revision else (root/path).read_text()
    start=source.index('ImageId TextureCache::FindImageFromRange(')
    end=source.index('\nImageView& TextureCache::FindTexture(',start)
    with tempfile.TemporaryDirectory() as tmp:
        cpp=Path(tmp)/'range.cpp';exe=Path(tmp)/'range'
        cpp.write_text(fixture+source[start:end]+checks)
        cmd=['c++','-std=c++20','-O2',str(cpp),'-o',str(exe)]
        if revision:cmd.insert(1,'-DBASELINE')
        subprocess.run(cmd,check=True)
        subprocess.run([str(exe)],check=True)
if args.baseline:run(args.baseline)
run()
