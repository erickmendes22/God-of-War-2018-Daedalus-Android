from pathlib import Path
import subprocess
import tempfile
import unittest

CORE = Path(__file__).resolve().parents[1]/'gpu/shadps4/video_core'
VK = CORE/'renderer_vulkan'

class PostTAA271(unittest.TestCase):
    def test_frame_gap(self):
        code = r"""
#include "gow2018_fsr.h"
#include <cassert>
using namespace Gow2018;
int main() {
    for (unsigned i=0;i<128;++i) {
        bool gsr=i&1, color=i&2, paired=i&4, alias=i&8, order=i&16, depth=i&32, mv=i&64;
        bool active=colorOnly271(gsr,color,paired,alias,order,depth,mv);
        if (!gsr || !color || !paired || alias) assert(!active);
        else assert(active != (order && depth && mv));
    }
    History history{};
    Profile p{854,480,1280,720};
    history.accept(1,p);
    assert(!history.restart(2,16));
    assert(!history.inputs(true,false,false,false,0,2));
    assert(colorOnly271(true,true,true,false,false,false,false));
    assert(history.restart(3,16));
    history.accept(3,p);
    assert(!history.restart(4,16));
}"""
        with tempfile.TemporaryDirectory() as tmp:
            exe=Path(tmp)/'gap'
            subprocess.run(['g++','-std=c++20','-I',str(VK),'-x','c++','-','-o',str(exe)],
                           input=code,text=True,check=True)
            subprocess.run([exe],check=True)

    def test_history_budget(self):
        shader=(CORE/'host_shaders/gsr2/r267/update.comp').read_text()
        self.assertEqual(shader.count('textureLod(history,'),1)
        self.assertLess(shader.index('if (p.flags.y>0.5)'),shader.index('texelFetch(depthBuffer'))
        self.assertIn('mix(0.68,0.14,moving)',shader)
        self.assertIn('weight*clamp(bounded-current',shader)
        source=(VK/'gow2018_fsr.inc').read_text()
        self.assertIn('if (colorOnly) gow_history.drop()',source)
        self.assertIn('readInput126(&dst)',source)
        recording=(VK/'gow267_record.inc').read_text()
        self.assertEqual(recording.count('colorOnly ? sceneView270 : CachedView'),2)
        self.assertEqual(recording.count('run(R::'),2)
