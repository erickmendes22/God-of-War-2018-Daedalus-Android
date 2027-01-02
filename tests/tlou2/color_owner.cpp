// SPDX-License-Identifier: GPL-2.0-or-later
#include "video_core/renderer_vulkan/tlou2_color_owner.h"
#include <cassert>
#include <fstream>
#include <cstdio>
using namespace Vulkan::TlouColor;
int main(int argc, char** argv) {
    constexpr auto light=0x5135f988a8172b41ULL, decal=0xd405dc96ULL;
    Owner o;
    for(unsigned id=0;id<64;++id){
        assert(!o.Attachment(id,decal,true));
        o.Storage(id,light);
        assert(!o.Attachment(id+1,decal,true));
        assert(o.Attachment(id,decal,true));
        assert(!o.Attachment(id,decal,true));
        o.Storage(id,light);
        assert(!o.Attachment(id,decal,false));
        assert(!o.Attachment(id,decal,true));
        o.Storage(id,light);
        o.Storage(id,123);
        assert(!o.Attachment(id,decal,true));
        o.Storage(id,light);
        assert(!o.Attachment(id,123,true));
        assert(!o.Attachment(id,decal,true));
    }
    // Optional private replay: pass consecutive lighting and decal grids.
    // Model the load on untouched pixels with a transparent clear value.
    for(int i=1;i<argc;i+=2){
        assert(i+1<argc);
        std::ifstream a(argv[i],std::ios::binary), b(argv[i+1],std::ios::binary);
        assert(a && b);
        o.Storage(77,light);
        const bool clear=o.Attachment(77,decal,true);
        unsigned same=0,nonzero=0,remaining=0;
        std::uint32_t x,y;
        while(a.read(reinterpret_cast<char*>(&x),4)){
            assert(b.read(reinterpret_cast<char*>(&y),4));
            same+=x==y;
            nonzero+=x==y && x;
            remaining+=x==y && (clear?0:y);
        }
        assert(b.peek()==EOF && same && !remaining);
        std::printf("same=%u stale_nonzero=%u modeled_after_clear=%u\n",same,nonzero,remaining);
    }
}
