// SPDX-License-Identifier: GPL-2.0-or-later
#include <cassert>
#include <cstdio>
#include "video_core/renderer_vulkan/image_copy_plan.h"
#include "video_core/texture_cache/readback_queue.h"

int main() {
    using namespace Vulkan::ImageCopyPlan;
    unsigned cases = 0;
    for (bool av : {false,true}) for (bool bv : {false,true})
    for (unsigned x : {1,2,3,16,31,64}) for (unsigned y : {1,3,4,17,32,64})
    for (unsigned la = 1; la <= 12; ++la) for (unsigned lb = 1; lb <= 12; ++lb)
    for (unsigned bytes : {2,4}) {
        Shape a{2047,1024,av?x:1,av?1:x,la,av};
        Shape b{2048,1001,bv?y:1,bv?1:y,lb,bv};
        uint64_t end = 0;
        unsigned levels = 0;
        const auto size = Plan(a,b,bytes,[&](unsigned i, Region r) {
            assert(i == levels++ && r.offset % 16 == 0 && r.offset >= end && r.offset-end < 16);
            assert(r.width == std::max(1u,2047u>>i) && r.height == std::max(1u,1001u>>i));
            const auto slices = std::min(av?std::max(1u,x>>i):x,bv?std::max(1u,y>>i):y);
            assert(r.slices == slices && r.bytes == uint64_t(bytes)*r.width*r.height*slices);
            end = r.offset + r.bytes;
        });
        assert(size == end && levels == std::min(la,lb));
        ++cases;
    }
    const Shape invalid{UINT32_MAX,UINT32_MAX,1,4,1,false};
    assert(!Plan(invalid,invalid,4,[](auto,auto){assert(false);}));
    VideoCore::ReadbackQueue<unsigned> q;
    q.Push(0x2000,4,9,1);
    q.Push(0x2000,4,10,2);
    q.Push(0x4000,4,11,3);
    assert(q.LastValidTick()==11);
    q.Cancel(0x4000,4,[](auto&){});
    assert(q.LastValidTick()==10);
    unsigned published = 0;
    q.Retire([](auto tick){return tick<=10;},[&](auto& e){published=e.payload;});
    assert(published==2 && !q.LastValidTick() && q.Bytes()==4);
    q.Retire([](auto){return true;},[](auto& e){assert(!e.valid);});
    assert(!q.Bytes());
    std::printf("%u depth/array/volume layouts, overflow and fence cancellation OK\n",cases);
}
