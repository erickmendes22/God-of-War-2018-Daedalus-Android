// SPDX-License-Identifier: GPL-2.0-or-later
#include <cassert>
#include "video_core/renderer_vulkan/tlou2_transfer.h"
using namespace Vulkan::TlouTransfer;
struct Buffer { uint64_t base_address; uint32_t num_records; bool valid; };
int main() {
    static_assert(Multi(0x62739333ae681990ULL) && Multi(0xd2f219cdae681990ULL));
    static_assert(Zero(0x627393333052a2f2ULL) && !Zero(0x3052a2f2ULL));
    static_assert(!Multi(0x12739333ae681990ULL));
    Table<Buffer> t{};
    std::array<Range,8> out{};
    auto plan = [&](unsigned groups=1) {
        return Plan(t,groups,[](Buffer b){return b.valid;},
                    [](auto a, auto n){return a+n<=0x30000;},out);
    };
    for (unsigned i=0;i<8;i++) {
        t.src[i]={0x10000+512*i,128,true};
        t.dst[i]={0x20000+512*i,128,true};
        t.words[i]=100;
        t.count=i+1;
        assert(plan() && out[i].size==256 && out[i].copied==256);
        assert(plan(2) && out[i].size==400 && out[i].copied==400);
    }
    t.count=9;
    assert(!plan());
    t.count=8;
    assert(!plan(0) && !plan(65536));
    t.dst[7].num_records=24;
    t.src[7].num_records=5;
    assert(plan() && out[7].size==96 && out[7].copied==20);
    t.src[7]={};
    assert(plan() && !out[7].copied && out[7].size==96);
    t.dst[1].base_address=0x30000;
    assert(!plan());
    t.dst[1].base_address=t.src[1].base_address+4;
    assert(!plan());
    t.dst[1].base_address-=4;
    assert(plan());
    t.src[1].valid=false;
    assert(!plan());
    assert(!ValidRange(1,4) && !ValidRange(0,4) && !ValidRange((1ULL<<40)-4,8));
}
