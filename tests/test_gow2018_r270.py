from pathlib import Path
import os
import subprocess
import tempfile
import unittest
import runpy

ROOT = Path(__file__).resolve().parents[1]
VK = ROOT / 'gpu/shadps4/video_core/renderer_vulkan'


class GuestAA(unittest.TestCase):
    def test_existing_install(self):
        source = (ROOT/'tools/android/bionic/run-bionic.sh').read_text()
        policy = source[source.index('resolution=$(setting render_resolution)'):source.index('if [ "${GOW2018_FSR:-0}" = 1 ]; then')]
        policy += source[source.index('# R270.'):source.index('fog=$(setting gow2018_fog_off)')]
        plan = runpy.run_path(str(ROOT/'scripts/gow2018.py'))['plan']
        for preset, render in [('720p','720p'),('540p','540p'),('480p','480p'),('360p','360p'),
                               ('gsr720u','540p'),('gsr720q','480p'),('gsr720p','360p'),
                               ('gsr1080p','540p'),('gsr1080q','720p'),('fsr720q','480p')]:
            shell = 'setting(){ if [ "$1" = render_resolution ]; then echo "$preset"; else echo 1; fi; }\n'
            out = subprocess.check_output(['sh','-ec',shell + policy +
                'echo "$resolution $low ${GOW111_NO_TAA:-off}"'],
                env=dict(os.environ,preset=preset,GOW3_ANDROID_PORT='1',GOW111_NO_TAA='960x540'),text=True)
            self.assertEqual(out.splitlines()[-1],render+' 0 off')
            self.assertFalse({0x3111bc,0x420e5d} & {a for a,_,_ in plan('120',render,'0')})

    def test_post_display(self):
        src = (VK/'gow2018_fsr.inc').read_text()
        self.assertIn('readInput126(&dst)',src)
        self.assertIn('info.jitterOffset = {0.f,0.f}',src)
        self.assertNotIn('Halton(',src)
        self.assertNotIn('gow_spatial110',src)
        self.assertIn('directInput ? guestView : *gow_rgb_view',src)
        for f in ['gow129_record.inc','gow267_record.inc']:
            self.assertIn('sceneView270',(VK/f).read_text())

    def test_display_copy(self):
        cpp = r"""
#include "gow2018_decode.h"
#include <cassert>
int main() {
    for(unsigned w : {640,854,960,1280}) {
        auto code=Gow2018::Decode(w,w==854 ? 480 : w*9/16,false,false,true);
        unsigned fetch=0, write=0;
        for(size_t i=5;i<code.size();i+=code[i]>>16) {
            assert(code[i]>>16);
            unsigned op=code[i]&65535;
            if(op==95) fetch=code[i+2];
            if(op==99) { assert(fetch && code[i+3]==fetch); ++write; }
            assert(op!=12);
        }
        assert(write==1);
    }
}"""
        with tempfile.TemporaryDirectory() as d:
            binary = Path(d)/'display'
            subprocess.run(['g++','-std=c++20','-include','stddef.h','-I',str(VK),'-x','c++','-','-o',str(binary)],
                           input=cpp,text=True,check=True)
            subprocess.run([binary],check=True)
