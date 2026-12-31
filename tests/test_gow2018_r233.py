import subprocess
import tempfile
import unittest
from pathlib import Path

VK = Path(__file__).resolve().parents[1]/'gpu/shadps4/video_core/renderer_vulkan'


class Permutations(unittest.TestCase):
    def test_exact_slots(self):
        source = (VK/'vk_pipeline_serialization.cpp').read_text()
        start = source.index('const auto& slots = it_pgm.value()->modules;')
        end = source.index('it_pgm.value()->InsertPermut', start)
        body = source[start:end].rsplit('}', 1)[0]
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp)/'slots'
            subprocess.run(['c++','-std=c++20','-x','c++','-o',exe,'-'],check=True,input=r'''
#include <vector>
#include <cassert>
struct Entry {int spec, module;};
struct Cache {
    std::vector<Entry> modules;
    Cache* value(){return this;}
} it_pgm;
struct Device {int GetDevice(){return 0;}} instance;
int calls;
int CompileSPV(int spv,int){++calls; return spv;}
bool load(unsigned perm_idx,int spec,int spv){
    int module=0;
''' + body + r'''
    auto& dest=it_pgm.modules;
    if(dest.size()<=perm_idx)dest.resize(perm_idx+1);
    dest[perm_idx]={spec,module};
    return true;
}
int main(){
    assert(load(3,1,11) && load(35,1,12));
    assert(load(168,2,13) && load(140,2,14));
    assert(load(140,2,15) && !load(140,3,16));
    assert(it_pgm.modules[140].module==14 && it_pgm.modules[168].module==13);
    assert(it_pgm.modules[3].module==11 && it_pgm.modules[35].module==12 && calls==4);
}
''',text=True)
            subprocess.run([exe],check=True)
