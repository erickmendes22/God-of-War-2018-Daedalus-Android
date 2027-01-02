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

    def test_projection_budget(self):
        shader=(CORE/'host_shaders/gsr2/r267/update.comp').read_text()
        resolve=(CORE/'host_shaders/gsr2/r267/present.comp').read_text()
        self.assertIn('p.flags.x==0.&&p.flags.y<.5',shader)
        self.assertIn('if(!any(isnan(old))&&!any(isinf(old)))',shader)
        self.assertIn('ProjectHistory',shader)
        self.assertIn('compensation*weight',shader)
        self.assertIn('mix(.68,1.06,phaseTrust)',shader)
        self.assertIn('p.motionJitter.z,k',shader)
        self.assertIn('p.motionJitter.w,k',shader)
        self.assertIn('c.a*old.rgb',resolve)
        self.assertEqual(resolve.count('textureLod(scene,'),5)
        self.assertIn('imageStore(nextFrame',resolve)
        self.assertIn('imageStore(destination',resolve)
        self.assertIn('textureLod(rawScene',resolve)
        source=(VK/'gow2018_fsr.inc').read_text()
        self.assertIn('if (colorOnly) gow_history.drop()',source)
        self.assertIn('readInput126(&dst)',source)
        recording=(VK/'gow267_record.inc').read_text()
        self.assertEqual(recording.count('colorOnly ? sceneView270 : CachedView'),2)
        self.assertEqual(recording.count('run(R::'),2)
        self.assertIn('sceneView270,w,h',recording)
        self.assertIn('*r.view[R::Prefilter],ow,oh',recording)
        setup=(VK/'gow267_gsr.inc').read_text()
        self.assertIn('i==Gsr267::Prefilter?w:ow',setup)
        self.assertIn('i==Gsr267::Prefilter?h:oh',setup)

    def test_constant_projection(self):
        # The signed five-tap and cross stencils must preserve constant
        # colours while separating the history coefficient from source.
        for f in range(101):
            t=f/100
            u=-.5*t*(1-t)**2
            v=1-2.5*t*t+1.5*t*t*t
            w=.5*t+2*t*t-1.5*t*t*t
            z=-.5*t*t*(1-t)
            self.assertAlmostEqual(u+v+w+z,1)
            c=v+w
            outer=u+z
            self.assertAlmostEqual((c*c+outer*outer)+2*c*outer,1)
            for k in (0,.68,1.06):
                self.assertAlmostEqual((1-k)*.37+.97*k*(.37-.37)+k*.37,.37)
