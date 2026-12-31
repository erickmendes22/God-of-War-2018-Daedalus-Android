import subprocess
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

class TexturePressure(unittest.TestCase):
    def test_clean_and_idle(self):
        vk = Path(__file__).resolve().parents[1]/'gpu/shadps4/video_core/renderer_vulkan'
        with TemporaryDirectory() as d:
            exe=Path(d)/'test'
            subprocess.run(['c++','-std=c++20','-I',vk,'-x','c++','-','-o',exe],input=r'''
#include "gow197_memory.h"
#include <cassert>
struct Image {
    struct { struct {bool is_block=true;} props; unsigned guest_address=1,guest_size=524288; } info;
    struct {bool texture=true, storage=false, render_target=false, depth_target=false,vo_surface=false;} usage;
    struct {bool is_bound=false,is_target=false,needs_rebind=false;} binding;
    bool scene_proxy=false;
    unsigned tick_accessed_last=4;
};
int main(){
    setenv("GOW138_RAM_PROFILE","12",1);
    Gow197::Pressure p;
    for(int i=1;i<=8;++i){
        p.update({0,900*Gow197::MiB,true},i*250,i);
        assert(Gow118::coldTextures.load()==(i==8));
    }
    p.update({0,1400*Gow197::MiB,true},2250,9);
    assert(!Gow118::coldTextures.load());
    Gow116::Recent r;
    for(unsigned i=0;i<=64;++i)r.smooth(800+i*8,500+i*10,1,1000);
    assert(r.coldCutoff(1140)==500 && !r.coldCutoff(1141));
    r.smooth(2000,1200,1,1000);
    assert(r.coldCutoff(1200)<=960);
    Image im;
    auto ok=[](unsigned t){return t<5;};
    assert(Gow118::cold238(im,ok));
    for(auto flag:{&im.usage.storage,&im.usage.render_target,&im.usage.depth_target,
                   &im.usage.vo_surface,&im.binding.is_bound,&im.binding.is_target,
                   &im.binding.needs_rebind,&im.scene_proxy,&im.info.props.is_block,&im.usage.texture}){
        *flag=!*flag;
        assert(!Gow118::cold238(im,ok));
        *flag=!*flag;
    }
    im.tick_accessed_last=5;
    assert(!Gow118::cold238(im,ok));
}
''',text=True,check=True)
            subprocess.run([exe],check=True)
