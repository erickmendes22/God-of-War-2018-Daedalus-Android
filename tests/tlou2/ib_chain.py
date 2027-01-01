"""Execute both production CHAIN transitions, with a stale tail on every segment."""
from pathlib import Path
import subprocess, tempfile
s=(Path(__file__).resolve().parents[2]/'gpu/shadps4/video_core/amdgpu/liverpool.cpp').read_text()
a=s.index('                if (chain) {')
b=s.index('                auto task = ProcessGraphics({snapshot',a)
c=s.index('            if constexpr (is_indirect) {',s.index('TLOU2 short compute IB'))
d=s.index('            auto task = ProcessCompute<true>',c)
assert '(!chain && dcb_depth >= 32)' in s
program=r'''
#include <cassert>
#include <cstdio>
#include <span>
#include <memory>
#include <vector>
#include <cstdint>
using VAddr=uintptr_t;using u32=unsigned;
namespace Shader::Tlou2 {bool Enabled(){return true;}}
void gfx(){
    std::unique_ptr<u32[]> chain_words;
    struct TlouPublishedCommands {std::span<const u32> source;} published{};u32 data[2]{};
    uintptr_t base_addr{};
    std::span<const u32> dcb;
    for(unsigned n=1;n<=4097;++n){
        if(n>1)assert(dcb[0]==n-1 && base_addr==uintptr_t(dcb.data()));
        const bool chain=n<=4096;
        size_t words=2;
        auto snapshot=std::make_unique<u32[]>(words);
        snapshot[0]=n;
''' + s[a:b] + r'''
        assert(n==4097); return;
    }
    assert(false);
}
template<bool is_indirect>void asc(){
    u32 block[8]{};
    VAddr base_addr{};
    std::span<const u32> acb;
    size_t acb_size{};
    std::vector<int> indirect_patches;
    struct {bool chain;} packet;
    auto* indirect_buffer=&packet;
    for(unsigned n=1;n<=4097;++n){
        if(n>1)assert(acb[0]==n-1 && acb_size==16 && base_addr==uintptr_t(acb.data()) && indirect_patches.empty());
        auto* target=block+(n%2)*4;*target=n;
        size_t words=4;
        packet.chain=n<=4096;
        indirect_patches.push_back(1);
''' + s[c:d] + r'''
        assert(n==(is_indirect?4097:1)); return;
    }
    assert(false);
}
int main(){gfx();asc<false>();asc<true>();}
'''
with tempfile.TemporaryDirectory() as t:
    subprocess.run(['c++','-std=c++20','-fsanitize=undefined','-fno-sanitize-recover=all','-x','c++','-','-o',t+'/test'],input=program,text=True,check=True)
    subprocess.run([t+'/test'],check=True,timeout=8)
print('4096 gfx and 4096 indirect compute chain transitions, ring and CALL fallback OK')
