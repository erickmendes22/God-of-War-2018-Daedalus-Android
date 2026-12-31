#include <bits/stdc++.h>
using namespace std;
using u64=uint64_t;
namespace Common {u64 AlignUp(u64 n,u64 a){return (n+a-1)/a*a;}}
constexpr u64 M=1<<20,WATCHES_RESERVE_CHUNK=256;
struct Scheduler {
    u64 tick=1,done=0,queries=0;
    u64 CurrentTick(){return tick;}
    bool IsFree(u64 t){++queries;return t<=done;}
    void Wait(u64 t){assert(t<tick);done=max(done,t);}
};
struct Watch {u64 tick,upper_bound;};
struct State {
    Scheduler &scheduler;
    u64 size_bytes=16*M,non_coherent_atom_size=256,offset=0,mapped_size=0,last_tick=0;
    vector<Watch> current_watches,previous_watches;
    size_t current_watch_cursor=0,wait_cursor=0;
    optional<size_t> invalidation_mark;
    u64 wait_bound=0;
    bool is_coherent=false;
    array<int,1> mapped_data{};
    explicit State(Scheduler& s):scheduler(s){}
};
#define METHODS using State::State; bool PrepareMap(u64,u64,bool); optional<u64> Reserve(u64,u64,bool); void AdvanceAndWatch(); void ReserveWatches(vector<Watch>&,size_t); bool WaitPendingOperations(u64,bool);
struct Before:State{METHODS};
struct After:State{METHODS};
#include "streams.inc"
template<class B> size_t replay(vector<u64> const& req,bool advance=false, u64* queries=nullptr){
    Scheduler s;
    deque<B> blocks;
    size_t current=0;
    struct Slice{u64 tick,begin,end;};
    vector<deque<Slice>> live;
    for(auto size:req){
        if(advance){++s.tick;s.done=s.tick>12?s.tick-12:0;}
        optional<u64> pos;
        for(size_t j=0;j<blocks.size();j++){
            auto i=(current+j)%blocks.size();
            pos=blocks[i].Reserve(size,256,false);
            if(pos){current=i;break;}
        }
        if(!pos){
            current=blocks.size();
            pos=blocks.emplace_back(s).Reserve(size,256,false);
            live.emplace_back();
        }
        assert(pos&&*pos%256==0&&*pos+size<=16*M);
        auto& pending=live[current];
        while(!pending.empty()&&pending.front().tick<=s.done)pending.pop_front();
        for(auto q:pending)assert(*pos+size<=q.begin||*pos>=q.end);
        pending.push_back({s.tick,*pos,*pos+blocks[current].mapped_size});
    }
    if(queries)*queries=s.queries;
    return blocks.size();
}
int main(){
    Scheduler check;
    After block(check);
    assert(block.Reserve(10*M,256,false)==0);
    assert(!block.Reserve(8*M,256,false));
    assert(block.Reserve(6*M,256,false)==10*M);
    ++check.tick;
    assert(!block.Reserve(M,256,false));
    assert(block.Reserve(M,256,true)==0 && check.done==1);
    assert(!block.Reserve(17*M,256,false));
    mt19937 rng(249);
    vector<u64> seq;
    for(int i=0;i<100000;i++)seq.push_back(1+rng()%(16*M));
    replay<After>(seq,true);
    for(int target:{63,12}){
        for(int mode:{0,1,2}){
            vector<int> results,queries;
            for(int seed=0;seed<100;seed++){
                vector<u64> req;
                mt19937 gen(seed);
                while(replay<Before>(req)<size_t(target)){
                    u64 n=mode==0?16*M:mode==1?(1+gen()%12)*M:(1u<<(gen()%8))*M/8;
                    req.push_back(n);
                }
                u64 q1,q2;
                replay<Before>(req,false,&q1);
                results.push_back(replay<After>(req,false,&q2)*16);
                assert(q2==0);
                queries.push_back(q1);
            }
            sort(results.begin(),results.end());sort(queries.begin(),queries.end());
            cout<<"target "<<target*16<<" mode "<<mode<<" p10 median p90 "<<results[10]<<' '<<results[50]<<' '<<results[90]<<" queries saved "<<queries[50]<<'\n';
        }
    }
}
