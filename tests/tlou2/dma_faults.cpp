// SPDX-License-Identifier: GPL-2.0-or-later
#include "video_core/buffer_cache/tlou2_dma_fault.h"
#include <array>
#include <cassert>
#include <bit>
#include <cstdio>
#include <vector>
using namespace VideoCore::Tlou2Dma;
int main() {
    constexpr u64 page=16384, pages=GuestLimit/page,arena=1ull<<30;
    assert(ValidFaultPage(0,page,pages));
    assert(ValidFaultPage(GuestLimit-page,page,pages));
    assert(!ValidFaultPage(GuestLimit,page,pages));
    assert(!ValidFaultPage(1,page,pages));
    assert(!ValidFaultPage(GuestLimit-page,page,pages-1));
    assert(!ValidFaultPage(0,0,pages));
    assert((FullMappedPages(1,3*page-1,page)==Range{page,2*page}));
    assert(!FullMappedPages(1,page-1,page));
    assert(!FullMappedPages(page,GuestLimit+1,page));
    for(u64 i=0;i<10000;++i) {
        const u64 start=arena*(1+(i%10))-page*(1+i%128);
        const u64 end=start+page*(i%2048+1);
        auto pos=start;
        while(pos<end) {
            const auto next=FaultChunkEnd(pos,end,arena);
            assert(next>pos && next<=end && next-pos<=16ull*1024*1024);
            assert((next-1)/arena==pos/arena);
            pos=next;
        }
    }
    // Independent bitmap model of the shader's overflow boundary: R61
    // clears a whole word before claiming a slot, discarding unserved bits.
    std::vector<unsigned> bitmap(4096,~0u), old=bitmap;
    auto scan=[](auto& bits,bool preserve) {
        unsigned count=0,served=0;
        const unsigned width=preserve?16:1;
        for(unsigned start=0;start<bits.size();start+=width) {
            bool stop=false;
            for(unsigned i=start;i<std::min<unsigned>(start+width,bits.size()) && !stop;++i) {
                auto& entry=bits[i];
                auto word=entry;entry=0;
                while(word) {
                    if(++count>=1024) {if(preserve) entry|=word;stop=true;break;}
                    word&=word-1;++served;
                }
            }
        }
        return served;
    };
    const auto first=scan(old,false);
    assert(first==1023 && scan(old,false)==0);
    const unsigned all=bitmap.size()*32;
    unsigned served=0, rounds=0;
    while(served<all) {
        const auto n=scan(bitmap,true);
        assert(n>0 && n<=1023);
        served+=n;++rounds;
        assert(rounds<200);
    }
    for(auto word:bitmap)assert(word==0);
    assert(served==all);
    std::printf("R61 loses %u/%u queued faults; R62 retains all across %u scans; mapping and arena bounds OK\n",
                all-first,all,rounds);
}
