"""Exercise material policy against the captured pre-lighting render passes."""
from pathlib import Path
import os
import re
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
CAPTURE = os.environ.get("GOW246_CAPTURE")
CODE = r"""
#include "renderer_vulkan/gow246_normal.h"
#include "texture_cache/gow62_sampler.h"
#include <cassert>
#include <cmath>
#include <iostream>
int main() {
    unsigned long long hash;
    bool expected;
    while (std::cin >> std::hex >> hash >> expected) {
        const bool layer=Gow246::NormalLayer(hash);
        assert(layer==expected);
        for (unsigned state=0;state<128;state++) {
            bool enabled=state&1, depth=state&2, aniso=state&4, normalized=state&8;
            bool blend=state&16, bilinear=state&32, mip=state&64;
            bool eligible=Gow62::single_mip(true,depth,aniso,normalized,blend,bilinear,mip,0,8);
            auto material=Gow62::filter204(layer,eligible,true,aniso,-.25f,0,1);
            bool nearest=enabled && eligible && !material.keep_linear;
            assert(nearest==(enabled && eligible && !expected));
            assert(material.bias==.75f);
            assert(!Gow62::single_mip(true,depth,aniso,normalized,blend,bilinear,mip,0,0));
            if (!enabled || !eligible || !layer) continue;
            // Synthetic adjacent normal samples. Test a subpixel crossing
            // around the closest-level switch at each render scale.
            for (float width:{640,754,854,960,1280,1920}) {
                const float lod=std::log2(4096.f/width)+material.bias;
                const float boundary=std::floor(lod)+.5f;
                auto sample=[&](float x){
                    float w=nearest ? std::round(x)-std::floor(x) : x-std::floor(x);
                    return .81f*(1-w)+.43f*w;
                };
                assert(std::abs(sample(boundary-.001f)-sample(boundary+.001f))<.001f);
            }
        }
    }
}
"""


class NormalLayers(unittest.TestCase):
    def check_policy(self, rows):
        with tempfile.TemporaryDirectory() as tmp:
            subprocess.run(["c++", "-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror",
                            "-I", ROOT/"gpu/shadps4/video_core", "-x", "c++", "-", "-o", "test"],
                           cwd=tmp, input=CODE, text=True, check=True)
            subprocess.run(["./test"], cwd=tmp, check=True, text=True,
                           input="".join(f"{shader} {int(normal)}\n" for shader, normal in rows))

    def test_normal_and_color(self):
        self.check_policy([(s, True) for s in "e0d0c62e a097f8c8 e5accb7f 790e08a0 affbf38f e2a74f56".split()]
                          + [(s, False) for s in "8e52e8f0 da8e660 3bf758c9 429e8ec7 0".split()])

    @unittest.skipUnless(CAPTURE, "optional 5911-5913 passes.txt")
    def test_device_trace(self):
        trace = (Path(CAPTURE)/"passes.txt").read_text()
        address = re.search(r"lighting-normal addr=(\w+)", trace)[1]
        rows = []
        for block in trace.split("\n#")[1:]:
            header = block.splitlines()[0]
            if "graphics " not in header or "blend=1" not in header:
                continue
            shader = re.search(r"shader=(\w+)", header)[1]
            rows.append((shader, f"  target {address} " in block))
        self.assertEqual(sum(normal for _, normal in rows), 56)
        print("captured blended draws", len(rows))
        self.check_policy(rows)
