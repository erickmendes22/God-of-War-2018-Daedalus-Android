from pathlib import Path
import subprocess, tempfile
header = Path('../../gpu/shadps4/video_core/texture_cache/texture_cache.h').read_text()
start = header.index('bool ClearHtileSlice(')
fn = header[start:header.index('\n    }',start)+6].replace('it.value()', 'it->second')
mock = """
#include <cassert>
#include <map>
#include <cstdint>
using u32=uint32_t; using u64=uint64_t; using VAddr=u64;
enum class MetaType { HTile, Other };
struct Meta { MetaType type; u32 width,height,layers; };
std::map<VAddr,Meta> surface_metas;
unsigned calls;
bool TouchMeta(VAddr base, u32 z,bool clear) {
    assert(base==0x10000 && z==2 && clear);
    ++calls;
    return true;
}
"""
tests = """
int main(){
    auto& m=surface_metas[0x10000];
    m={MetaType::HTile,128,64,3};
    assert(ClearHtileSlice(0x10400,512,16,8));
    assert(!ClearHtileSlice(0x10600,512,16,8));
    assert(!ClearHtileSlice(0x10400,512,8,16));
    assert(!ClearHtileSlice(0x10400,256,16,8));
    assert(!ClearHtileSlice(0x10400,0,0,0));
    m.type=MetaType::Other;
    assert(!ClearHtileSlice(0x10400,512,16,8));
    assert(calls==1);
}
"""
with tempfile.TemporaryDirectory() as d:
    exe = d + '/test'
    subprocess.run(['c++','-std=c++20','-x','c++','-','-o',exe],
                   input=mock+fn+tests, text=True, check=True)
    subprocess.run([exe], check=True)
print('Transfer and HTile slice OK')
