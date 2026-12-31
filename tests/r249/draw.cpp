#include "stubs.h"
#include "before.h"
#include <fstream>
#include <iostream>
using namespace std;
struct Layout {vector<Binding61> defs; vector<W> writes; uint64_t joins{};};
struct Draw {Layout* l;uint64_t change;};
vk::Buffer buffers[64]{};
vk::Image images[64]{};
template<bool fast>
__attribute__((noinline)) double run(vector<Draw>& draws, uint64_t& checksum){
    Desc61 cache{};
    Scheduler scheduler;
    fill_n(buffers,64,vk::Buffer{});fill_n(images,64,vk::Image{});
    auto clock=[](){timespec t;clock_gettime(CLOCK_THREAD_CPUTIME_ID,&t);return t.tv_sec*1000.+t.tv_nsec*1e-6;};
    double start=clock();
    uint64_t sum=0;
    for(auto& d:draws){
        auto& l=*d.l;
        for(auto m=d.change;m;m&=m-1){
            int i=countr_zero(m);
            ++buffers[i].offset;++images[i].imageView;++images[i].sampler;
        }
        Desc61::Delta delta;
        bool ok=cache.begin(l.defs,true);
        ok &= fast ? Gow208::Scalars(cache,l.defs,l.writes,delta) :
                     Before::Scalars(cache,l.defs,l.writes,delta);
        assert(ok);
        sum=sum*257+delta.mask+delta.saved_words+cache.key[0];
        auto alloc=[&](size_t n,size_t a){return scheduler.AllocatePacket125(n,a);};
        auto src=span<const W>(l.writes);
        auto packet=fast ? Gow208::Pack<true>(src,delta.mask,alloc,l.joins)
                         : Before::Pack<true>(src,delta.mask,alloc,l.joins);
        sum+=packet.size();
        asm volatile(""::"r"(&cache),"r"(packet.data()):"memory");
    }
    double elapsed=clock()-start;
    checksum=sum;
    fill_n(buffers,64,vk::Buffer{});fill_n(images,64,vk::Image{});
    return elapsed;
}
int main(int argc,char**argv){
    assert(argc==3);
    ifstream in(argv[1]),frames(argv[2]);
    vector<Layout> layouts;
    unsigned n,x;
    while(in>>n){
        auto& l=layouts.emplace_back();
        for(unsigned i=0;i<n;i++){
            in>>x;
            unsigned t=x%256;
            l.defs.push_back({i,t,1,x/256});
            auto& w=l.writes.emplace_back();
            w.descriptorType=vk::DescriptorType(t);w.dstBinding=i;w.descriptorCount=1;
            if(t>=6)w.pBufferInfo=buffers+i;else w.pImageInfo=images+i;
        }
    }
    assert(!layouts.empty());
    for(auto& l:layouts)l.joins=Gow208::Joins(l.defs);
    // Differential check of every recovered layout, cold and warm.
    Desc61 a{},b{};
    for(auto& l:layouts)for(int j=0;j<3;j++){
        ++buffers[j].offset;++images[j].sampler;
        Desc61::Delta x,y;
        assert(a.begin(l.defs,true)&&b.begin(l.defs,true));
        assert(Before::Scalars(a,l.defs,l.writes,x)&&Gow208::Scalars(b,l.defs,l.writes,y));
        Scheduler sa,sb;
        auto src=span<const W>(l.writes);
        auto p=Before::Pack<true>(src,x.mask,[&](size_t n,size_t a){return sa.AllocatePacket125(n,a);},l.joins);
        auto q=Gow208::Pack<true>(src,y.mask,[&](size_t n,size_t a){return sb.AllocatePacket125(n,a);},l.joins);
        assert(p.size()==q.size());
        for(size_t i=0;i<p.size();i++){
            assert(p[i].dstBinding==q[i].dstBinding&&p[i].descriptorCount==q[i].descriptorCount);
            assert(p[i].descriptorType==q[i].descriptorType);
            auto bytes=p[i].descriptorCount*sizeof(vk::Buffer);
            if(p[i].pBufferInfo)assert(!memcmp(p[i].pBufferInfo,q[i].pBufferInfo,bytes));
            else assert(!memcmp(p[i].pImageInfo,q[i].pImageInfo,bytes));
        }
        assert(a.key==b.key&&a.old_layout==b.old_layout&&a.old_end==b.old_end);
        assert(x.mask==y.mask&&x.omitted==y.omitted&&x.saved_words==y.saved_words&&x.comparable==y.comparable);
    }
    unsigned nd;
    while(frames>>nd){
        mt19937_64 rng(249);
        vector<Draw> draws;
        for(int step:{1,4,16}){
            draws.clear();
            Layout* l=nullptr;
            for(unsigned i=0;i<nd*8;i++){
                if(i%step==0)l=&layouts[rng()%layouts.size()];
                draws.push_back({l,rng()>>(64-l->defs.size())});
            }
            for(int i=0;i<19;i++){
                uint64_t a,b;double x,y;
                if(i%2){x=run<false>(draws,a);y=run<true>(draws,b);}
                else {y=run<true>(draws,b);x=run<false>(draws,a);}
                assert(a==b);
                if(i>=2)cout<<nd<<' '<<step<<' '<<x/8<<' '<<y/8<<'\n';
            }
        }
    }
}
