"""Exercise the actual queue code with a deterministic mock graphics consumer."""
import pathlib, subprocess, tempfile
root=pathlib.Path(__file__).resolve().parents[2]/'gpu/shadps4'
h=(root/'video_core/amdgpu/liverpool.h').read_text()
c=(root/'video_core/amdgpu/liverpool.cpp').read_text()
g=(root/'core/libraries/gnmdriver/gnmdriver.cpp').read_text()
e=(root/'core/libraries/kernel/equeue.cpp').read_text()
def between(s,a,b):
 i=s.index(a)
 return s[i:s.index(b,i)]
door=between(g,'void PS4_SYSV_ABI sceGnmDingDong(', 'void PS4_SYSV_ABI sceGnmDingDongForWorkload')
assert 'WaitGpuIdle()' not in door and 'compute_submit_mutex' in door
source=r'''
#include <cassert>
#include <condition_variable>
#include <vector>
#include <cstring>
#include <cstdio>
#include <atomic>
#include <future>
#include <map>
#include <queue>
#include <span>
using namespace std::chrono_literals;
using u32=unsigned;using u64=unsigned long long;
namespace TlouProgress { std::atomic<u64> retired{}; }
struct Queue {
    struct {int ccb_buffer_offset,dcb_buffer_offset;} mapped_queues[1];
    int GfxQueueId=0;
    std::mutex submit_mutex;
    std::condition_variable submit_cv, boundary_cv;
    std::atomic<bool> submit_done{};
    std::atomic<u32> num_commands{},num_submits{};
    bool work_retired=false;
    u64 gfx_submitted{}, gfx_finished{};
    std::queue<std::pair<u64,u64>> frame_ends;
    bool wait_free_submit{};
    u64 issued_boundary{},completed_boundary{},blocked_until{};
    bool IsGpuIdle(){return !num_submits && work_retired;}
'''+between(h,'    void SetWaitFreeSubmit(', '    void WaitGpuIdle()')+'''
    u64 begin(){
        do {
'''+between(c,'        u64 boundary{};', '            if (Gow3Stats::enabled && ++submits127')+'''
        }
        return boundary;
        }while(false);
        return 0;
    }
    void end(u64 boundary){
'''+between(c,'        {\n            std::scoped_lock lk{submit_mutex};\n            if (boundary)', '        Platform::IrqC::Instance()->Signal(Platform::InterruptId::GpuIdle)')+'''
    }
};
struct PM4Header {
    struct H { u32 raw; unsigned NumWords() const{return 1+((raw>>16)&16383);} };
    union { H type3; struct {u32 pad:30,type:2;}; };
};
struct Ring {
    std::vector<u32> tmp_packet;
    u32 tmp_dwords{},read=0,*read_addr=&read,ring_size_dw=65536;
    std::vector<u32> seen;
    template<bool is_indirect=false> void feed(std::span<const u32> acb){
        auto& queue=*this;
        while(!acb.empty()){
'''+between(c,'        auto* header = reinterpret_cast<const PM4Header*>(acb.data());','        if (header->type == 2) {')+'''
        seen.push_back(header->type==2?1:header->type3.NumWords()+1);
        if(header->type!=2)assert(reinterpret_cast<const u32*>(header)[seen.back()-1]==42);
        acb=acb.subspan(next_dw_off);
        if(!is_indirect)read=(read+next_dw_off)%ring_size_dw;
        }
    }
};
using OrbisKernelUseconds=u32;
struct OrbisKernelEvent {int data;};
struct Events{
 std::mutex m_mutex;
 std::condition_variable m_cond;
 struct Timer {OrbisKernelEvent event;std::chrono::steady_clock::time_point added;std::chrono::nanoseconds interval;};
 std::map<int,Timer> m_small_timers;
 bool available=false;
 int GetTriggeredEvents(OrbisKernelEvent* ev,int){
    if(!available)return 0;
    ev->data=7;available=false;return 1;
 }
'''+between(e,'int EqueueInternal::WaitForEvents','bool EqueueInternal::TriggerEvent').replace('EqueueInternal::','')+'''
};
#define PS4_SYSV_ABI
#define HLE_TRACE
#define LOG_DEBUG(...)
constexpr int ORBIS_OK=0;
using s32=int;
namespace Shader::Tlou2 { bool Enabled(){return true;} }
Queue *liverpool=nullptr;
std::mutex m_submit_lock;
bool send_init_packet=false;
int frames_submitted=0;
struct {void IncGnmFrameNum(){}} DebugState;
'''+''.join(between(g, start, '\n}')+'\n}\n' for start in (
    'static void WaitGpuIdle() {',
    'int PS4_SYSV_ABI Func_4774D83BB4DDBF9A() {',
    'int PS4_SYSV_ABI Func_BADE7B4C199140DD() {',
    's32 PS4_SYSV_ABI sceGnmSubmitDone() {',
    'int PS4_SYSV_ABI sceGnmAreSubmitsAllowed() {',
)).replace('LOG_TRACE(Lib_GnmDriver, "called");','')+'''
int main(){
    {
        Queue f;
        f.SetWaitFreeSubmit(true);
        f.num_submits=3;
        f.gfx_submitted=1; f.SubmitDone();
        f.gfx_submitted=2; f.SubmitDone();
        assert(!f.TakeReadyFrame());
        f.gfx_finished=1;
        assert(f.TakeReadyFrame()==1 && f.submit_done && !f.TakeReadyFrame());
        f.gfx_finished=2;
        assert(f.TakeReadyFrame()==2 && !f.submit_done && !f.IsGpuIdle());
        f.SubmitDone();f.SubmitDone();
        assert(f.TakeReadyFrame()==4 && !f.submit_done);
        f.SetWaitFreeSubmit(false);f.SubmitDone();
        assert(!f.TakeReadyFrame() && !f.SubmitsAllowed());
        f.num_submits=0;f.end(f.begin());
        assert(f.completed_boundary==5 && f.SubmitsAllowed());
    }
    {
        Queue r; liverpool=&r;
        r.num_submits=1;
        assert(Func_4774D83BB4DDBF9A()==0);
        assert(sceGnmSubmitDone()==0);
        assert(sceGnmAreSubmitsAllowed() && !r.IsGpuIdle() && r.begin()==0);
        std::atomic<unsigned> label{0};
        auto producer=std::async(std::launch::async,[&]{std::scoped_lock lk{m_submit_lock};WaitGpuIdle();label=1;});
        assert(producer.wait_for(2s)==std::future_status::ready && label==1);
        assert(Func_BADE7B4C199140DD()==0);
        assert(sceGnmSubmitDone()==0);
        assert(!sceGnmAreSubmitsAllowed());
        assert(Func_4774D83BB4DDBF9A()==0);
        assert(!sceGnmAreSubmitsAllowed());
        r.num_submits=0;
        r.end(r.begin());
        assert(sceGnmAreSubmitsAllowed() && r.completed_boundary==2);
    }
    Queue q;
    q.num_submits=1;q.SubmitDone();assert(q.begin()==0);
    q.num_submits=0;auto first=q.begin();assert(first==1);
    q.SubmitDone();q.end(first);assert(!q.SubmitsAllowed());
    auto wait=std::async(std::launch::async,[&]{q.WaitSubmitBoundary();});
    assert(wait.wait_for(10ms)==std::future_status::timeout);
    q.end(q.begin());assert(wait.wait_for(2s)==std::future_status::ready);
    for(int i=0;i<50000;i++){
        q.work_retired=false;q.SubmitDone();assert(!q.SubmitsAllowed());
        auto n=q.begin();q.end(n-1);assert(!q.SubmitsAllowed());
        q.end(n);assert(q.SubmitsAllowed());
    }
    for(u32 size: {3u,12u,1025u,16385u}){
        std::vector<u32> words(size);words[0]=0xc0000000|((size-2)<<16);words.back()=42;
        Ring r;
        for(auto& v:words)r.feed({&v,1});
        assert(r.read==size&&r.seen.size()==1&&r.seen[0]==size&&!r.tmp_dwords);
        const u32 pad=0xbfffffff;r.feed({&pad,1});assert(r.read==size+1);
        r.feed({words.data(),1});r.feed<true>(words);r.feed({words.data()+1,size-1});
        assert(r.read==2*size+1&&r.seen.size()==4);
    }
    Events eq;OrbisKernelEvent ev{};u32 poll=0;
    eq.m_small_timers[0]={{11},std::chrono::steady_clock::now(),5s};
    auto f=std::async(std::launch::async,[&]{return eq.WaitForEvents(&ev,1,nullptr);});
    {std::lock_guard l(eq.m_mutex);eq.available=true;}
    eq.m_cond.notify_one();
    assert(f.wait_for(1s)==std::future_status::ready && f.get()==1 && ev.data==7);
    assert(!eq.WaitForEvents(&ev,1,&poll));
    eq.m_small_timers.clear();
    auto timer=std::async(std::launch::async,[&]{return eq.WaitForEvents(&ev,1,nullptr);});
    std::this_thread::sleep_for(10ms);
    {std::lock_guard l(eq.m_mutex);eq.m_small_timers[1]={{22},std::chrono::steady_clock::now(),2ms};}
    eq.m_cond.notify_all();assert(timer.wait_for(1s)==std::future_status::ready&&timer.get()==1&&ev.data==22);
    puts("50000 batch boundaries, late completion, split ring up to 16385 words, IRQ and timer wake OK");
}
'''
with tempfile.TemporaryDirectory() as td:
 exe=pathlib.Path(td)/'test'
 subprocess.run(['c++','-x','c++','-','-std=c++20','-O1','-pthread','-fsanitize=undefined','-fno-sanitize-recover=all','-o',exe],input=source,text=True,check=True)
 subprocess.run([exe],timeout=10,check=True)
