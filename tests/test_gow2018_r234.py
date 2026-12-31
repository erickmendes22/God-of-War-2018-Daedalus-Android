import subprocess
import tempfile
import unittest
from pathlib import Path

VK = Path(__file__).resolve().parents[1]/'gpu/shadps4/video_core/renderer_vulkan'


class MultiResolution(unittest.TestCase):
    def test_completion_and_dimensions(self):
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp)/'sizes'
            subprocess.run(['c++','-std=c++20','-I',VK,'-x','c++','-o',exe,'-'],check=True,input=r'''
#include "gow196_resume.h"
#include "gow234_variants.h"
#include "gow2018_decode.h"
#include <cassert>
#include <set>
using namespace Gow234;
using namespace Gow196;
int main(int argc,char** argv) {
    Progress progress;
    progress.Restore(argv[1],0,42);
    std::vector<Tag> tags;
    for(auto seed:{sky,tiles,resolve,Tag(0xdeadbeef)}) {
        bool graphics=seed==sky;
        std::vector<uint8_t> bytes(graphics?1612:16);
        bytes[0]=13;
        bytes[4]=!graphics;
        Tag id=seed^(65535+0x9e3779b9ull+(seed<<12)+(seed>>4));
        std::memcpy(bytes.data()+8,&id,8);
        Tag tag=Progress::Stable(bytes);
        tags.push_back(tag);
        assert(specialized(bytes)==(seed!=0xdeadbeef));
        progress.prior.insert(Checksum(bytes));
        progress.prior.insert(Progress::BaseStable(bytes));
        assert(progress.ReuseBlob(tag,bytes)==(seed==0xdeadbeef));
        progress.done.insert(tag);
    }
    progress.Save(argv[1],123);
    for(auto size:sizes) {
        auto name=std::to_string(size.w)+"x"+std::to_string(size.h);
        setenv("GOW129_VIEWPORT",name.c_str(),1);
        progress.Restore(argv[1],123,42);
        for(auto tag:tags) assert(progress.Reuse(tag));
    }
    progress.Restore(argv[1],124,42);
    assert(progress.prior.empty());
    for (unsigned mode=0;mode<3;++mode) {
        std::set<Words> unique;
        for (auto size:sizes) {
            auto code=Gow2018::Decode(size.w,size.h,mode==1,mode==2);
            std::ofstream file(std::string(argv[1])+"/"+std::to_string(mode)+"-"+std::to_string(size.h)+".spv",std::ios::binary);
            file.write(reinterpret_cast<const char*>(code.data()),code.size()*4);
            assert(unique.insert(code).second);
        }
        assert(unique.size()==6);
    }
    Variants variants;
    variants.extra[5]={{1},{2},{3}};
    int attempts=0;
    assert(!variants.build(5,[&](const Words& w){++attempts;return w[0]!=2;}));
    assert(attempts==2);
    assert(variants.build(5,[&](const Words& w){++attempts;return true;}));
    assert(attempts==5);
}
''',text=True)
            subprocess.run([exe,tmp],check=True)
            import shutil
            if shutil.which('spirv-val'):
                for shader in Path(tmp).glob('*.spv'):
                    subprocess.run(['spirv-val','--target-env','vulkan1.1',shader],check=True)
