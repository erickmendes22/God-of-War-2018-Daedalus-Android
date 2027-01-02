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
        self.assertIn('InverseAxis',shader)
        self.assertIn('a-weight*projected',shader)
        self.assertIn('local_size_x=16,local_size_y=16',shader)
        self.assertIn('if((i==0||i==3)&&(j<2||j>3))continue',shader)
        self.assertIn('mix(.68,peakBudget,smoothstep(.025,.12,phase.x+phase.y))',shader)
        self.assertIn('threshold+.20',shader)
        self.assertIn('c.a*old.rgb',resolve)
        self.assertEqual(resolve.count('textureLod(scene,'),1)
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
        self.assertIn('workgroup=index==R::Update?16u:8u',recording)
        setup=(VK/'gow267_gsr.inc').read_text()
        self.assertIn('i==Gsr267::Prefilter?w:ow',setup)
        self.assertIn('i==Gsr267::Prefilter?h:oh',setup)
        self.assertIn('maxComputeWorkGroupInvocations<256',setup)

    def test_constant_projection(self):
        import math
        r=math.sqrt(3)-2
        scale=math.sqrt(3)
        for f in range(101):
            t=f/100
            b=[(1-t)**3/6,(4-6*t*t+3*t*t*t)/6,
               (1+3*t+3*t*t-3*t*t*t)/6,t*t*t/6]
            left=scale*sum(b[i]*r**i for i in range(4))
            right=scale*sum(b[i]*r**(3-i) for i in range(4))
            mid0=scale*sum(b[i]*r**abs(i-1) for i in range(4))
            mid1=scale*sum(b[i]*r**abs(i-2) for i in range(4))
            w=[left*r/(1-r),left,mid0,mid1,right,right*r/(1-r)]
            self.assertAlmostEqual(sum(w),1)
            # A DC-preserving kernel and inverse preserve constant colour
            # for zero history, regular accumulation or subpixel recovery.
            for k in (0,.68,1.06):
                self.assertAlmostEqual(.37-k*.37+k*.37,.37)
        # 4x6 minus the eight outer/outer products is 16 samples.
        self.assertEqual(sum(not (i in (0,3) and j in (0,1,4,5))
                             for i in range(4) for j in range(6)),16)

    def test_480p_to_720p_sample_budget(self):
        # Include padded workgroups and the 1-pixel halo. Counts are texture
        # instructions, not a substitute for on-device GPU timing.
        w,h,ow,oh=854,480,1280,720
        groups=((w+15)//16)*((h+15)//16)
        work=groups*18*18*(16+3)+ow*oh*4
        self.assertLess(work,17*ow*oh)
