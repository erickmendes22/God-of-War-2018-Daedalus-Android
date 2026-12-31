// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "../gpu/shim/gow241_topology.h"

static unsigned score241(const char *root, int cpu, const char *file) {
    char path[256];
    snprintf(path,sizeof(path),"%s/cpu%d/%s",root,cpu,file);
    FILE *in=fopen(path,"r");
    unsigned score=0;
    if (in) {
        if (fscanf(in,"%u",&score)!=1) score=0;
        fclose(in);
    }
    return score;
}

static void topology241(const char *root, long count, unsigned allowed) {
    unsigned capacity[32]={0}, freq[32]={0};
    unsetenv("GOW241_PLAN");
    if (count<3 || count>32) {
        unsetenv("GOW3_AFFINITY_PROFILE");
        return;
    }
    const unsigned all=~0u>>(32-count);
    int complete=1, clocks=1, uniform=1, flat_freq=1;
    for (int i=0;i<count;++i) {
        capacity[i]=score241(root,i,"cpu_capacity");
        freq[i]=score241(root,i,"cpufreq/cpuinfo_max_freq");
        if (!capacity[i]) complete=0;
        if (!freq[i]) clocks=0;
        if (freq[i]!=freq[0]) flat_freq=0;
        if (capacity[i]!=capacity[0]) uniform=0;
    }
    const char *source="capacity";
    const unsigned *scores=capacity;
    if ((!complete || uniform) && clocks && !flat_freq) {
        scores=freq;
        source="max_freq";
    } else if (!complete || uniform) {
        // No ranking available. Keep the previous fixed pair on octa-core
        // devices and leave scheduling to Android on unknown layouts.
        if (count!=8) {
            unsetenv("GOW3_AFFINITY_PROFILE");
            fprintf(stderr,"GOW241 scheduler default allowed=%x\n",allowed);
            return;
        }
        for (int i=0;i<count;++i) capacity[i]=1;
        source="fallback";
    }
    const Gow241Plan plan=gow241_choose(scores,all);
    char spec[32];
    snprintf(spec,sizeof(spec),"%x/%x/%x",plan.draw,plan.gpu,plan.pool);
    setenv("GOW241_PLAN",spec,1);
    fprintf(stderr,"GOW241 source=%s configured=%ld allowed=%x DrawRec=%x GpuComm=%x pool=%x scores=",
            source,count,allowed,plan.draw,plan.gpu,plan.pool);
    for (int i=0;i<count;++i) fprintf(stderr,"%s%u",i?",":"",scores[i]);
    fprintf(stderr,"\n");
}
