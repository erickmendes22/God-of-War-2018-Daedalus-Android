"""Frame pacing and runtime switches, without a game or Android device."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class ZeroFG(unittest.TestCase):
    def test_budget(self):
        src = r"""
#include "gow211_pacing.h"
#include <cassert>
using namespace std::chrono_literals;
using B=Vulkan::FrameBudget211;
int main() {
    assert(B::fit(0ns,4,120).count==1);
    assert(B::fit(200ms,4,120).count==1);
    assert(B::fit(33333333ns,4,60).count==2);
    assert(B::fit(33333333ns,4,90).count==3);
    assert(B::fit(33333333ns,4,120).count==4);
    assert(B::fit(16666667ns,4,120).count==2);
    assert(B::fit(16666667ns,4,60).count==1);
    for(unsigned hz:{60,90,120,144})
        for(unsigned mult:{1,2,3,4})
            for(int i=1;i<=200;++i) {
                auto result=B::fit(i*1ms,mult,hz);
                assert(result.count>=1 && result.count<=mult);
                assert(result.interval.count()*std::min(hz,120u)>=1000000000);
            }
}
"""
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp)/"budget"
            subprocess.run(["g++","-std=c++20","-I",ROOT/"gpu/shadps4/video_core/renderer_vulkan",
                            "-x","c++","-","-o",exe],check=True,text=True,input=src)
            subprocess.run([exe],check=True)


    def test_fractional_slots(self):
        src = r"""
#include "gow211_pacing.h"
#include <cassert>
#include <cmath>
using P=Vulkan::SmoothPresentation256;
using Ns=P::Ns;
int main() {
    for (unsigned hz : {60u,90u,120u})
        for (unsigned fps : {25u,30u,40u,45u,50u,60u,68u,70u,90u,120u})
            for (unsigned factor : {2u,3u,4u}) {
                if (fps > hz) continue;
                P p{};
                Ns now{};
                long slots=0;
                for (unsigned i=0; i<1200; ++i) {
                    // Deterministic, zero-mean source jitter (2 ms peak).
                    const Ns elapsed(1000000000LL/fps + ((i%2)?2000000:-2000000));
                    now+=elapsed;
                    p.begin(now,elapsed,factor,hz,i!=0);
                    assert(p.phases>=1 && p.phases<=factor);
                    if(i) assert(p.step.count()*hz>=1000000000LL);
                    slots+=p.phases;
                    p.sent=p.phases;
                }
                const double achieved=double(slots)*fps/1200;
                assert(std::abs(achieved-std::min(fps*factor,hz))<1.0);
            }
    P p{};
    p.begin(Ns(1),Ns(16000000),4,120,true);
    p.begin(Ns(200000000),Ns(199999999),4,120,true);
    assert(p.phases==1 && p.step==Ns(0) && p.credit==Ns(0));
    p.begin(Ns(216666666),Ns(16666666),4,120,false);
    assert(p.phases==1 && p.credit==Ns(0));
}
"""
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp)/"fractional"
            subprocess.run(["g++","-std=c++20","-I",ROOT/"gpu/shadps4/video_core/renderer_vulkan",
                            "-x","c++","-","-o",exe],check=True,text=True,input=src)
            subprocess.run([exe],check=True)
