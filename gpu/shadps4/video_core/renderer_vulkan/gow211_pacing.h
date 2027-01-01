// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <chrono>

namespace Vulkan {
struct FrameBudget211 {
    using Ns = std::chrono::nanoseconds;
    unsigned count;
    Ns interval;

    // Allow 1/8 of a display period for jitter, but never present faster
    // than the selected panel or the 120 Hz ceiling.
    static FrameBudget211 fit(Ns elapsed, unsigned requested, unsigned hz) {
        hz=std::clamp(hz,60u,120u);
        const Ns period((1000000000LL+hz-1)/hz);
        if (elapsed<=Ns::zero() || elapsed>std::chrono::milliseconds(150))
            return {1,period};
        const unsigned count=std::clamp<unsigned>((elapsed+period/8)/period,1,requested);
        return {count,std::clamp(elapsed/count,period,Ns(20000000))};
    }
};


// One origin per pair of real images. Waits are offsets from that origin,
// never from wakeup time. Late wakeups cannot compound across the group.
struct SmoothPresentation256 {
    using Ns = FrameBudget211::Ns;
    Ns average{}, origin{}, step{}, credit{};
    unsigned sent{}, phases{1};
    void begin(Ns now, Ns elapsed, unsigned factor, unsigned hz, bool valid) {
        // Keep phase between full groups too. An early input can wait
        // at most 3 ms. A partial group or a discontinuity restarts now.
        const Ns next = target();
        const bool complete = sent == phases && phases > 1;
        origin = now;
        phases = 1;
        sent = 0;
        if (!valid || elapsed < Ns(1000000) || elapsed > Ns(100000000)) {
            average = step = credit = Ns::zero();
            return;
        }
        const bool changed = !average.count() || elapsed > average*2 || elapsed*2 < average;
        if (changed) {
            average = elapsed;
            credit = Ns::zero();
        } else {
            average += (elapsed - average)/10;
        }
        // Preserve fractional panel slots between real frames. At 68 FPS on
        // 120 Hz, 1.76 slots/pair means some pairs receive one and some two,
        // not one on every pair. Never carry work dropped by a busy queue.
        hz = std::clamp(hz, 60u, 120u);
        factor = std::clamp(factor, 1u, 4u);
        const Ns period((1000000000LL + hz - 1) / hz);
        const Ns entitlement = std::clamp(average, period, period * factor);
        const Ns available = entitlement + credit;
        phases = std::clamp<unsigned>(available / period, 1u, factor);
        credit = available - period * phases;
        step = std::clamp(average / phases, period, Ns(20000000));
        if (complete && !changed && phases > 1)
            origin = std::clamp(next, now, now + Ns(3000000));
    }
    Ns target() const { return origin + step * sent; }
};
}
