// SPDX-License-Identifier: GPL-2.0-or-later
#include "video_core/cpu_shaders/tlou_cpu.h"
#include <cassert>
using namespace VideoCore::TlouCpu;
static unsigned calls=0;
void share(Gcn::Wave& w) {
    ++calls;
    const auto n=w.v[0][0]/64;
    if (w.pc==0) {
        assert(w.s[0]==42 && !w.s[1]);
        assert(w.S64(Gcn::ExecLo)==(n==2 ? 3u : ~uint64_t(0)));
        w.group->lds[n]=n+3;
        w.pc=1;
        return;
    }
    assert(w.group->lds[0]+w.group->lds[1]+w.group->lds[2]==12);
    w.done=true;
}
int main(){
    Job j{};
    j.users=1;
    j.threads={130,1,1};
    j.lds_words=3;
    j.user[0]=42;
    assert(Run(share,j) && calls==6);
    assert(!Run(nullptr,j));
    assert(!Run([](auto& w){w.group->is_lost=true;},j));
    assert(!Run([](auto& w){w.group->num_images=1;},j));
    assert(!Run([](auto&){},j));
    assert(Slot(0x60e25e1183ee2788ULL)==1 && Slot(0)==6);
#ifdef TLOU_LOCAL_KERNELS
    assert(!Find(0x60e25e1183ee2788ULL));
    assert(Run(Find(0x000000018989f8c7ULL),j));
#endif
    j.threads={257,1,1};
    assert(!Run(share,j));
    j.threads={64,0,1};
    assert(!Run(share,j));
}
