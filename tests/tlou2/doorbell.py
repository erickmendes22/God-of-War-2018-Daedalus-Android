"""Hold the graphics gate shut until the compute ring delivers its producer."""
from pathlib import Path
import subprocess,tempfile,sys
root=Path(__file__).resolve().parents[2]
file='gpu/shadps4/core/libraries/gnmdriver/gnmdriver.cpp'
g=(root/file).read_text() if len(sys.argv)==1 else subprocess.check_output(['git','show',sys.argv[1]+':'+file],cwd=root,text=True)
start=g.index('void PS4_SYSV_ABI sceGnmDingDong(')
end=g.index('    if (DebugState.DumpingCurrentFrame()',start)
body=g[start:end]+g[g.index('    liverpool->SubmitAsc(gnm_vqid, acb_span);',end):g.index('void PS4_SYSV_ABI sceGnmDingDongForWorkload',end)]
src=r'''
#include <mutex>
#include <future>
#include <span>
#include <cassert>
#include <vector>
#include <cstdio>
using u32=unsigned;
using namespace std::chrono_literals;
#define HLE_TRACE
#define LOG_DEBUG(...)
#define PS4_SYSV_ABI
std::mutex m_submit_lock,compute_submit_mutex;
std::promise<void> idle;
auto release=idle.get_future().share();
void WaitGpuIdle(){release.wait();}
struct {bool ShouldPauseInSubmit(){return false;} void PauseGuestThreads(){assert(false);}} DebugState;
u32 data[]={1,2,3,4,5,6,7,8};
u32 asc_next_offs_dw[1]={6};
struct Liverpool {
 static constexpr int NumComputeRings=1;
 struct Ring {u32* map_addr=data; u32 ring_size_dw=8;};
 struct Map { Ring q; bool is_allocated(u32 i){return !i;} Ring& operator[](u32 i){assert(!i);return q;}} asc_queues;
 std::vector<u32> packets;
 void SubmitAsc(u32 id,std::span<const u32> s){
   assert(id==1);packets.insert(packets.end(),s.begin(),s.end());
 }
} instance,*liverpool=&instance;
'''+body+r'''
int main(){
    auto f=std::async(std::launch::async,[]{sceGnmDingDong(1,3);});
    auto status=f.wait_for(400ms);
    if(status!=std::future_status::ready){
        puts("compute blocked behind graphics waiting for this exact compute release");
        idle.set_value();f.get();return 2;
    }
    f.get();
    assert((instance.packets==std::vector<u32>{7,8,1,2,3}));
    idle.set_value();
    sceGnmDingDong(1,3);
    assert(instance.packets.size()==5);
    puts("compute producer reaches blocked graphics across ring wrap, no duplicate");
}
'''
with tempfile.TemporaryDirectory() as td:
 exe=Path(td)/'test'
 subprocess.run(['c++','-std=c++20','-pthread','-x','c++','-','-o',exe],input=src,text=True,check=True)
 sys.exit(subprocess.run([exe],timeout=4).returncode)
