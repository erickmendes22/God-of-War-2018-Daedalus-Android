"""Replay the depth mask sampler selection without requiring private game data."""
from pathlib import Path
import subprocess
import tempfile
import unittest


class ResolutionMasks(unittest.TestCase):
    def test_masks(self):
        source = r"""
#include "gow62_sampler.h"
#include <cassert>
#include <cmath>
using namespace Gow62;
int main() {
    for (auto size : {"1280x720","1920x1080","754x424",""}) {
        assert(MaskPreset269(size,false)==Material::Ordinary);
    }
    assert(MaskPreset269(nullptr,false)==Material::Ordinary);
    static_assert(MaskPair269(0xeda26ff7,0xf9886463));
    static_assert(MaskPair269(0xba9515f2,0x1ce569d1));
    static_assert(!MaskPair269(0x719ac81d,0xd4eee789));
    static_assert(!MaskPair269(0xeda26ff7,0x1ce569d1));
    static_assert(!MaskPair269(0x100000000ULL+0xeda26ff7,0xf9886463));
    struct Preset { const char* size; float width; Material kind; };
    for (auto p : {Preset{"960x540",960,Material::Mask540},
                   Preset{"854x480",854,Material::Mask480},
                   Preset{"640x360",640,Material::Mask360}}) {
        assert(MaskPreset269(p.size,true)==Material::Ordinary);
        const auto kind=MaskPreset269(p.size,false);
        assert(kind==p.kind);
        const float shift=std::log2(1280.f/p.width);
        for(float menu : {0.f,.5f,1.f}) {
            float applied=MaskBias269(kind,menu);
            assert(applied>=0 && applied<=menu);
            assert(std::abs(applied+shift-std::max(menu,shift))<1e-5f);
            for(auto other:{Material::Ordinary,Material::Surface,Material::Snow})
                assert(MaskBias269(other,menu)==menu);
            for(int flags=0;flags<128;flags++) {
                bool linear=single_mip(true,flags&1,flags&2,flags&4,flags&8,
                                       flags&16,flags&32,0,(flags&64)?12:0);
                auto mask=filter247(kind,linear,true,false,0,0,linear?applied:menu,menu);
                assert(mask.keep_linear==linear);
                assert(mask.bias==(linear?applied:menu));
            }
        }
    }
}
"""
        root = Path(__file__).resolve().parents[1]
        with tempfile.TemporaryDirectory() as work:
            exe = Path(work) / 'masks'
            subprocess.run(['g++', '-std=c++20', '-Wall', '-Wextra', '-Werror',
                            '-I',root/'gpu/shadps4/video_core/texture_cache',
                            '-x','c++','-','-o',exe],input=source,text=True,check=True)
            subprocess.run([exe],check=True)
