// SPDX-License-Identifier: GPL-2.0-or-later
#include "video_core/cpu_shaders/tlou_memory.h"
#include <cassert>
#include <sys/mman.h>
#include <random>
#include <array>
using namespace VideoCore::TlouCpu;
int main() {
    using namespace Gcn;
    auto* p=static_cast<u8*>(mmap(nullptr,4096,PROT_READ|PROT_WRITE,
                                  MAP_32BIT|MAP_PRIVATE|MAP_ANONYMOUS,-1,0));
    assert(p!=MAP_FAILED);
    const auto address=reinterpret_cast<u64>(p);
    Memory m;
    m.prepare=[](void*,u64,u64,bool table){return !table;};
    assert(m.Add(address,256,false));
    assert(m.Add(address,256,true));
    assert(m.Add(address+128,256,false));
    assert(m.ranges.size()==1 && m.total==384);
    assert(m.Add(address+512,64,false));
    assert(!m.Add((1ull<<40)-4,8,false));
    assert(!m.Add(address+4096,1ull<<32,true));
    assert(!Memory::Resolve(&m,address+385,8,false));
    assert(Memory::Resolve(&m,address+252,8,true));
    auto* out=Memory::Resolve(&m,address,256,false);
    auto* in=Memory::Resolve(&m,address+512,64,false);
    assert(out && in && Memory::Resolve(&m,address+4,8,true)==out+4);
    auto* alias=Memory::Resolve(&m,address+128,256,false);
    assert(alias==out+128);
    out[0]=17; alias[172]=13;
    const auto accept=[](u64,u64){return true;};
    assert(!m.Commit(accept) && !p[0] && !p[300]);
    alias[172]=0;
    in[0]=99;
    assert(!m.Commit(accept) && !p[0] && !p[512]);
    in[0]=0;
    assert(!m.Commit([](u64,u64){return false;}) && !p[0]);
    unsigned invalidations=0;
    assert(m.Commit([&](u64 base,u64 bytes){
        assert(base==address && bytes==256);++invalidations;return true;
    }) && p[0]==17 && invalidations==1);
    assert(!m.Add(address+800,32,true));
    for (int reverse=0;reverse<2;++reverse) {
        Memory bridge;bridge.prepare=m.prepare;
        if(reverse) {
            assert(bridge.Add(address+1024,128,true));
            assert(bridge.Add(address+768,128,true));
        } else {
            assert(bridge.Add(address+768,128,true));
            assert(bridge.Add(address+1024,128,true));
        }
        assert(bridge.Add(address+832,256,false));
        assert(bridge.total==384 && bridge.ranges.size()==1);
        auto* ptr=Memory::Resolve(&bridge,address+768,384,false);
        assert(ptr && Memory::Resolve(&bridge,address+832,256,false)==ptr+64);
        ptr[0]=42;ptr[256]=33;ptr[128]=9;
        assert(!bridge.Commit(accept) && !p[768] && !p[1024]);
        ptr[128]=0;
        int n=0;
        assert(bridge.Commit([&](u64 base,u64 bytes){
            assert((base==address+768 || base==address+1024) && bytes==128);
            ++n;return true;
        }) && n==2 && p[768]==42 && p[1024]==33);
        p[768]=0;p[1024]=0;
    }
    Group group{};
    group.access={&m,Memory::Resolve};
    Wave w{};
    w.group=&group; w.SetS64(0,address|(16ull<<48)); w.s[2]=16;
    Sharp sharp(w,0);
    assert((sharp.At<true,false>(15,0,0,12,4)==out+252));
    assert((!sharp.At<true,false>(15,0,0,12,8)));
    assert((!sharp.At<true,true>(15,0xfffffff0,0,0,4)));
    assert(!group.is_lost);
    w.SetS64(0,address+3072);w.s[2]=4;
    Sharp invalid(w,0);
    assert(group.is_lost && !invalid.records);
    std::mt19937 rng(42);
    for (unsigned trial=0;trial<600;++trial) {
        std::array<bool,256> covered{},writable{};
        Memory random;random.prepare=m.prepare;
        std::memset(p,0,256);
        for(int i=0;i<32;++i) {
            const unsigned begin=rng()%256,len=1+rng()%(256-begin);
            const bool write=rng()&1;
            assert(random.Add(address+begin,len,write));
            for(unsigned j=begin;j<begin+len;++j) {
                covered[j]=true;
                writable[j]|=write;
            }
        }
        assert(random.total==std::count(covered.begin(),covered.end(),true));
        for(unsigned j=0;j<256;++j) {
            auto* b=Memory::Resolve(&random,address+j,1,false);
            assert(bool(b)==covered[j]);
            if(b && writable[j])*b=17;
        }
        assert(random.Commit([&](u64 begin,u64 bytes){
            for(u64 j=begin-address;j<begin-address+bytes;++j)
                assert(writable[j]);
            return true;
        }));
        for(unsigned j=0;j<256;++j)assert(p[j]==(writable[j]?17:0));
    }
    munmap(p,4096);
}
