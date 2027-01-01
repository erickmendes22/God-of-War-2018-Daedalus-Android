"""Replay two consecutive CPU jobs publishing into the same snapshotted list."""
from pathlib import Path
import tempfile, subprocess
s=(Path(__file__).resolve().parents[2]/'gpu/shadps4/video_core/amdgpu/liverpool.cpp').read_text()
helper=s[s.index('struct TlouPublishedCommands'):s.index('struct TlouWaitProgress')]
assert 'owned && Shader::Tlou2::Enabled() ? original' in s
assert 'published = TlouPublishedCommands{{data, words}}' in s
assert 'if (!published.Fetch(dcb))' in s
code=r'''
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>
#include <span>
#include <unistd.h>
#include <sys/uio.h>
using u32=unsigned;
int runtime_memory_is_mapped(unsigned long p,size_t){return p>8192;}
union PM4Header {
    struct {u32 unused:30,type:2;};
    struct {u32 low:16,count:14,kind:2; u32 NumWords()const{return (count+1)&0x3fff;}} type3;
};
'''+helper+r'''
#include <memory>
void replay(){
    constexpr size_t words=601*7;
    std::vector<u32> live(words);
    for(unsigned i=0;i<=600;i++){
        u32 packet[]={0xc0053c00,0x13,0x2000,0,1,0xffffffff,10};
        std::memcpy(live.data()+7*i,packet,sizeof(packet));
    }
    auto* data=live.data();
    auto snapshot=std::make_unique<u32[]>(words);
    std::memcpy(snapshot.get(),data,words*sizeof(u32));
    std::vector<u32> before(snapshot.get(),snapshot.get()+words);
    TlouPublishedCommands published{live};
    unsigned stale=0,fresh=0;
    for(unsigned i=1;i<=600;i++){
        auto pos=7*i;
        live[pos+2]=0x2000+4*i;
        published.Publish();
        assert(published.Fetch(std::span<const u32>(snapshot.get()+pos,words-pos)));
        stale+=before[pos+2]!=live[pos+2];
        fresh+=snapshot[pos+2]==live[pos+2];
        assert(snapshot[pos+4]==1&&snapshot[pos+5]==0xffffffff);
    }
    assert(stale==600&&fresh==600);
}
int main(){
    replay();
    constexpr u32 wait=0xc0053c00, padding=0x80000000;
    std::vector<u32> live(520,padding);
    live[0]=wait;live[7]=wait;live[9]=111;
    auto frozen=live;
    TlouPublishedCommands stream{live};
    live[0]=padding;live[9]=222;
    auto at=[&](size_t n){return stream.Fetch(std::span<const u32>(frozen).subspan(n));};
    assert(at(0) && frozen[0]==wait);
    // Pre-R41 submit/IB snapshot would wait on 111 forever. Only 222 is signalled.
    assert(frozen[9]==111 && live[9]==222);
    stream.Publish();
    assert(at(7) && frozen[0]==wait && frozen[9]==222);
    live[14]=wait;live[16]=333;
    assert(frozen[14]==padding);
    stream.Publish();
    assert(at(14) && frozen[14]==wait && frozen[16]==333);
    live[147]=0xc1001000; live[404]=999;
    stream.Publish();
    for(size_t i=21;i<=147;i++) assert(at(i));
    assert(frozen[404]==999);
    live[519]=wait;
    stream.Publish();
    assert(!at(519));
    stream={};
    assert(at(519));
    assert(frozen[519]==wait);
    stream={std::span<const u32>(reinterpret_cast<const u32*>(4096),520)};
    stream.Publish();assert(!at(0));
}
'''
with tempfile.TemporaryDirectory() as d:
    subprocess.run(['c++','-std=c++20','-D__ANDROID__','-x','c++','-','-o',d+'/test'],input=code,text=True,check=True)
    subprocess.run([d+'/test'],check=True)
print('Late PM4 publication, refetch, long packet, truncation and unmapped page passed')
