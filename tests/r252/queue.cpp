// SPDX-License-Identifier: GPL-2.0-or-later
#include <bits/stdc++.h>
#include <sched.h>
#if defined(__linux__)
#include <linux/futex.h>
#include <sys/syscall.h>
#endif
using namespace std;
using u64=uint64_t;using u32=uint32_t;using u8=uint8_t;
#define ASSERT assert
#if defined(__x86_64__)
#define COMMON_CPU_RELAX() __builtin_ia32_pause()
#else
#define COMMON_CPU_RELAX() atomic_signal_fence(memory_order_seq_cst)
#endif
static void pin(int n){
    cpu_set_t s;CPU_ZERO(&s);CPU_SET(n,&s);assert(!sched_setaffinity(0,sizeof s,&s));
}
static u64 cpu(){timespec t;clock_gettime(CLOCK_THREAD_CPUTIME_ID,&t);return t.tv_sec*1000000000ull+t.tv_nsec;}
namespace Common {
void SetCurrentThreadName(const char*){pin(1);}
u64 FencedRDTSC(){return chrono::duration_cast<chrono::nanoseconds>(chrono::steady_clock::now().time_since_epoch()).count();}
}
namespace Gow3Affinity {enum class Worker{DrawRec};void Apply(Worker){}}
namespace Gow3Threads {int Available(){return 8;}}
#include "pipe.inc"
struct Sink {
 u64 done=0;
 static void handle(void* context,const u8* bytes,u32 n) {
  auto& s=*static_cast<Sink*>(context);
  u64 data[2];memcpy(data,bytes,sizeof(data));assert(++s.done==data[0]);
  if(data[1])while(Common::FencedRDTSC()<data[1])COMMON_CPU_RELAX();
 }
};
int main(){
 setenv("GOW3_PIPE_SPIN_US","5",1);pin(0);
 Sink sink;
 Vulkan::DrawPipe pipe(Sink::handle,&sink);
 u64 seq=0;
 int window,count,us;
 while(cin>>window>>count>>us){
  for(int backlog:{1,48})for(int j=0;j<23;j++){
   double results[2]{};
   for(int mode:{j%2,1-j%2}){
    auto start=cpu();
    for(int k=0;k<count;k++){
     u64 deadline=Common::FencedRDTSC()+1000ull*us;
     for(int z=0;z<backlog;z++){
      u64 data[2]={++seq,z==0?deadline:0};
      memcpy(pipe.Begin(1024),data,sizeof(data));pipe.Commit(1024);
     }
     const unsigned budget=(k%2)?18:6;
     pipe.Drain(1,false,mode?pipe.ReleaseBudget252(budget):budget);
     assert(pipe.Idle() && sink.done==seq);
    }
    results[mode]=(cpu()-start)/1e6;
   }
   if(j>=2)cout<<window<<" "<<backlog<<" "<<results[0]<<" "<<results[1]<<endl;
  }
 }
}
