// SPDX-License-Identifier: GPL-2.0-or-later
// Local test only. Build after generate_cpu.py, with private kernels ignored by git.
#include "video_core/cpu_shaders/tlou_cpu.h"
#include "video_core/cpu_shaders/tlou_memory.h"
#include <cstdio>
#include <cassert>
using namespace VideoCore::TlouCpu;
using namespace Gcn;
struct Test {
    alignas(64) u8 data[262144]{};
    alignas(64) u32 table[4096]{};
    unsigned reads{},buffers{};
    static u8* fetch(void* ctx,u64 address,u64 bytes,bool table) {
        auto& t=*static_cast<Test*>(ctx);
        if (table && address>=0x200000 && address+bytes<=0x204000) {
            t.reads++;
            return reinterpret_cast<u8*>(t.table)+(address-0x200000);
        }
        if (!table && address==0x400000 && bytes<=sizeof(t.data)) {
            t.buffers++;
            return t.data;
        }
        return nullptr;
    }
};
int main() {
    for(auto h:{0x1ed090103b7d8946ULL,0x1ed09010707feedcULL,0x5db58f138989f8c7ULL,
                0x5db58f139a12474bULL,0x60e25e1183ee2788ULL,0x60e25e11d04cad4cULL}) {
        auto fn=Find(h);
        assert(fn && !Find(h^(1ull<<32)));
        for (auto n:{64u,128u,256u}) {
            Job j{}; j.threads={n,1,1}; j.users=6; j.lds_words=8192;
            assert(Run(fn,j));
            Test t{};
            j.user[0]=j.user[2]=j.user[4]=0x200000;
            j.access={&t,Test::fetch};
            assert(Run(fn,j) && t.reads);
            j.user[4]=0x900000;
            assert(!Run(fn,j));
            j.user[4]=0x200000;
            for (unsigned i=0;i<4096;i+=4) {
                t.table[i]=0x400000; t.table[i+1]=128u<<16; t.table[i+2]=256;
            }
            j.user[0]=0;
            bool ok=Run(fn,j);
            std::printf("%llx threads=%u reads=%u buffers=%u result=%d\n",h,n,t.reads,t.buffers,ok);
            assert(ok && t.buffers);
        }
    }
}
