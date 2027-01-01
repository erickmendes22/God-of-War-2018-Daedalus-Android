// SPDX-License-Identifier: GPL-2.0-or-later
// Wave layout and barrier scheduling adapted from Boboetto/TLOU2-ARM-Launcher a1903eef.
#pragma once
#include <array>
#include <memory>
#include "video_core/cpu_shaders/gcn_wave.h"
namespace Gcn {
inline thread_local std::vector<u64>* g_table_pages = nullptr;
}
#if __has_include("generated/kernels.inc")
#include "generated/kernels.inc"
#define TLOU_LOCAL_KERNELS
#endif

namespace VideoCore::TlouCpu {
using Kernel = void (*)(::Gcn::Wave&);
inline constexpr std::array<uint32_t,6> identities{
    0x8989f8c7u,0x83ee2788u,0xd04cad4cu,0x3b7d8946u,0x707feedcu,0x9a12474bu};
inline unsigned Slot(uint64_t hash) {
    return std::find(identities.begin(),identities.end(),uint32_t(hash))-identities.begin();
}
inline Kernel Find(uint64_t hash) {
#ifdef TLOU_LOCAL_KERNELS
    return ::Gcn::LookupLocal(hash);
#else
    (void)hash;
    return nullptr;
#endif
}
struct Job {
    ::Gcn::GuestAccess access{};
    std::array<uint32_t,16> user{};
    std::array<uint32_t,3> threads{};
    uint32_t users{}, group_axes{}, lds_words{};
};
inline bool Run(Kernel fn, const Job& job) {
    const auto [x,y,z]=job.threads;
    if (!fn || !x || !y || !z || x>256 || y>256 || z>256 || x*y*z>256 ||
        job.users>16 || job.lds_words>8192) return false;
    struct Scratch { ::Gcn::Group shared; ::Gcn::Wave wave[4]; };
    static thread_local auto scratch=std::make_unique<Scratch>();
    auto& group=scratch->shared;
    group.access=job.access;
    group.budget=131072;
    group.lds_dwords=job.lds_words;
    std::fill_n(group.lds,group.lds_dwords,0u);
    group.num_images=0;
    group.is_lost=false;
    const uint32_t threads=x*y*z, waves=(threads+63)/64;
    for (uint32_t i=0;i<waves;++i) {
        auto& w=scratch->wave[i];
        std::memset(&w,0,sizeof(w));
        w.group=&group;
        std::copy_n(job.user.begin(),job.users,w.s);
        for (unsigned lane=0;lane<64;lane++) {
            const unsigned t=i*64+lane;
            w.v[0][lane]=t%x;
            w.v[1][lane]=t/x%y;
            w.v[2][lane]=t/x/y;
        }
        const auto count=std::min(threads-i*64,64u);
        ::Gcn::SetExec(w,count==64 ? ~uint64_t(0) : (uint64_t(1)<<count)-1);
    }
#ifdef __aarch64__
    struct Restore {
        uint64_t saved;
        Restore() {
            asm volatile("mrs %0, fpcr" : "=r"(saved));
            asm volatile("msr fpcr, %0" :: "r"(saved | (uint64_t(1)<<24)) : "memory");
        }
        ~Restore() { asm volatile("msr fpcr, %0" :: "r"(saved) : "memory"); }
    } restore;
#endif
    for (unsigned pass=0;pass<65536;pass++) {
        bool done=true;
        for (uint32_t i=0;i<waves;++i) {
            auto& w=scratch->wave[i];
            if (!w.done) fn(w);
            if (group.is_lost || group.num_images) return false;
            done &= w.done;
        }
        if (done) return true;
    }
    return false;
}
}
