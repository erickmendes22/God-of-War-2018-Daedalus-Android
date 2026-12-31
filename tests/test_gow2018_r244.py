import subprocess
import tempfile
import unittest
from pathlib import Path


class ColdScan(unittest.TestCase):
    def test_progress_and_detach(self):
        root = Path(__file__).resolve().parents[1]
        with tempfile.TemporaryDirectory() as tmp:
            subprocess.run(["c++", "-std=c++20", "-Wall", "-Wextra", "-Werror",
                            "-I", root/"gpu/shadps4", "-x", "c++", "-", "-o", "scan"],
                           cwd=tmp, check=True, text=True, input=r"""
#include <cassert>
#include <cstddef>
#include "common/lru_cache.h"
int main() {
    Common::LeastRecentlyUsedCache<unsigned,unsigned> cache;
    for(unsigned i=0;i<300;i++) assert(cache.Insert(i,1)==i);
    unsigned probes=0, freed=0;
    auto visit=[&](unsigned id) {
        ++probes;
        assert(id!=128 && id!=129 && id!=999);
        if(id!=270) return false;
        cache.Free(id);
        ++freed;
        return true;
    };
    cache.ScanCold(1,128,visit);
    assert(probes==128 && !freed);
    cache.Touch(128,20);
    cache.Free(129);
    assert(cache.Insert(999,20)==129);
    cache.ScanCold(1,128,visit);
    assert(probes==256 && !freed);
    cache.ScanCold(1,128,visit);
    assert(probes==269 && freed==1);
    cache.ScanCold(1,128,visit);
    assert(probes==298 && freed==1);
    cache.ScanCold(1,1,visit);
    assert(probes==299);
    unsigned count=0;
    cache.ForEachItemBelow(1,[&](unsigned id){if(!count) assert(id==0); ++count;});
    assert(count==297);
}
""")
            subprocess.run(["./scan"], cwd=tmp, check=True)
