// Linux host comparison. One page region under contention, real mprotect.
// Arguments: file with "calls pages" for each sampled slow frame, workers.
#include "common/spin_lock.h"
#include <sys/mman.h>
#include <sched.h>
#include <thread>
#include <barrier>
#include <vector>
#include <algorithm>
#include <cstdio>
#include <cassert>
#include <ctime>
#include <cstdlib>
#include <fstream>
#include <numeric>
#include <immintrin.h>
struct Before {
    std::atomic_flag flag=ATOMIC_FLAG_INIT;
    __attribute__((noinline)) void lock(){while(flag.test_and_set(std::memory_order_acquire)) _mm_pause();}
    __attribute__((noinline)) void unlock(){flag.clear(std::memory_order_release);}
};
double now(clockid_t id){
    timespec t;clock_gettime(id,&t);return t.tv_sec*1000.+t.tv_nsec/1e6;
}
struct Sample {int calls,pages;};
template<class Lock>
double run(const std::vector<Sample>& samples,int workers, char* mem, double& cpu){
    Lock lock;
    std::barrier start(workers+1),finish(workers+1);
    std::vector<std::thread> threads;
    int counter=0;
    for(int i=0;i<workers;i++)threads.emplace_back([&,i]{
        cpu_set_t set; CPU_ZERO(&set); CPU_SET(i,&set);
        sched_setaffinity(0,sizeof(set),&set);
        start.arrive_and_wait();
        for(auto [calls,pages]:samples){
            if(!calls)continue;
            for(int j=i;j<calls;j+=workers){
                int count=std::clamp(pages/calls+(j<pages%calls),1,1024);
                lock.lock();
                int rc=mprotect(mem,count*4096,PROT_READ|((counter++&1)?PROT_WRITE:0));
                assert(rc==0);
                lock.unlock();
            }
        }
        finish.arrive_and_wait();
    });
    double c=now(CLOCK_PROCESS_CPUTIME_ID),t=now(CLOCK_MONOTONIC);
    start.arrive_and_wait();
    finish.arrive_and_wait();
    t=now(CLOCK_MONOTONIC)-t;cpu=(now(CLOCK_PROCESS_CPUTIME_ID)-c)/samples.size();
    for(auto& th:threads)th.join();
    int expected=0;for(auto s:samples)expected+=s.calls;
    assert(counter==expected);
    return t/samples.size();
}
int main(int argc,char**argv){
    assert(argc==3);
    std::ifstream in(argv[1]);std::vector<Sample> samples;
    Sample x;while(in>>x.calls>>x.pages)samples.push_back(x);
    assert(!samples.empty());
    int workers=atoi(argv[2]);
    auto mem=(char*)mmap(nullptr,4194304,3,MAP_ANONYMOUS|MAP_PRIVATE,-1,0);
    assert(mem!=MAP_FAILED);
    for(int i=0;i<4194304;i+=4096)mem[i]=1;
    for(int j=0;j<18;j++){
        double a,b,c,d;
        if(j%2){a=run<Before>(samples,workers,mem,c);b=run<Common::SpinLock>(samples,workers,mem,d);}
        else {b=run<Common::SpinLock>(samples,workers,mem,d);a=run<Before>(samples,workers,mem,c);}
        if(j>=2)printf("%.6f %.6f %.6f %.6f\n",a,b,c,d);
    }
}
