#include "gpu/shadps4/video_core/renderer_vulkan/gow211_pacing.h"
#include "gpu/shim/gow3_graphics.h"
#include <cassert>
#include <cstdio>
#include <vector>
using namespace std::chrono_literals;
using namespace Vulkan;
// Deterministic replay of presentation deadlines only. No GPU timings.
static double simulate(unsigned factor, bool original) {
    using Ns=FrameBudget211::Ns;
    SmoothPresentation256 t;
    Ns now=1s, deadline{}, previous{};
    t.begin(now,33333333ns,factor,120,true);
    std::vector<long long> errors;
    for(int n=0;n<1800;++n) {
        const Ns elapsed=33333333ns+(n%2 ? 1800us : -1800us);
        now+=elapsed;
        t.begin(now,elapsed,factor,120,true);
        const auto before=FrameBudget211::fit(elapsed,factor,120);
        const auto count=original?before.count:t.phases;
        assert(t.origin>=now && t.origin<=now+3ms);
        for(unsigned j=0;j<count;++j) {
            const auto at=original?std::max(now,deadline):t.target();
            if(previous.count()) errors.push_back(std::chrono::abs(at-previous-33333333ns/factor).count());
            previous=at;
            deadline=at+before.interval;
            ++t.sent;
        }
    }
    std::sort(errors.begin(),errors.end());
    return errors[errors.size()*99/100]/1e6;
}
int main() {
    for(unsigned f=2; f<=4; ++f) {
        const auto a=simulate(f,true),b=simulate(f,false);
        std::printf("x%u P99 interval error %.4f -> %.4f ms\n",f,a,b);
        assert(b<a);
    }
    using Ns=FrameBudget211::Ns;
    for(int fps : {30,40,45,60,90,120}) {
        const unsigned hz=fps==40 || fps==120 ? 120 : fps==45 || fps==90 ? 90 : 60;
        for (unsigned rate : {0u,1u}) {
            if (rate && fps!=30 && fps<90) continue;
            int slots=0;
            for(unsigned tick=0;tick<hz*60;++tick)
                slots+=Gow3Graphics::PresentSlot256(tick,hz,fps,rate,false);
            assert(slots==fps*60);
        }
        assert(!Gow3Graphics::PresentSlot256(1,0,120,1,true));
        assert(!Gow3Graphics::PresentSlot256(1,120,120,2,true));
        assert(Gow3Graphics::ParseFpsLimit(fps)==fps);
        assert(Gow3Graphics::PresentLimit(fps, fps>60?120:60)==fps);
    }
    for(unsigned hz : {60u,90u,120u}) for(unsigned f=2; f<=4; ++f) {
        SmoothPresentation256 t;
        Ns now=1s;
        t.begin(now,0ns,f,hz,false);
        assert(t.phases==1 && t.step==0ns);
        t.begin(now,33333333ns,f,hz,true);
        auto expected=std::min(f,hz/30);
        unsigned originalDrops=0, filteredDrops=0;
        for(int i=0;i<1800;++i){
            auto elapsed=33333333ns+(i%2 ? 1800us : -1800us);
            now+=elapsed;
            t.begin(now,elapsed,f,hz,true);
            originalDrops+=FrameBudget211::fit(elapsed,f,hz).count!=expected;
            filteredDrops+=t.phases!=expected;
            assert(t.target()==now && t.step>=Ns(1000000000/hz));
            // Missed intermediate phases must not delay the real image.
            unsigned accepted=i%expected;
            for(unsigned j=0;j<accepted;++j) ++t.sent;
            assert(t.target()==now+accepted*t.step);
        }
        assert(filteredDrops==0);
        std::printf("%uHz x%u unsteady groups %u -> %u / 1800\n",hz,f,originalDrops,filteredDrops);
        t.begin(now,150ms,f,hz,true);
        assert(t.step==0ns && t.phases==1);
        t.begin(now,16666667ns,f,hz,true);
        assert(t.phases==std::min(f,hz/60));
        t.begin(now,33333333ns,f,hz,false);
        assert(t.phases==1);
    }
}
