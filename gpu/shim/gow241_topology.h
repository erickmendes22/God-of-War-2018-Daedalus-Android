// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// One plan per launch. Use physical CPU IDs, never the GPU model or current
// (thermally throttled) clock. The kernel still intersects masks with cpusets.
typedef struct { unsigned draw, gpu, pool; } Gow241Plan;
static inline int gow241_best(const unsigned *scores, unsigned candidates) {
    int best=-1;
    for (int i=0;i<32;++i)
        if ((candidates & (1u<<i)) && (best<0 || scores[i]>=scores[best])) best=i;
    return best;
}

static inline Gow241Plan gow241_choose(const unsigned *scores, unsigned cpus) {
    Gow241Plan plan={0,0,0};
    if (__builtin_popcount(cpus)<3) return plan;
    for (int i=0;i<32;++i) if ((cpus & (1u<<i)) && !scores[i]) return plan;
    int prime=gow241_best(scores,cpus);
    plan.draw=1u<<prime;
    unsigned rest=cpus & ~plan.draw;
    int second=gow241_best(scores,rest);
    if (scores[second]==scores[prime]) {
        // Two top cores: reserve one for each submission thread.
        plan.gpu=1u<<second;
        plan.pool=rest & ~plan.gpu;
    } else {
        // A single prime is exclusive to DrawRec. Keep every intermediate
        // tier, including clusters with different maximum frequencies.
        unsigned lowest=scores[second];
        for (int i=0;i<32;++i)
            if ((rest & (1u<<i)) && scores[i]<lowest) lowest=scores[i];
        plan.pool=rest;
        for (int i=0;i<32;++i)
            if ((rest & (1u<<i)) && scores[i]>lowest) plan.gpu |= 1u<<i;
        if (!plan.gpu) plan.gpu=rest; // One uniform non-prime tier.
    }
    return plan;
}

static inline Gow241Plan gow241_read(void) {
    Gow241Plan plan={0,0,0};
    const char *s=getenv("GOW241_PLAN");
    if (s && sscanf(s,"%x/%x/%x",&plan.draw,&plan.gpu,&plan.pool)==3 &&
        __builtin_popcount(plan.draw)==1 && plan.gpu && plan.pool &&
        !(plan.draw & (plan.gpu|plan.pool)) &&
        (!(plan.pool & plan.gpu) || !(plan.gpu & ~plan.pool))) return plan;
    Gow241Plan legacy={128,64,63};
    return legacy;
}
