#include "gpu/shadps4/core/libraries/videoout/tlou2_flip.h"
#include <cassert>
#include <cstdio>
#include <deque>
#include <mutex>
#include <thread>
#include <condition_variable>
#include <cstring>
using namespace Libraries::VideoOut;

int main() {
    std::array<uint64_t,16> labels{};
    FlipOwnership<16> state;
    assert(!state.Acquire(labels,16));
    const auto first=state.Acquire(labels,0);
    state.Present(labels,0,first);
    const auto second=state.Acquire(labels,1);
    const auto third=state.Acquire(labels,0);
    // The old present thread used to clear slot 0 here, despite the new reservation.
    assert(!state.Present(labels,1,second));
    assert(labels[0]==1 && labels[1]==1);
    assert(state.Present(labels,0,third));
    assert(labels[0]==1 && labels[1]==0);
    const auto again=state.Acquire(labels,0);
    assert(!state.Present(labels,0,again) && labels[0]);
    assert(state.Present(labels,-1,0) && !labels[0]);
    const auto abandoned=state.Acquire(labels,2);
    state.Reset(labels,2);
    const auto renewed=state.Acquire(labels,2);
    state.Present(labels,2,abandoned);
    assert(!state.Present(labels,2,renewed) && labels[2]);
    assert(state.Present(labels,-1,0));
    for (unsigned n:{52,53,58}) {
        for(int64_t arg:std::array<int64_t,5>{0,-1,INT64_MIN,INT64_MAX,0x123456789abcdLL}){
            std::array<uint32_t,64> packet{};
            packet.fill(0xbac0);
            const auto token=FlipToken::Make(1,15,arg);
            packet[0]=0xc0001000u | ((n+4)<<16);
            std::memcpy(&packet[2], &token, sizeof token);
            FlipToken got;
            std::memcpy(&got,&packet[2],sizeof got);
            assert(got.slot==15 && got.handle==1 && got.tag==FlipToken::Tag && got.Argument()==arg);
            assert(((packet[0]>>16)&0x3fff)+2==5+1+n);
            for(unsigned i=6+n;i<64;i++)assert(packet[i]==0xbac0);
        }
    }
    struct Pending { FlipToken token; uint64_t ticket; };
    std::deque<Pending> queue;
    std::mutex m;
    std::condition_variable ready,space;
    constexpr int total=60000;
    std::thread consumer([&]{
        for(int i=0;i<total;i++){
            std::unique_lock lock(m);
            ready.wait(lock,[&]{return !queue.empty();});
            auto p=queue.front();
            queue.pop_front();
            assert(p.token.Argument()==i && p.token.slot==unsigned(i%3));
            state.Present(labels,p.token.slot,p.ticket);
            assert(labels[p.token.slot]==1);
            for(auto& pending:queue) assert(labels[pending.token.slot]==1);
            space.notify_one();
        }
    });
    for(int i=0;i<total;i++){
        std::unique_lock lock(m);
        space.wait(lock,[&]{return queue.size()<16;});
        queue.push_back({FlipToken::Make(1,i%3,i),state.Acquire(labels,i%3)});
        ready.notify_one();
    }
    consumer.join();
    assert(queue.empty() && state.Present(labels,-1,0));
    for(auto value:labels) assert(!value);
    puts("60000 FIFO flips, repeated slots, blank, re-registration and all packet lengths OK");
}
