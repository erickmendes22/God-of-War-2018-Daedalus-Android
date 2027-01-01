"""Run the actual GNM packet writers and semaphore atomics with a mock submit queue."""
from pathlib import Path
import subprocess, tempfile
root = Path(__file__).resolve().parents[2] / 'gpu/shadps4'
gnm = (root/'core/libraries/gnmdriver/gnmdriver.cpp').read_text()
gpu = (root/'video_core/amdgpu/liverpool.cpp').read_text()
def body(src, token):
    start = src.index(token)
    return src[start:src.index('\n}',start)+2]
code = r"""
#include <atomic>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>
#include <array>
#include <vector>
#include <span>
#include <algorithm>
using u32=unsigned;using u64=unsigned long long;using s64=long long;using s32=int;
#define PS4_SYSV_ABI
constexpr int ORBIS_OK=0, ORBIS_GNM_ERROR_SUBMISSION_NOT_ENOUGH_RESOURCES=-2;
struct State {
    struct {u32 vgt_esgs_ring_size{}, vgt_gsvs_ring_size{};} regs;
    int submitted{},done{};
    void SubmitGfx(std::span<u32> data,std::span<u32>) {
        assert(data.size()==64 && data[0]==0xc03e1000u && data[1]==9);
        ++submitted;
    }
    void SubmitDone(){++done;}
} mock, *liverpool=&mock;
std::mutex m_submit_lock;
void WaitGpuIdle(){}
bool send_init_packet{};
unsigned frames_submitted{};
struct { void IncGnmFrameNum(){} } DebugState;
struct PM4CmdNop{enum PayloadType {PrepareFlip=9};};
int PatchFlipRequest(u32*,u32,u32,u32 index,u32,s64,void*){return index==7?-3:0;}
enum class PM4ItOpcode {DrawIndirectCountMulti=0x9c};
enum class PM4Predicate {PredDisable,PredEnable};
enum class PM4ShaderType {ShaderGraphics};
enum ShaderStages {Max=7};
constexpr unsigned indirect_sgpr_offsets[]={0,0,76,0,204,0,332};
bool sceKernelIsNeoMode(){return true;}
struct DrawIndirectArgs{unsigned data[4];};
template<unsigned N> u32* WriteTrailingNop(u32* p){*p=0xc0001000u|((N-1)<<16);return p+N+1;}
template<PM4ItOpcode op> u32* WriteHeader(u32* p,u32 n,PM4ShaderType,PM4Predicate pred){
 *p=0xc0000000u|((n-1)<<16)|(unsigned(op)<<8)|unsigned(pred);return p+1;
}
"""
for name in ('ComputeWaitSemaphore','SetGsRingSizes','DrawIndirectCountMulti',
             'RequestFlipAndSubmitDoneForWorkload','RequestFlipAndSubmitDone'):
    code += body(gnm, 's32 PS4_SYSV_ABI sceGnm'+name+'(')+'\n'
for name in ('static bool TryConsumeSemaphore(', 'static void SignalSemaphore('):
    code += body(gpu,name)+'\n'
code += r"""
int main(){
    u32 a[66];
    auto p=a+1;
    constexpr unsigned sentinel=0x18020000; // invalid type 0, 6148 words
    std::fill_n(a,66,sentinel);
    assert(sceGnmComputeWaitSemaphore(nullptr,10,0,0)==-1);
    for(unsigned n=0;n<32;++n) if(n!=10) {
        assert(sceGnmComputeWaitSemaphore(p,n,0,1)==-1);
        for(auto x:a) assert(x==sentinel);
    }
    for(unsigned i=0;i<65536;++i){
        std::fill_n(a,66,sentinel);
        u64 addr=(u64(i)<<32)|0xffabcde0;
        assert(!sceGnmComputeWaitSemaphore(p,10,addr,i));
        assert(a[0]==sentinel && a[11]==sentinel);
        assert(p[0]==0xc0021000 && !p[1] && !p[2] && !p[3]);
        assert(p[4]==0xc0013900 && p[5]==0xffabcde0 && p[6]==(0xe0000000u|i|((i&1)<<20)));
        assert(p[7]==0xc0011000 && !p[8] && !p[9]);
        unsigned at=0;
        for(unsigned size:{4,3,3}) {
            assert((p[at]>>30)==3 && ((p[at]>>16)&0x3fff)+2==size);
            at+=size;
        }
        assert(at==10);
    }
    u64 counter=0;
    assert(!TryConsumeSemaphore(&counter));
    SignalSemaphore(&counter,true);SignalSemaphore(&counter,true);
    assert(TryConsumeSemaphore(&counter) && !TryConsumeSemaphore(&counter));
    std::atomic<unsigned> consumed{};
    std::atomic<bool> done{};
    std::vector<std::thread> jobs;
    for(int i=0;i<4;i++)jobs.emplace_back([&]{
        while(!done || __atomic_load_n(&counter,__ATOMIC_ACQUIRE))
            if(TryConsumeSemaphore(&counter))++consumed;
    });
    for(int i=0;i<100000;i++) SignalSemaphore(&counter,false);
    done=true;
    for(auto& j:jobs)j.join();
    assert(consumed==100000 && !counter);
    assert(!sceGnmDrawIndirectCountMulti(p,16,12,123,0x1234567898ULL,2,3,4,1));
    assert(p[3]==0xc0089c01 && p[4]==12 && p[5]==79 && p[6]==80);
    assert(p[7]==0x40000000 && p[8]==123 && p[9]==0x34567898 && p[10]==0x12 && p[11]==16);
    assert(p[13]==0xc0011000 && p[16]==sentinel);
    assert(sceGnmDrawIndirectCountMulti(p,15,0,0,0,0,0,0,0)==-1);
    assert(sceGnmSetGsRingSizes(0x400001,0x800000)!=0);
    assert(!sceGnmSetGsRingSizes(0x400000,0x800000));
    assert(mock.regs.vgt_esgs_ring_size==0x4000 && mock.regs.vgt_gsvs_ring_size==0x8000);
    assert(sceGnmRequestFlipAndSubmitDone(p,255,1,2,0,0)==-2);
    assert(sceGnmRequestFlipAndSubmitDone(p,256,1,7,0,0)==-3);
    assert(!mock.submitted && !mock.done);
    assert(!sceGnmRequestFlipAndSubmitDone(p,256,1,2,0,0));
    assert(send_init_packet && mock.submitted==1 && mock.done==1 && frames_submitted==1);
    puts("GNM: 65536 packet encodings, 100000 signals, indirect count, rings and flip paths OK");
}
"""
with tempfile.TemporaryDirectory() as tmp:
    exe=tmp+'/test'
    subprocess.run(['c++','-x','c++','-std=c++20','-O2','-pthread','-o',exe,'-'],input=code,text=True,check=True)
    subprocess.run([exe],check=True,timeout=20)
