"""Run both actual PM4 wait branches with a flip arriving after the initial poll."""
import subprocess,sys,tempfile
from pathlib import Path
src=Path(sys.argv[1])/'gpu/shadps4/video_core/amdgpu/liverpool.cpp'
s=src.read_text()
helper=s[s.index('struct TlouWaitProgress'):s.index('};\n\n#define YIELD(name)')+2]
base=r'''
#include "video_core/amdgpu/tlou2_labels.h"
using AmdGpu::tlou_labels;
#include <cassert>
#include <cstdio>
#include <chrono>
int rests=0;
namespace std::this_thread {
void sleep_for(std::chrono::microseconds d){assert(d.count()==50);++rests;}
}
#include <cstdint>
#include <span>
#include <sys/uio.h>
#include <unistd.h>
#define __ANDROID__ 1
bool tracked;
bool runtime_memory_is_mapped(uintptr_t, uint64_t){return tracked;}
using u64=uint64_t;
using VAddr=uintptr_t;
using u32=unsigned;
struct PM4CmdWaitRegMem {
    enum class MemSpace {Memory,Register};
    struct {MemSpace Value() const{return MemSpace::Memory;}} mem_space;
    unsigned ref=2,mask=~0u;
    struct {unsigned Value() const{return 3;}} function;
    struct {unsigned NumWords()const{return 6;}} type3;
    template<class T> T Address() const{return reinterpret_cast<T>(word);}
    u32 Reg()const{return 0;}
    u32* word{};
    bool TestValue(u32 v) const{return v==ref;}
};
namespace Vulkan { struct Rasterizer {
    int flushes=0,drains=0;
    bool DrawPipeIdle(){return drains!=0;}
    void DrainDrawPipe(unsigned){++drains;}
    int refreshes=0;
    Rasterizer& GetBufferCache(){return *this;}
    bool IsMapped(VAddr,size_t){return true;}
    bool IsRegionGpuModified(VAddr,size_t){return true;}
    bool owned=true; u32* publish=nullptr;
    bool HasGpuLabel(VAddr){return owned;}
    void WaitHostCopies(){}
    void WaitDeferredSignals(){}
    void ReadMemory(VAddr,size_t,bool,bool direct){assert(direct);++refreshes;if(publish)*publish=2;}
    void Flush(){++flushes;}
}; }
namespace Shader::Tlou2 {bool Enabled(){return true;}}
#define YIELD_GFX() pump()
#define YIELD_ASC(id) pump()
'''
with tempfile.TemporaryDirectory() as td:
    for part in s.split('case PM4ItOpcode::WaitRegMem: {')[1:]:
        block=part.split('// Generic WAIT_REG_MEM path.')[0]
        assert 'progress.Poll' in block and 'WaitVoLabel' not in block
        code=base+helper+'''
int main(){
 tracked=false;
 PM4CmdWaitRegMem invalid;
 invalid.word=reinterpret_cast<u32*>(0x70dcbb8);
 TlouWaitProgress probe;
 assert(!probe.Ready(invalid,{},false) && !probe.readable);
 tracked=true;
 {
    u32 stale=2;
    PM4CmdWaitRegMem stale_wait; stale_wait.word=&stale;
    TlouWaitProgress old;
    const auto first=tlou_labels.Issue(reinterpret_cast<VAddr>(&stale),4,1,"test");
    assert(!old.Ready(stale_wait,{},false) && old.pending_label);
    stale=0;tlou_labels.Complete(first,0);
    assert(!old.Ready(stale_wait,{},false));
    stale=2;assert(old.Ready(stale_wait,{},false));
    const auto second=tlou_labels.Issue(reinterpret_cast<VAddr>(&stale),4,1,"test");
    const auto third=tlou_labels.Issue(reinterpret_cast<VAddr>(&stale),4,2,"test");
    assert(!old.Ready(stale_wait,{},false));
    tlou_labels.Complete(second,2);
    assert(!old.Ready(stale_wait,{},false));
    tlou_labels.Complete(third,2);
    assert(old.Ready(stale_wait,{},false));
    u32 v=0;
    PM4CmdWaitRegMem w; w.word=&v;
    Vulkan::Rasterizer r;
    TlouWaitProgress progress;
    tracked=true;
    for(unsigned i=0;i<24576;i++) {
        assert(!progress.Ready(w,{},false));
        if (i==9000) ++TlouWaitProgress::producer_epoch;
        progress.Poll("compute",w,&r);
    }
    assert(r.flushes==2 && r.refreshes==2 && v==0);
    // The page can become GPU-owned after the first probe without another dispatch.
    for(unsigned i=24576;i<65536;i++) progress.Poll("compute",w,&r);
    assert(r.flushes==2 && r.refreshes==3 && v==0);
    v=2;assert(progress.Ready(w,{},false));
 }
 // Replay a late GPU owner on six waiting queues. Byte ownership,
 // not the page bit or elapsed time, must control visibility.
 for(bool producer: {false,true}) {
    u32 label=0;
    PM4CmdWaitRegMem w; w.word=&label;
    TlouWaitProgress waiters[6]{};
    Vulkan::Rasterizer r;
    r.owned=false;
    r.publish=&label;
    const int limit=producer ? 16384 : 65536;
    for(int i=0;i<limit;++i) {
        if(i==9000) {
            r.owned=true;
            if(producer) ++TlouWaitProgress::producer_epoch;
        }
        for(auto& q:waiters) {
            if(!q.Ready(w,{},false)) q.Poll("gfx",w,&r);
        }
        if(i+1<limit) assert(label==0 && r.refreshes==0);
    }
    assert(label==2 && r.refreshes==1);
    for(auto& q:waiters) assert(q.Ready(w,{},false));
 }
 for(bool mapping: {false,true})for(int mode: {0,1,2}) for(int delay: {0,1,2048,4160,8320}) {
    rests=0;tracked=mapping;
    const u32 count=6;
    u32 words[7]{};std::span<u32> dcb{words};
    u32 label=delay?1u:2u;
    struct {bool IsVoLabel(u64*){return !tracked;}} port;auto* vo_port=&port;
    int num_commands=mode==1,curr_qid=0;
    struct {bool only;bool Only(int)const{return only;}} ready_queues{mode!=2};
    PM4CmdWaitRegMem packet0;
    packet0.word=&label;
    auto header=&packet0;
    Vulkan::Rasterizer r; auto rasterizer=&r;
    int opcode=0, calls=0;
    struct {int n{};void Publish(){++n;}} published;
    struct {u32 reg_array[1];} regs{};
    auto pump=[&](){ assert(++calls<=delay); packet0.word=nullptr;packet0.ref=9; if(calls==delay)label=2; };
    do {'''+block+'''} while(false);
    assert(published.n=='''+('int(tracked)' if 'published.Publish()' in block else '0')+''');
    assert(rests==(mode==1 ? 0 : delay==8320 ? (mode==2 ? 3 : 67) : (!mode && delay==4160)?2:0));
    assert(r.refreshes==(mapping && delay==8320));
    assert(label==2 && calls==delay && r.flushes==(delay?1:0) && r.drains==1);
 }
}'''
        subprocess.run(['c++','-std=c++20','-I',str(src.parents[2]),'-x','c++','-','-o',td+'/wait'],input=code,text=True,check=True)
        subprocess.run([td+'/wait'],timeout=5,check=True)
print('Graphics and compute queue waits passed')
