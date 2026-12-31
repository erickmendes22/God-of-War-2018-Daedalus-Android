"""Pre-lighting terrain sampler tests, with optional paired R246 capture."""
import os
import re
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
CAP = os.environ.get('GOW247_CAPTURE')


class Snow(unittest.TestCase):
    def test_terrain_filter(self):
        code = r"""
#include "renderer_vulkan/gow246_normal.h"
#include "texture_cache/gow62_sampler.h"
#include <cassert>
#include <cmath>
using namespace Gow62;
int main() {
    static_assert(Gow246::SnowTerrain(0xa1251b73,0xcc708208));
    static_assert(Gow246::SnowTerrain(0xa1251b73,0x485ba233));
    static_assert(!Gow246::SnowTerrain(0x719ac81d,0x485ba233));
    static_assert(!Gow246::SnowTerrain(0xa1251b73,0x790e08a0));
    static_assert(unsigned(Material::Ordinary)==0 && unsigned(Material::Surface)==1 &&
                  unsigned(Material::Snow)==2);
    for(float scale:{640.f/1280,754.f/1280,854.f/1280,960.f/1280,960.f/1920,1280.f/1920,1.f})
    for(float menu:{0.f,.5f,1.f})
    for(float guest:{-.25f,0.f,1.f})
    for(auto kind:{Material::Ordinary,Material::Surface,Material::Snow})
    for(unsigned f=0; f<8; ++f) {
        const bool game=f&1, aniso=f&2, linear=(f&4) && !aniso;
        const float scene=std::log2(scale), applied=scale==1 ? menu:0.f;
        auto old=filter204(kind!=Material::Ordinary,linear,game,aniso,guest,scene,applied);
        auto now=filter247(kind,linear,game,aniso,guest,scene,applied,menu);
        assert(old.keep_linear==now.keep_linear);
        if(kind!=Material::Snow || !linear) assert(old.bias==now.bias);
        else assert(now.bias>=.5f && now.bias>=guest+menu && now.bias>=old.bias);
    }
    assert(filter247(Material::Snow,true,true,false,-.25f,-.58f,0.f,1.f).bias==.75f);
}
"""
        with tempfile.TemporaryDirectory() as tmp:
            subprocess.run(['c++','-std=c++20','-Wall','-Wextra','-Werror','-I',
                            ROOT/'gpu/shadps4/video_core','-x','c++','-','-o','check'],
                           input=code,text=True,cwd=tmp,check=True)
            subprocess.run(['./check'],cwd=tmp,check=True)

    @unittest.skipUnless(CAP, 'optional 133347 capture')
    def test_pre_lighting(self):
        import numpy as np
        path = Path(CAP)
        trace = (path/'passes.txt').read_text()
        layers = re.findall(r'graphics indirect=0 shader=(\w+) vs=a1251b73 .*?blend=0 depth=1', trace)
        self.assertEqual(set(layers), {'cc708208','485ba233'})
        frames = {}
        for file,kind,flip in re.findall(r'grid (\d+.raw) (\S+) .*?flip=(\d+) ', trace):
            if kind not in ('lighting-normal','opaque-normal','lighting-color','lighting-scalar'):
                continue
            if kind.endswith('normal'):
                raw=np.fromfile(path/file,'<u4').reshape(54,96)
                grid=np.stack([(raw>>i)&1023 for i in (0,10,20)],axis=-1)/1023
            elif kind=='lighting-color':
                grid=np.fromfile(path/file,'u1').reshape(54,96,4)[:,:,:3]/255
            else:
                grid=np.fromfile(path/file,'<f4').reshape(54,96,1)
            frames.setdefault(int(flip),{})[kind]=grid[37:47,79:90]
        peaks=unchanged=0
        for i,b in frames.items():
            a=frames.get(i-1,{})
            if len(a)!=4 or len(b)!=4: continue
            def delta(k):
                return abs(a[k]-b[k]).max(axis=2)
            stable=(delta('lighting-color')<.01)&(delta('lighting-scalar')<.01)
            peak=stable&(delta('lighting-normal')>.1)
            peaks+=peak.sum()
            for frame in (a,b):
                peak &= abs(frame['lighting-normal']-frame['opaque-normal']).max(axis=2)<=1/1023
            unchanged+=peak.sum()
        self.assertEqual((peaks,unchanged),(893,893))
