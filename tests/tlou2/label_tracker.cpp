#include "video_core/amdgpu/tlou2_labels.h"
#include <cassert>
#include <cstdio>
#include <thread>

int main() {
    AmdGpu::TlouLabelTracker labels;
    alignas(8) uint64_t guest=1;
    const auto addr=reinterpret_cast<uintptr_t>(&guest);
    auto a=labels.Issue(addr,8,0,"eop");
    auto b=labels.Issue(addr+4,4,3,"release");
    assert(labels.Pending(addr));
    assert(labels.Pending(addr+4));
    assert(!labels.Pending(addr+8));
    assert(labels.Last(addr+4).token.sequence==b.sequence && !labels.Last(addr+4).completed);
    // First actual GPU retirement cannot unblock the second word yet.
    std::thread gpu([&] {
        __atomic_store_n(&guest,uint64_t{0},__ATOMIC_RELEASE);
        labels.Complete(a,0);
    });
    gpu.join();
    assert(!labels.Pending(addr) && labels.Pending(addr+4));
    assert(labels.Last(addr).completed && labels.Last(addr).value==0);
    __atomic_store_n(reinterpret_cast<uint32_t*>(&guest)+1,uint32_t{1},__ATOMIC_RELEASE);
    labels.Complete(b,1);
    assert(!labels.Pending(addr+4));
    assert(labels.Last(addr+4).token.sequence==b.sequence && labels.Last(addr+4).value==1);
    // Reusing a word after many unrelated writes must preserve pending state.
    auto c=labels.Issue(addr,4,0,"eos");
    for (unsigned i=0;i<8192;++i) labels.Write(addr+16,4,i,2,"write");
    assert(labels.Pending(addr) && !labels.Last(addr).token.sequence);
    labels.Complete(c,7);
    assert(!labels.Pending(addr) && labels.Last(addr).value==7);
    std::puts("CP pending labels: overlapping 32/64-bit fences, actual retirement, concurrent publication and history rollover OK");
}
