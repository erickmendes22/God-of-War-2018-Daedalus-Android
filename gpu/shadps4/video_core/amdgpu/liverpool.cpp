// SPDX-FileCopyrightText: Copyright 2024-2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "video_core/tlou2_progress.h"
#include "video_core/amdgpu/tlou2_labels.h"
#ifdef __ANDROID__
#include <sched.h>
#include <cstdio>
#endif
#include <chrono>
#ifdef __ANDROID__
#include <sys/uio.h>
#include <unistd.h>
extern "C" int runtime_memory_is_mapped(uintptr_t, uint64_t);
#endif
#include "shader_recompiler/tlou2_gpu.h"
#include "video_core/gow_graphics_log.h"
#include <pthread.h>
#ifndef _WIN32
#include <sys/resource.h>
#endif
#include <time.h>
#include "gow3_copy.h"
#include "gow3_toggles.h"
#include <cstdio>
#include <boost/preprocessor/stringize.hpp>

#include "common/assert.h"
#include "common/debug.h"
#include "common/polyfill_thread.h"
#include "common/thread.h"
#include "core/debug_state.h"
#include "core/emulator_settings.h"
#include "core/libraries/kernel/process.h"
#include "core/libraries/videoout/driver.h"
#include "core/memory.h"
#include "core/platform.h"
#include "video_core/amdgpu/liverpool.h"
#include "gow3_write_log.h"
#include "video_core/amdgpu/pm4_cmds.h"
#include "video_core/renderdoc.h"
#include "video_core/renderer_vulkan/vk_rasterizer.h"
#include "video_core/renderer_vulkan/gow3_affinity.h"

namespace AmdGpu {

static const char* dcb_task_name{"DCB_TASK"};
static const char* ccb_task_name{"CCB_TASK"};

#define MAX_NAMES 56
static_assert(Liverpool::NumComputeRings <= MAX_NAMES);

#define NAME_NUM(z, n, name) BOOST_PP_STRINGIZE(name) BOOST_PP_STRINGIZE(n),
#define NAME_ARRAY(name, num) {BOOST_PP_REPEAT(num, NAME_NUM, name)}

static const char* acb_task_name[] = NAME_ARRAY(ACB_TASK, MAX_NAMES);

static bool TryConsumeSemaphore(u64* counter) {
    u64 value = __atomic_load_n(counter, __ATOMIC_ACQUIRE);
    return value && __atomic_compare_exchange_n(counter, &value, value - 1, false,
                                                __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}

static void SignalSemaphore(u64* counter, bool write) {
    if (write)
        __atomic_store_n(counter, u64{1}, __ATOMIC_RELEASE);
    else
        __atomic_fetch_add(counter, u64{1}, __ATOMIC_RELEASE);
}

// A stalled queue must submit the open tick once and return to ProcessCommands.
// CPU jobs may publish the next PM4 packets only when they release a label.
// Keep the current packet immutable across coroutine yields. Invalidate the
// prefetched tail on every successful memory wait, including immediate hits.
struct TlouPublishedCommands {
    std::span<const u32> source;
    size_t end{};
    bool active{};
    void Publish() {
        active = !source.empty();
        end = 0;
    }
    bool Fetch(std::span<const u32> tail) {
        if (!active || tail.empty()) return true;
        if (tail.size() > source.size()) return false;
        const auto pos = source.size() - tail.size();
        // Only owned (writable) snapshots are paired with a source.
        auto* dst = const_cast<u32*>(tail.data());
        auto copy = [&](size_t n) {
            auto* src = source.data() + pos;
            const size_t bytes = n * sizeof(u32);
            const u32 old = *dst;
#ifdef __ANDROID__
            // A stale mapping must not turn into a host access violation.
            iovec local{dst, bytes}, remote{const_cast<u32*>(src), bytes};
            auto got = process_vm_readv(getpid(), &local, 1, &remote, 1, 0);
            if (got < 0 || size_t(got) != bytes) {
                if (!runtime_memory_is_mapped(reinterpret_cast<uintptr_t>(src), bytes))
                    return false;
                std::memcpy(dst, src, bytes);
            }
#else
            std::memcpy(dst, src, bytes);
#endif
            end = pos + n;
            static thread_local unsigned changed{};
            if (old != *dst && ++changed <= 8)
                std::fprintf(stderr, "TLOU2 PM4 republished offset=%zu old=%#x new=%#x\n", pos, old, *dst);
            return true;
        };
        if (pos >= end && !copy(std::min<size_t>(128, tail.size()))) return false;
        const auto* h = reinterpret_cast<const PM4Header*>(dst);
        if (h->type == 2) return true;
        if (h->type != 3) return false;
        const auto words = h->type3.NumWords() + 1u;
        if (words > tail.size()) return false;
        if (pos + words <= end) return true;
        const u32 first = *dst;
        return copy(words) && first == *dst;
    }
};

struct TlouWaitProgress {
    // Only the command processor writes this sequence. Another queue may
    // record the producer *after* the first wait has flushed its open tick.
    static inline thread_local u64 producer_epoch{};
    u64 observed{};
    u32 value{};
    bool readable{};
    bool video_label{};
    bool refreshed{};
    bool pending_label{};
    bool Ready(const PM4CmdWaitRegMem& packet, std::span<const u32> regs, bool video) {
        video_label = video;
        pending_label = false;
        if (packet.mem_space.Value() == PM4CmdWaitRegMem::MemSpace::Register) {
            readable = packet.Reg() < regs.size();
            if (readable) value = regs[packet.Reg()];
        } else {
            auto* address = packet.Address<u32*>();
            // A previous frame's matching value is not evidence that an
            // already-issued fence to this word has finished.
            pending_label = tlou_labels.Pending(reinterpret_cast<uintptr_t>(address));
            if (pending_label) {
                readable = false;
                return false;
            }
#ifdef __ANDROID__
            // The 40-bit GPU address check alone does not establish a host mapping.
            // Host video labels can live outside the guest VMA registry.
            if (!video && !runtime_memory_is_mapped(reinterpret_cast<uintptr_t>(address), sizeof(value))) {
                iovec local{&value, sizeof(value)}, remote{address, sizeof(value)};
                readable = process_vm_readv(getpid(), &local, 1, &remote, 1, 0) == sizeof(value);
            } else
#endif
            {
                value = __atomic_load_n(address, __ATOMIC_ACQUIRE);
                readable = true;
            }
        }
        return readable && packet.TestValue(value);
    }
    unsigned polls{};
    std::chrono::steady_clock::time_point start{};
    unsigned reports{}, refresh_count{};
    void Poll(const char* queue, const PM4CmdWaitRegMem& packet, Vulkan::Rasterizer* r) {
        if (polls++ == 0) {
            start=std::chrono::steady_clock::now();
            observed = producer_epoch;
            if (r && packet.mem_space.Value()==PM4CmdWaitRegMem::MemSpace::Memory)
                r->Flush();
        } else if ((polls & 8191u) == 0 && r && readable && !video_label && !pending_label &&
                   (polls == 8192 || observed != producer_epoch || !(polls & 65535u)) &&
                   packet.mem_space.Value() == PM4CmdWaitRegMem::MemSpace::Memory) {
            if (observed != producer_epoch) {
                observed = producer_epoch;
                r->Flush();
            }
            // A WAIT is a consumer too. A mapped CPU word may still be stale
            // when its producer is a shader rather than a CP fence.
            const auto addr = packet.Address<VAddr>();
            auto& cache = r->GetBufferCache();
            if (r->IsMapped(addr, sizeof(u32)) && cache.IsRegionGpuModified(addr, sizeof(u32)) &&
                cache.HasGpuLabel(addr)) {
                r->WaitHostCopies();
                r->WaitDeferredSignals();
                cache.ReadMemory(addr, sizeof(u32), false, true);
                refreshed = true;
                ++refresh_count;
            }
        }
        if ((polls & 1023u)==0 && reports<4 &&
            std::chrono::steady_clock::now()-start >= std::chrono::milliseconds(500u << (reports*2))) {
            ++reports;
            std::fprintf(stderr,"TLOU2 WAIT_REG_MEM queue=%s addr=%#llx ref=%#x mask=%#x polls=%u memory=%d value=%#x function=%u readable=%d gpu_refresh=%d video=%d reads=%u report=%u\n",
                         queue,(unsigned long long)packet.Address<VAddr>(),packet.ref,packet.mask,polls,
                         packet.mem_space.Value()==PM4CmdWaitRegMem::MemSpace::Memory,
                         value, unsigned(packet.function.Value()), int(readable), int(refreshed), int(video_label),refresh_count,reports);
            if (packet.mem_space.Value()==PM4CmdWaitRegMem::MemSpace::Memory) {
                const auto last=tlou_labels.Last(packet.Address<VAddr>());
                std::fprintf(stderr,"TLOU2 label history queue=%s addr=%#llx pending=%d last=%llu source=%s producer_queue=%u completed=%d last_value=%#llx bytes=%u\n",
                    queue,(unsigned long long)packet.Address<VAddr>(),int(pending_label),
                    (unsigned long long)last.token.sequence,last.token.source?last.token.source:"none",
                    last.token.queue,int(last.completed),(unsigned long long)last.value,last.token.bytes);
            }
        }
    }
};

#define YIELD(name)                                                                                \
    FIBER_EXIT;                                                                                    \
    co_yield {};                                                                                   \
    FIBER_ENTER(name);

#define YIELD_CE() YIELD(ccb_task_name)
#define YIELD_GFX() YIELD(dcb_task_name)
#define YIELD_ASC(id) YIELD(acb_task_name[id])

#define RESUME(task, name)                                                                         \
    FIBER_EXIT;                                                                                    \
    task.handle.resume();                                                                          \
    FIBER_ENTER(name);

#define RESUME_CE(task) RESUME(task, ccb_task_name)
#define RESUME_GFX(task) RESUME(task, dcb_task_name)
#define RESUME_ASC(task, id) RESUME(task, acb_task_name[id])

std::array<u8, 48_KB> Liverpool::ConstantEngine::constants_heap;

static std::span<const u32> NextPacket(std::span<const u32> span, size_t offset) {
    if (offset > span.size()) {
        LOG_ERROR(
            Lib_GnmDriver,
            ": packet length exceeds remaining submission size. Packet dword count={}, remaining "
            "submission dwords={}",
            offset, span.size());
        // Return empty subspan so check for next packet bails out
        return {};
    }

    return span.subspan(offset);
}

static bool ShouldSkipCondExec(const PM4CmdCondExec& packet) {
    if (packet.command.Value() != 0) {
        LOG_WARNING(Render, "IT_COND_EXEC used a reserved command");
    }
    const VAddr address = packet.Address();
    auto* memory = Core::Memory::Instance();
    if (address != 0 && memory->IsValidGpuMapping(address, sizeof(u32))) {
        return *reinterpret_cast<const u32*>(address) == 0;
    }
    LOG_WARNING(Render, "IT_COND_EXEC: invalid BOOL32 address {:#x}", address);
    return false;
}

void Liverpool::RestorePredicatedIndexBase() {
    if (!saved_index_base) {
        return;
    }
    regs.index_base_address.base_addr_lo = saved_index_base->first;
    regs.index_base_address.base_addr_hi = saved_index_base->second;
    saved_index_base.reset();
}

Liverpool::Liverpool() : guest_markers_enabled{EmulatorSettings.IsVkGuestMarkersEnabled()} {
    num_counter_pairs = Libraries::Kernel::sceKernelIsNeoMode() ? 16 : 8;
    process_thread = std::jthread{std::bind_front(&Liverpool::Process, this)};
}

Liverpool::~Liverpool() {
    process_thread.request_stop();
    process_thread.join();
}

void Liverpool::ProcessCommands() {
    // Check inside the loop. A command arriving between two separate
    // queue checks must not touch the caches while draws are in flight.
    while (num_commands) {
        if (rasterizer && !rasterizer->DrawPipeIdle()) {
            rasterizer->DrainDrawPipe(Vulkan::DrawPipe::ReasonCommands);
        }
        Common::UniqueFunction<void> callback{};
        {
            std::scoped_lock lk{submit_mutex};
            callback = std::move(command_queue.front());
            command_queue.pop();
            --num_commands;
        }
        TlouProgress::stage = "callback";
        callback();
    }
}

void Liverpool::Process(std::stop_token stoken) {
    Common::SetCurrentThreadName("shadPS4:GpuCommandProcessor");
#ifdef __ANDROID__
    const int affinity_profile = Gow3Affinity::SelectedProfile();
    // Profile 0 preserves the R77 policy. Diagnostic profiles use exact worker masks below.
    const auto* fast=std::getenv("TLOU2_FAST_COMMAND");
    if (!affinity_profile && fast && fast[0]=='1' && !fast[1] && Shader::Tlou2::Enabled()) {
        // NX809J's two performance CPUs. Intersect with Android's current cpuset.
        cpu_set_t allowed{}, target{};
        if (!sched_getaffinity(0,sizeof(allowed),&allowed)) {
            for (int i : {6,7}) if (CPU_ISSET(i,&allowed)) CPU_SET(i,&target);
            if (CPU_ISSET(6,&target) || CPU_ISSET(7,&target)) {
                const int rc=sched_setaffinity(0,sizeof(target),&target);
                std::fprintf(stderr,"TLOU2 command affinity cpu6=%d cpu7=%d applied=%d\n",
                    int(CPU_ISSET(6,&target)),int(CPU_ISSET(7,&target)),int(rc==0));
            }
        }
    } else if (affinity_profile == 0) {
    // Leave a unique fastest CPU available to the main thread. Preserve the
    // system mask when topology is hidden, uniform, or only one CPU is allowed.
    cpu_set_t allowed;
    if (sched_getaffinity(0, sizeof(allowed), &allowed) == 0) {
        int best = -1, peak = 0, ties = 0, count = 0;
        for (int i = 0; i < CPU_SETSIZE; ++i) {
            if (!CPU_ISSET(i, &allowed)) continue;
            char path[100];
            std::snprintf(path,sizeof(path),"/sys/devices/system/cpu/cpu%d/cpu_capacity",i);
            FILE* file = std::fopen(path,"r");
            int capacity = 0;
            if (file) {
                if (std::fscanf(file,"%d",&capacity) != 1) capacity = 0;
                std::fclose(file);
            }
            if (capacity <= 0) { count = 0; break; }
            ++count;
            if (capacity > peak) { peak = capacity; ties = 1; best = i; }
            else if (capacity == peak) ++ties;
        }
        if (count > 1 && ties == 1 && best >= 0) {
            CPU_CLR(best,&allowed);
            if (sched_setaffinity(0,sizeof(allowed),&allowed) == 0)
                std::printf("GOW2018: GPU command processor avoids CPU %d\n",best);
        }
    }
    }
    Gow3Affinity::Apply(Gow3Affinity::Worker::GpuComm);
#endif
#ifndef _WIN32
    if (clockid_t clock; pthread_getcpuclockid(pthread_self(), &clock) == 0) {
        Gow3Stats::gpu_thread_clock.store(static_cast<int>(clock));
    }
#else
    Gow3Stats::gpu_thread_id.store(GetCurrentThreadId());
#endif
    gpu_id = std::this_thread::get_id();
#if defined(__linux__) || defined(_WIN32)
    gpu_tid = gettid();
#endif

    std::array<Task::Handle, NumTotalQueues> active{};
    u64 resumes127{}, fronts127{}, queues127{};
    u32 submits127{};
    while (!stoken.stop_requested()) {
        {
            const auto idle_start = std::chrono::steady_clock::now();
            TlouProgress::stage = "idle";
            std::unique_lock lk{submit_mutex};
            Common::CondvarWait(submit_cv, lk, stoken,
                                [this] { return num_commands || num_submits || submit_done; });
            Gow3Stats::gpu_idle_ns.fetch_add(
                std::chrono::duration_cast<std::chrono::nanoseconds>(
                    std::chrono::steady_clock::now() - idle_start).count(),
                std::memory_order_relaxed);
        }
        if (stoken.stop_requested()) {
            break;
        }

        VideoCore::StartCapture();

        curr_qid = -1;

        while (num_submits || num_commands) {
            ProcessCommands();

            // As in TLOU2-ARM-Launcher a1903eef, service frame maintenance
            // even if asynchronous compute keeps the consumer busy.
            if (submit_done) {
                if (const u64 frame = TakeReadyFrame()) {
                    TlouProgress::stage = "frame";
                    VideoCore::EndCapture();
                    if (rasterizer) {
                        rasterizer->OnSubmit();
                        rasterizer->Flush();
                    }
                    TlouProgress::retired = frame;
                }
            }

            const int next = ready_queues.Next(curr_qid);
            if (next < 0) continue;
            curr_qid = next;
            auto& queue = mapped_queues[curr_qid];
            // Only this consumer can remove the front. A yield keeps the
            // handle alive and producers can only append behind it.
            ++resumes127;
            queues127 |= u64{1} << next;
            auto& task = active[curr_qid];
            if (!task) {
                ++fronts127;
                std::scoped_lock lock{queue.m_access};
                task = queue.submits.front();
            }
            TlouProgress::stage = curr_qid ? "compute" : "gfx";
            task.resume();

            if (task.done()) {
                task.destroy();
                task = {};
                std::scoped_lock lock{queue.m_access};
                queue.submits.pop();
                if (queue.submits.empty()) ready_queues.Retire(curr_qid);

                if (curr_qid == GfxQueueId) ++gfx_finished;
                CompleteSubmit134();
            }
        }

        u64 boundary{};
        if (submit_done) {
            {
                std::scoped_lock lk{submit_mutex};
                // A producer can publish work after the loop's last empty check.
                if (num_submits || num_commands) continue;
                boundary = issued_boundary;
                while (!frame_ends.empty()) frame_ends.pop();
                submit_done = false;
            }
            if (Gow3Stats::enabled && ++submits127 == 300) {
                std::fprintf(stderr, "GOW127 GpuComm batches=300 resumes=%llu first=%llu "
                             "reused=%llu queues=0x%llx\n",
                             static_cast<unsigned long long>(resumes127),
                             static_cast<unsigned long long>(fronts127),
                             static_cast<unsigned long long>(resumes127 - fronts127),
                             static_cast<unsigned long long>(queues127));
                submits127 = 0;
                resumes127 = fronts127 = queues127 = 0;
            }
            TlouProgress::stage = "flush";
            VideoCore::EndCapture();
            if (rasterizer) {
                rasterizer->OnSubmit();
                rasterizer->Flush();
            }
        }

        // gow3: the guest takes GPU idle (sceGnmSubmitDone) as its work being done and frees
        // the objects that hold its fence labels. The labels must be written before: the draw
        // recording thread and the fences it deferred to the Vulkan recording thread
        // (RecorderFences). Else a late fence write lands in freed memory (a corrupted guest
        // heap free list after minutes of play).
        // The same holds when sceGnmSubmitDone finds the GPU idle and does not block at all:
        // decoded (num_submits 0) is not done until then (work_retired).
        if (rasterizer) {
            TlouProgress::stage = "signals";
            rasterizer->DrainDrawPipe(Vulkan::DrawPipe::ReasonSubmissionEnd);
            rasterizer->WaitDeferredSignals();
        }
        {
            std::scoped_lock lk{submit_mutex};
            if (boundary) {
                completed_boundary = boundary;
                TlouProgress::retired = boundary;
                boundary_cv.notify_all();
            }
            if (num_submits == 0) {
                work_retired = true;
            }
        }
        Platform::IrqC::Instance()->Signal(Platform::InterruptId::GpuIdle);
    }
}

namespace {
/// gow3: packets the GPU command thread handles while the draw recording thread may still
/// work on earlier draws (register state, draws it hands over, nested buffers). Every other
/// packet first waits for that thread to run dry (Rasterizer::DrainDrawPipe).
bool PipelinedOpcode(PM4ItOpcode opcode) {
    switch (opcode) {
    case PM4ItOpcode::Nop:
    case PM4ItOpcode::ContextControl:
    case PM4ItOpcode::ClearState:
    case PM4ItOpcode::SetConfigReg:
    case PM4ItOpcode::SetContextReg:
    case PM4ItOpcode::SetShReg:
    case PM4ItOpcode::SetUconfigReg:
    case PM4ItOpcode::IndexType:
    case PM4ItOpcode::NumInstances:
    case PM4ItOpcode::IndexBase:
    case PM4ItOpcode::IndexBufferSize:
    case PM4ItOpcode::SetBase:
    case PM4ItOpcode::DrawIndex2:
    case PM4ItOpcode::DrawIndexOffset2:
    case PM4ItOpcode::DrawIndexAuto:
    case PM4ItOpcode::IndirectBuffer:
    case PM4ItOpcode::AcquireMem:
    case PM4ItOpcode::PfpSyncMe:
    case PM4ItOpcode::IncrementDeCounter:
    case PM4ItOpcode::WaitOnCeCounter:
    case PM4ItOpcode::EventWrite:     // occlusion results only, no rasterizer state
    case PM4ItOpcode::EventWriteEop:  // runs in order on the recording thread (RunInOrder)
    case PM4ItOpcode::EventWriteEos:
    case PM4ItOpcode::WaitRegMem:     // waits for the recording thread only while unmet
    case PM4ItOpcode::DispatchDirect: // handed over like draws (PipelinedDispatch)
    case PM4ItOpcode::DrawIndirect:   // likewise (PipelinedIndirectDraws; else drains itself)
    case PM4ItOpcode::DrawIndirectMulti:
    case PM4ItOpcode::DrawIndexIndirect:
    case PM4ItOpcode::DrawIndexIndirectMulti:
    case PM4ItOpcode::DrawIndirectCountMulti:
    case PM4ItOpcode::DrawIndexIndirectCountMulti:
    case PM4ItOpcode::DispatchIndirect:
    case PM4ItOpcode::WriteData:     // run in order on the recording thread (RunInOrder)
    case PM4ItOpcode::DmaData:
    case PM4ItOpcode::SetPredication: // not implemented (ignored): nothing to wait for. God of
                                      // War III sets it around most draws; draining for it was
                                      // ~60% of the GPU thread's time (15-30k drains/s).
        return true;
    default:
        return false;
    }
}
} // namespace

namespace {
unsigned FenceBytes(DataSelect select) {
    switch (select) {
    case DataSelect::Data32Low: return 4;
    case DataSelect::Data64:
    case DataSelect::GpuClock64:
    case DataSelect::PerfCounter: return 8;
    default: return 0;
    }
}

TlouLabelTracker::Token BeginLabel(Vulkan::Rasterizer& rasterizer,VAddr address,
                                  unsigned bytes,unsigned queue,const char* source) {
    if (!address || !bytes) return {};
    // Download a prior GPU owner of the actual fence word before an
    // alias-backed CPU store can publish a newer value. Leave unrelated
    // page/texture contents alone.
    auto& cache=rasterizer.GetBufferCache();
    if (rasterizer.IsMapped(address,bytes) && cache.IsRegionGpuModified(address,bytes) &&
        (cache.HasGpuLabel(address) || (bytes==8 && cache.HasGpuLabel(address+4)))) {
        rasterizer.WaitHostCopies();
        cache.ReadMemory(address,bytes,true,true);
        static unsigned overlaps{};
        if (++overlaps<=16)
            std::fprintf(stderr,"TLOU2 label prior owner addr=%#llx bytes=%u source=%s\n",
                (unsigned long long)address,bytes,source);
    }
    return tlou_labels.Issue(address,bytes,queue,source);
}

void SignalEop(const PM4CmdEventWriteEop& eop,TlouLabelTracker::Token token={}) {
    eop.SignalFence(
        [token](void* address, u64 data, u32 num_bytes) {
            auto* memory = Core::Memory::Instance();
            Gow3WriteLog::Note(reinterpret_cast<u64>(address), &data, num_bytes, Gow3WriteLog::Fence);
            if (!memory->TryWriteBacking(address, &data, num_bytes)) {
                memcpy(address, &data, num_bytes);
            }
            tlou_labels.Complete(token,data);
        },
        [] { Platform::IrqC::Instance()->Signal(Platform::InterruptId::GfxEop); });
}

// gow3: end-of-pipe/-shader events run in order with the draws (Rasterizer::RunInOrder: on
// the draw recording thread when the draw pipeline is in use).
void RunEventWriteEop(Vulkan::Rasterizer& rasterizer, const u8* data) {
    const auto eop = *reinterpret_cast<const PM4CmdEventWriteEop*>(data);
    rasterizer.ProcessDownloadImages();
    if (Shader::Tlou2::OrderedFences()) {
        const auto token=BeginLabel(rasterizer,reinterpret_cast<VAddr>(eop.Address<u32>()),
                                    FenceBytes(eop.data_sel.Value()),0,"eop");
        rasterizer.SignalAfterGpu([eop,token] { SignalEop(eop,token); });
        return;
    }
    // Guest memory copies on the copy threads precede the fence the guest sees.
    // GOW3_ASYNC_FENCES=1 writes it once they are done instead of waiting for them; measured
    // slower (79 vs 83 FPS): the guest waits on these fences, and later fences stall it more
    // than the wait costs.
    static const bool async_fences = [] {
        const char* env = std::getenv("GOW3_ASYNC_FENCES");
        return env && env[0] == '1';
    }();
    if (async_fences && !Gow3Toggle::Disabled(Gow3Toggle::AsyncFences)) {
        Gow3Copy::AfterCopies([eop] { SignalEop(eop); });
    } else if (Vulkan::DrawPipe::OnStageB() && !Gow3Toggle::Disabled(Gow3Toggle::RecorderFences)) {
        // The draw recording thread does not wait: the Vulkan recording thread signals the
        // fence after the copies queued before it.
        rasterizer.SignalAfterHostCopies([eop] { SignalEop(eop); });
    } else {
        // Labels are written in order: not before the ones deferred to the recording thread.
        rasterizer.WaitHostCopies();
        rasterizer.WaitDeferredSignals();
        SignalEop(eop);
    }
}

// gow3: IT_SET_PREDICATION and the pixel-pipe ZPASS statistics drive the PredicationManager,
// which records Vulkan commands. Those must be produced on the draw pipe's recording thread
// (the only producer of scheduler commands), so the handlers are posted as in-order tasks.
void RunSetPredication(Vulkan::Rasterizer& rasterizer, const u8* data) {
    const auto* set_pred = reinterpret_cast<const PM4CmdSetPredication*>(data);
    auto& predication = rasterizer.GetPredication();
    const auto pred_op = set_pred->pred_op.Value();
    const bool draw_visible = set_pred->draw_visible.Value() != 0;
    const bool combine = set_pred->continue_predication.Value() != 0;
    switch (pred_op) {
    case PredicationOp::Clear:
        predication.Disable();
        break;
    case PredicationOp::Zpass:
        predication.EnableFromZpass(set_pred->Address(), draw_visible, combine);
        break;
    case PredicationOp::Bool64:
    case PredicationOp::Bool32:
        predication.EnableFromBool(set_pred->Address(), pred_op == PredicationOp::Bool64,
                                   draw_visible, combine);
        break;
    default:
        // PRIMCOUNT and unknown ops fail open so draws are never wrongly hidden.
        LOG_WARNING(Render, "Unimplemented IT_SET_PREDICATION op {} addr={:#x}",
                    static_cast<u32>(pred_op), set_pred->Address());
        predication.Disable();
        break;
    }
}

void RunPixelPipeStat(Vulkan::Rasterizer& rasterizer, const u8* data) {
    const auto* event = reinterpret_cast<const PM4CmdEventWrite*>(data);
    auto& predication = rasterizer.GetPredication();
    if (event->event_type.Value() == EventType::PixelPipeStatReset) {
        predication.ResetZpassCounting();
    } else if (event->event_type.Value() == EventType::PixelPipeStatControl) {
        predication.ControlZpassCounting();
    } else {
        predication.DumpZpassCounters(event->Address<VAddr>());
    }
}

void RunDmaData(Vulkan::Rasterizer& rasterizer, const u8* data) {
    const auto* dma_data = reinterpret_cast<const PM4DmaData*>(data);
    ASSERT(dma_data->command.das == 0);
    if (dma_data->src_sel == DmaDataSrc::Data && dma_data->dst_sel == DmaDataDst::Gds) {
        rasterizer.FillBuffer(dma_data->dst_addr_lo, dma_data->NumBytes(),
                               dma_data->data, true);
    } else if ((dma_data->src_sel == DmaDataSrc::Memory ||
                dma_data->src_sel == DmaDataSrc::MemoryUsingL2) &&
               dma_data->dst_sel == DmaDataDst::Gds) {
        rasterizer.CopyBuffer(dma_data->dst_addr_lo, dma_data->SrcAddress<VAddr>(),
                               dma_data->NumBytes(), true, false);
    } else if (dma_data->src_sel == DmaDataSrc::Data &&
               (dma_data->dst_sel == DmaDataDst::Memory ||
                dma_data->dst_sel == DmaDataDst::MemoryUsingL2)) {
        rasterizer.FillBuffer(dma_data->DstAddress<VAddr>(), dma_data->NumBytes(),
                               dma_data->data, false);
    } else if (dma_data->src_sel == DmaDataSrc::Gds &&
               (dma_data->dst_sel == DmaDataDst::Memory ||
                dma_data->dst_sel == DmaDataDst::MemoryUsingL2)) {
        rasterizer.CopyBuffer(dma_data->DstAddress<VAddr>(), dma_data->src_addr_lo,
                               dma_data->NumBytes(), false, true);
    } else if ((dma_data->src_sel == DmaDataSrc::Memory ||
                dma_data->src_sel == DmaDataSrc::MemoryUsingL2) &&
               (dma_data->dst_sel == DmaDataDst::Memory ||
                dma_data->dst_sel == DmaDataDst::MemoryUsingL2)) {
        rasterizer.CopyBuffer(dma_data->DstAddress<VAddr>(),
                               dma_data->SrcAddress<VAddr>(), dma_data->NumBytes(),
                               false, false);
    } else {
        UNREACHABLE_MSG("WriteData src_sel = {}, dst_sel = {}", u32(dma_data->src_sel),
                        u32(dma_data->dst_sel));
    }
}

void SignalTaggedFlip(Vulkan::Rasterizer& rasterizer, const u8* data) {
    Libraries::VideoOut::FlipToken token;
    std::memcpy(&token, data, sizeof(token));
    rasterizer.WaitHostCopies();
    rasterizer.WaitDeferredSignals();
    Libraries::VideoOut::DispatchTaggedFlip(token);
    Platform::IrqC::Instance()->Signal(Platform::InterruptId::GfxFlip);
}

void SignalFlip(Vulkan::Rasterizer& rasterizer, const u8*) {
    rasterizer.WaitDeferredSignals();
    Platform::IrqC::Instance()->Signal(Platform::InterruptId::GfxFlip);
}

void RunWriteData(Vulkan::Rasterizer& rasterizer, const u8* data) {
    const auto* header = reinterpret_cast<const PM4Header*>(data);
    const auto* write_data = reinterpret_cast<const PM4CmdWriteData*>(data);
    // Copies deferred to the recording thread, and fences deferred to it (RecorderFences),
    // precede writes the guest sees.
    rasterizer.WaitHostCopies();
    rasterizer.WaitDeferredSignals();
    Gow3WriteLog::Note(write_data->Address<u64>(), write_data->data,
                     (header->type3.count.Value() - 2) * sizeof(u32), Gow3WriteLog::WriteData);
    const auto bytes=(header->type3.count.Value()-2)*sizeof(u32);
    std::memcpy(write_data->Address<u64*>(),write_data->data,bytes);
    if (Shader::Tlou2::Enabled() && bytes)
        tlou_labels.Write(write_data->Address<VAddr>(),bytes,write_data->data[0],0,"write");
}

void RunEventWriteEos(Vulkan::Rasterizer& rasterizer, const u8* data) {
    const auto& event_eos = *reinterpret_cast<const PM4CmdEventWriteEos*>(data);
    const auto signal = [packet=event_eos](TlouLabelTracker::Token token={}) {
        packet.SignalFence([token](void* address, u64 value, u32 num_bytes) {
            auto* memory = Core::Memory::Instance();
            Gow3WriteLog::Note(reinterpret_cast<u64>(address), &value, num_bytes, Gow3WriteLog::Fence);
            if (!memory->TryWriteBacking(address, &value, num_bytes)) {
                memcpy(address, &value, num_bytes);
            }
            tlou_labels.Complete(token,value);
        });
    };
    if (Shader::Tlou2::OrderedFences() &&
        event_eos.command == PM4CmdEventWriteEos::Command::SignalFence) {
        rasterizer.ProcessDownloadImages();
        const auto token=BeginLabel(rasterizer,reinterpret_cast<VAddr>(event_eos.Address()),
                                    4,0,"eos");
        rasterizer.SignalAfterGpu([signal,token]{signal(token);});
        return;
    }
    rasterizer.WaitHostCopies();
    rasterizer.WaitDeferredSignals();
    rasterizer.ProcessDownloadImages();
    signal();
    if (event_eos.command == PM4CmdEventWriteEos::Command::GdsStore) {
        ASSERT(event_eos.size == 1);
        rasterizer.Finish();
        const u32 value = rasterizer.ReadDataFromGds(event_eos.gds_index);
        *event_eos.Address() = value;
    }
}
} // namespace

void Liverpool::NotePendingFences(const auto& event) {
    const u64 position = rasterizer->DrawPipeHead();
    while (!pending_fences.empty() && rasterizer->DrawPipeReached(pending_fences.front().position)) {
        pending_fences.pop_front();
    }
    constexpr bool is_eop = requires { event.SignalFence([](void*, u64, u32) {}, [] {}); };
    const auto note = [&](void* address, u64 data, u32 num_bytes) {
        Gow3WriteLog::NoteIntent(reinterpret_cast<u64>(address), &data, num_bytes,
                               is_eop ? Gow3WriteLog::FenceIntent : Gow3WriteLog::EosIntent);
        pending_fences.push_back({reinterpret_cast<VAddr>(address), data, num_bytes, position});
        rasterizer->NotePendingGpuWrite(reinterpret_cast<VAddr>(address), num_bytes);
    };
    if constexpr (requires { event.SignalFence(note, [] {}); }) {
        event.SignalFence(note, [] {});
    } else {
        event.SignalFence(note);
    }
}

void Liverpool::NotePendingWrite(const PM4CmdWriteData& write_data, u32 num_bytes) {
    if (num_bytes > sizeof(u64)) {
        return; // labels are small; larger writes are not waited on
    }
    u64 data = 0;
    std::memcpy(&data, write_data.data, num_bytes);
    pending_fences.push_back(
        {write_data.Address<VAddr>(), data, num_bytes, rasterizer->DrawPipeHead()});
}

bool Liverpool::PendingFenceValue(VAddr address, u32& value) {
    for (auto it = pending_fences.rbegin(); it != pending_fences.rend(); ++it) {
        if (rasterizer->DrawPipeReached(it->position)) {
            break; // written already: memory holds it (or a later write)
        }
        if (address >= it->address && address + sizeof(u32) <= it->address + it->num_bytes) {
            u64 data = it->data;
            value = static_cast<u32>(data >> ((address - it->address) * 8));
            return true;
        }
    }
    return false;
}

Liverpool::Task Liverpool::ProcessCeUpdate(std::span<const u32> ccb) {
    FIBER_ENTER(ccb_task_name);

    while (!ccb.empty()) {
        ProcessCommands();

        const auto* header = reinterpret_cast<const PM4Header*>(ccb.data());
        const u32 type = header->type;
        if (type != 3) {
            // No other types of packets were spotted so far
            UNREACHABLE_MSG("Invalid PM4 type {}", type);
        }

        const PM4ItOpcode opcode = header->type3.opcode;
        const auto* it_body = reinterpret_cast<const u32*>(header) + 1;
        switch (opcode) {
        case PM4ItOpcode::Nop: {
            // const auto* nop = reinterpret_cast<const PM4CmdNop*>(header);
            break;
        }
        case PM4ItOpcode::WriteConstRam: {
            const auto* write_const = reinterpret_cast<const PM4WriteConstRam*>(header);
            memcpy(cblock.constants_heap.data() + write_const->Offset(), &write_const->data,
                   write_const->Size());
            break;
        }
        case PM4ItOpcode::DumpConstRam: {
            // gow3: earlier draws on the recording thread may still read constants here.
            if (rasterizer) {
                rasterizer->DrainDrawPipe(Vulkan::DrawPipe::ReasonConstRam);
            }
            const auto* dump_const = reinterpret_cast<const PM4DumpConstRam*>(header);
            memcpy(dump_const->Address<void*>(),
                   cblock.constants_heap.data() + dump_const->Offset(), dump_const->Size());
            break;
        }
        case PM4ItOpcode::IncrementCeCounter: {
            ++cblock.ce_count;
            break;
        }
        case PM4ItOpcode::WaitOnDeCounterDiff: {
            const auto diff = it_body[0];
            // shadPS4 #5406: CE counts the lead over DE, without unsigned wrap.
            while (cblock.ce_count >= cblock.de_count &&
                   (cblock.ce_count - cblock.de_count) >= diff) {
                YIELD_CE();
            }
            break;
        }
        case PM4ItOpcode::IndirectBufferConst: {
            const auto* indirect_buffer = reinterpret_cast<const PM4CmdIndirectBuffer*>(header);
            auto task =
                ProcessCeUpdate({indirect_buffer->Address<const u32>(), indirect_buffer->ib_size});
            RESUME_CE(task);

            while (!task.handle.done()) {
                YIELD_CE();
                RESUME_CE(task);
            }
            task.handle.destroy();
            break;
        }
        default:
            const u32 count = header->type3.NumWords();
            UNREACHABLE_MSG("Unknown PM4 type 3 opcode {:#x} with count {}",
                            static_cast<u32>(opcode), count);
        }
        ccb = NextPacket(ccb, header->type3.NumWords() + 1);
    }

    FIBER_EXIT;
}

// gow3: graphics-register effects of a type-3 packet. The GPU thread and the draw-preparation
// workers both go through this function, and both fold every register-writing packet into a
// running checksum: equal checksums at a draw mean equal register files.
u64 Liverpool::HashRegisterPacket(u64 checksum, const u32* words, u32 count) {
    for (u32 i = 0; i < count; ++i) {
        checksum = (checksum ^ words[i]) * 0x9E3779B97F4A7C15ull;
        checksum ^= checksum >> 29;
    }
    return checksum;
}

void Liverpool::ApplyGraphicsRegisterPacket(Regs& regs, const PM4Header* header, u64& checksum,
                                             RegDirty* dirty, bool update_checksum) {
    const u32 count = header->type3.NumWords();
    const auto* payload = reinterpret_cast<const u32*>(header + 2);
    const auto mark = [&](u32 word, u32 words) {
        if (dirty) {
            dirty->Mark(word, words);
        }
    };
    const auto mark_field = [&](const auto& field) {
        if (dirty) {
            dirty->MarkField(regs, field);
        }
    };
    switch (header->type3.opcode) {
    case PM4ItOpcode::ClearState:
        regs.SetDefaults();
        if (dirty) {
            dirty->Clear();
            dirty->reset = true;
        }
        break;
    case PM4ItOpcode::SetConfigReg: {
        const auto* set_data = reinterpret_cast<const PM4CmdSetData*>(header);
        std::memcpy(&regs.reg_array[Regs::ConfigRegWordOffset + set_data->reg_offset], payload,
                    (count - 1) * sizeof(u32));
        mark(Regs::ConfigRegWordOffset + set_data->reg_offset, count - 1);
        break;
    }
    case PM4ItOpcode::SetContextReg: {
        const auto* set_data = reinterpret_cast<const PM4CmdSetData*>(header);
        std::memcpy(&regs.reg_array[Regs::ContextRegWordOffset + set_data->reg_offset], payload,
                    (count - 1) * sizeof(u32));
        mark(Regs::ContextRegWordOffset + set_data->reg_offset, count - 1);
        break;
    }
    case PM4ItOpcode::SetShReg: {
        const auto* set_data = reinterpret_cast<const PM4CmdSetData*>(header);
        // The compute program range goes to the queue's cs_state, not to regs.
        if (!(set_data->reg_offset >= 0x200 &&
              set_data->reg_offset <= (0x200 + sizeof(ComputeProgram) / 4))) {
            std::memcpy(&regs.reg_array[Regs::ShRegWordOffset + set_data->reg_offset], payload,
                        (count - 1) * sizeof(u32));
            mark(Regs::ShRegWordOffset + set_data->reg_offset, count - 1);
        }
        break;
    }
    case PM4ItOpcode::SetUconfigReg: {
        const auto* set_data = reinterpret_cast<const PM4CmdSetData*>(header);
        std::memcpy(&regs.reg_array[Regs::UconfigRegWordOffset + set_data->reg_offset], payload,
                    (count - 1) * sizeof(u32));
        mark(Regs::UconfigRegWordOffset + set_data->reg_offset, count - 1);
        break;
    }
    case PM4ItOpcode::IndexType:
        regs.index_buffer_type.raw = reinterpret_cast<const PM4CmdDrawIndexType*>(header)->raw;
        mark_field(regs.index_buffer_type);
        break;
    case PM4ItOpcode::DrawIndex2: {
        const auto* draw_index = reinterpret_cast<const PM4CmdDrawIndex2*>(header);
        regs.max_index_size = draw_index->max_size;
        regs.index_base_address.base_addr_lo = draw_index->index_base_lo;
        regs.index_base_address.base_addr_hi = draw_index->index_base_hi;
        regs.num_indices = draw_index->index_count;
        mark_field(regs.max_index_size);
        mark_field(regs.index_base_address);
        mark_field(regs.num_indices);
        regs.draw_initiator = draw_index->draw_initiator;
        mark_field(regs.draw_initiator);
        break;
    }
    case PM4ItOpcode::DrawIndexOffset2: {
        const auto* draw_index_off = reinterpret_cast<const PM4CmdDrawIndexOffset2*>(header);
        regs.max_index_size = draw_index_off->max_size;
        regs.num_indices = draw_index_off->index_count;
        regs.draw_initiator = draw_index_off->draw_initiator;
        mark_field(regs.max_index_size);
        mark_field(regs.num_indices);
        mark_field(regs.draw_initiator);
        break;
    }
    case PM4ItOpcode::DrawIndexAuto: {
        const auto* draw_index = reinterpret_cast<const PM4CmdDrawIndexAuto*>(header);
        mark_field(regs.num_indices);
        mark_field(regs.draw_initiator);
        regs.num_indices = draw_index->index_count;
        regs.draw_initiator = draw_index->draw_initiator;
        break;
    }
    case PM4ItOpcode::NumInstances:
        regs.num_instances.num_instances =
            reinterpret_cast<const PM4CmdDrawNumInstances*>(header)->num_instances;
        mark_field(regs.num_instances);
        break;
    case PM4ItOpcode::IndexBase: {
        const auto* index_base = reinterpret_cast<const PM4CmdDrawIndexBase*>(header);
        regs.index_base_address.base_addr_lo = index_base->addr_lo;
        regs.index_base_address.base_addr_hi = index_base->addr_hi;
        mark_field(regs.index_base_address);
        break;
    }
    case PM4ItOpcode::IndexBufferSize:
        regs.num_indices = reinterpret_cast<const PM4CmdDrawIndexBufferSize*>(header)->num_indices;
        mark_field(regs.num_indices);
        break;
    case PM4ItOpcode::EventWrite: {
        const auto* event = reinterpret_cast<const PM4CmdEventWrite*>(header);
        if (event->event_type.Value() != EventType::SoVgtStreamoutFlush) {
            return;
        }
        // TODO: handle proper synchronization, for now signal that update is done immediately
        regs.cp_strmout_cntl.offset_update_done = 1;
        mark_field(regs.cp_strmout_cntl);
        break;
    }
    default:
        return;
    }
    if (update_checksum) {
        checksum = HashRegisterPacket(checksum, reinterpret_cast<const u32*>(header), count + 1);
    }
}

// gow3: GOW3_DCB_STATS=1 — structure of graphics command buffers (read-only scan, printed every
// 5 s): how many buffers, draws per buffer, state set before the first draw. Input for
// processing command buffers on several threads.
namespace {
struct DcbStats {
    u64 buffers[2]{}, with_draws[2]{}, draws[2]{}, dispatches[2]{}, max_draws[2]{};
    u64 clear_first[2]{}, ctx_before[2]{}, sh_before[2]{}, ibs[2]{}, dwords[2]{};
    u64 hist[2][6]{}; // draws per buffer: 0, 1-9, 10-99, 100-499, 500-1999, 2000+
    std::chrono::steady_clock::time_point window = std::chrono::steady_clock::now();
};
DcbStats g_dcb_stats;
int g_dcb_depth;

bool IsDrawOpcode(PM4ItOpcode op) {
    switch (op) {
    case PM4ItOpcode::DrawIndex2:
    case PM4ItOpcode::DrawIndexOffset2:
    case PM4ItOpcode::DrawIndexAuto:
    case PM4ItOpcode::DrawIndirect:
    case PM4ItOpcode::DrawIndirectMulti:
    case PM4ItOpcode::DrawIndexIndirect:
    case PM4ItOpcode::DrawIndexIndirectMulti:
    case PM4ItOpcode::DrawIndirectCountMulti:
    case PM4ItOpcode::DrawIndexIndirectCountMulti:
        return true;
    default:
        return false;
    }
}

void ScanDcb(std::span<const u32> dcb, int depth) {
    auto& st = g_dcb_stats;
    const int d = depth > 0 ? 1 : 0;
    u64 draws = 0, dispatches = 0, ctx = 0, sh = 0, ibs = 0;
    bool clear_first = false;
    st.dwords[d] += dcb.size();
    for (size_t at = 0; at < dcb.size();) {
        const auto* header = reinterpret_cast<const PM4Header*>(dcb.data() + at);
        if (header->type == 2) {
            ++at;
            continue;
        }
        if (header->type != 3) {
            break;
        }
        const PM4ItOpcode op = header->type3.opcode;
        if (IsDrawOpcode(op)) {
            ++draws;
        } else if (op == PM4ItOpcode::DispatchDirect || op == PM4ItOpcode::DispatchIndirect) {
            ++dispatches;
        } else if (op == PM4ItOpcode::IndirectBuffer) {
            ++ibs;
        } else if (draws == 0) {
            if (op == PM4ItOpcode::ClearState) {
                clear_first = true;
            } else if (op == PM4ItOpcode::SetContextReg) {
                ctx += header->type3.NumWords() - 1;
            } else if (op == PM4ItOpcode::SetShReg) {
                sh += header->type3.NumWords() - 1;
            }
        }
        at += header->type3.NumWords() + 1;
    }
    ++st.buffers[d];
    st.draws[d] += draws;
    st.dispatches[d] += dispatches;
    st.ibs[d] += ibs;
    st.max_draws[d] = std::max(st.max_draws[d], draws);
    if (draws) {
        ++st.with_draws[d];
        st.clear_first[d] += clear_first;
        st.ctx_before[d] += ctx;
        st.sh_before[d] += sh;
    }
    const int bucket = draws == 0 ? 0 : draws < 10 ? 1 : draws < 100 ? 2 : draws < 500 ? 3
                     : draws < 2000 ? 4 : 5;
    ++st.hist[d][bucket];

    const auto now = std::chrono::steady_clock::now();
    const double secs = std::chrono::duration<double>(now - st.window).count();
    if (depth == 0 && secs >= 5.0) {
        for (int k = 0; k < 2; ++k) {
            const double with = std::max<u64>(st.with_draws[k], 1);
            std::printf("DCB stats %s: %.0f buffers/s (%.0f with draws), %.0f draws/s, %.0f "
                        "dispatches/s, max %llu draws in one buffer, %.0f IBs/s, %.0f kdw/s; "
                        "draw buffers: %.0f%% start with ClearState, %.0f ctx + %.0f sh reg "
                        "writes before first draw; draws/buffer hist 0:%llu 1-9:%llu 10-99:%llu "
                        "100-499:%llu 500-1999:%llu 2000+:%llu\n",
                        k ? "indirect" : "submitted", st.buffers[k] / secs, st.with_draws[k] / secs,
                        st.draws[k] / secs, st.dispatches[k] / secs,
                        static_cast<unsigned long long>(st.max_draws[k]), st.ibs[k] / secs,
                        st.dwords[k] / secs / 1000.0, 100.0 * st.clear_first[k] / with,
                        st.ctx_before[k] / with, st.sh_before[k] / with,
                        static_cast<unsigned long long>(st.hist[k][0]),
                        static_cast<unsigned long long>(st.hist[k][1]),
                        static_cast<unsigned long long>(st.hist[k][2]),
                        static_cast<unsigned long long>(st.hist[k][3]),
                        static_cast<unsigned long long>(st.hist[k][4]),
                        static_cast<unsigned long long>(st.hist[k][5]));
        }
        st = DcbStats{};
    }
}
} // namespace

Liverpool::Task Liverpool::ProcessGraphics(std::span<const u32> dcb, std::span<const u32> ccb,
                                           u64 seq, std::span<const u32> original) {
    FIBER_ENTER(dcb_task_name);
    // Top-level buffers enqueued for the draw preparation workers (nested IBs are not).
    Vulkan::DrawPreparation* draw_prep =
        seq != NoSeq && rasterizer ? &rasterizer->GetDrawPreparation() : nullptr;
    if (draw_prep) {
        draw_prep->BeginSubmission(seq, regs, gfx_reg_checksum);
    }
    auto* const predication = rasterizer ? &rasterizer->GetPredication() : nullptr;
    static const bool dcb_stats = EmulatorSettingsImpl::Flag("GOW3_DCB_STATS", false);
    const int dcb_depth = g_dcb_depth;
    // Nested IBs have no submission pointer but still contribute to prepared-draw checksums.
    const bool update_checksum = rasterizer && rasterizer->GetDrawPreparation().Enabled();
    if (dcb_stats) {
        ScanDcb(dcb, dcb_depth);
    }

    cblock.Reset();

    // TODO: potentially, ASCs also can depend on CE and in this case the
    // CE task should be moved into more global scope
    Task ce_task{};

    if (!ccb.empty()) {
        // In case of CCB provided kick off CE asap to have the constant heap ready to use
        ce_task = ProcessCeUpdate(ccb);
        RESUME_GFX(ce_task);
    }

    TlouPublishedCommands published{original};
    std::unique_ptr<u32[]> chain_words;
    auto base_addr = reinterpret_cast<uintptr_t>(dcb.data());
    while (!dcb.empty()) {
        ProcessCommands();
        // Service newly submitted ASC work between complete graphics packets.
        // A single notification gives every ready queue a turn, including gfx.
        if (compute_arrived.load(std::memory_order_relaxed) &&
            compute_arrived.exchange(false, std::memory_order_acquire)) {
            YIELD_GFX();
        }

        if (!published.Fetch(dcb)) {
            std::fprintf(stderr, "TLOU2 PM4 invalid publication remaining=%zu\n", dcb.size());
            break;
        }

        const auto* header = reinterpret_cast<const PM4Header*>(dcb.data());
        const u32 type = header->type;

        switch (type) {
        default:
            UNREACHABLE_MSG("Wrong PM4 type {}", type);
            break;
        case 0:
            UNREACHABLE_MSG("Unimplemented PM4 type 0, base reg: {}, size: {}",
                            header->type0.base.Value(), header->type0.NumWords());
            break;
        case 2:
            // Type-2 packet are used for padding purposes
            dcb = NextPacket(dcb, 1);
            continue;
        case 3:
            const u32 count = header->type3.NumWords();
            const PM4ItOpcode opcode = header->type3.opcode;

            packet_predicated = header->type3.predicate == PM4Predicate::PredEnable;

            // A predicated draw may be skipped on the GPU, in which case hardware would also
            // skip its index base update. Save the previous base so packets outside the
            // predicate do not inherit a base from a draw that possibly never executed.
            if (opcode == PM4ItOpcode::DrawIndex2) {
                if (packet_predicated) {
                    if (!saved_index_base) {
                        saved_index_base.emplace(
                            static_cast<u32>(regs.index_base_address.base_addr_lo),
                            static_cast<u32>(regs.index_base_address.base_addr_hi));
                    }
                } else {
                    saved_index_base.reset();
                }
            } else if (opcode == PM4ItOpcode::IndexBase) {
                saved_index_base.reset();
            }

            ApplyGraphicsRegisterPacket(regs, header, gfx_reg_checksum, &pipe_dirty, update_checksum);
            // DmaData to 0x3022C does nothing here (skipped below): no need to wait.
            if (rasterizer && !PipelinedOpcode(opcode) &&
                !(opcode == PM4ItOpcode::DmaData &&
                  reinterpret_cast<const PM4DmaData*>(header)->dst_addr_lo == 0x3022C)) {
                rasterizer->DrainDrawPipe(static_cast<u32>(opcode));
                // They may write guest memory: not before fences deferred earlier.
                rasterizer->WaitDeferredSignals();
            }
            // A graphics storage write or DMA may produce the awaited word
            // after a compute queue has already checked it. Track both.
            switch (opcode) {
            case PM4ItOpcode::DrawIndex2:
            case PM4ItOpcode::DrawIndexOffset2:
            case PM4ItOpcode::DrawIndexAuto:
            case PM4ItOpcode::DrawIndirect:
            case PM4ItOpcode::DrawIndirectMulti:
            case PM4ItOpcode::DrawIndexIndirect:
            case PM4ItOpcode::DrawIndexIndirectMulti:
            case PM4ItOpcode::DrawIndirectCountMulti:
            case PM4ItOpcode::DrawIndexIndirectCountMulti:
            case PM4ItOpcode::DmaData:
                ++TlouWaitProgress::producer_epoch;
                break;
            default: break;
            }
            switch (opcode) {
            case PM4ItOpcode::Nop: {
                const auto* nop = reinterpret_cast<const PM4CmdNop*>(header);
                if (nop->header.count.Value() == 0) {
                    break;
                }

                switch (nop->data_block[0]) {
                case PM4CmdNop::PayloadType::PatchedFlip: {
                    using Libraries::VideoOut::FlipToken;
                    if (Shader::Tlou2::Enabled() && count >= 6 && dcb.size() >= 7 &&
                        nop->data_block[1] == FlipToken::Tag) {
                        FlipToken token;
                        std::memcpy(&token, nop->data_block + 1, sizeof(token));
                        if (rasterizer) {
                            rasterizer->RunInOrder(&SignalTaggedFlip, &token, sizeof(token),
                                                   Gow3Toggle::PipelinedMemoryWrites);
                        } else {
                            Libraries::VideoOut::DispatchTaggedFlip(token);
                            Platform::IrqC::Instance()->Signal(Platform::InterruptId::GfxFlip);
                        }
                        break;
                    }
                    // There is no evidence that GPU CP drives flip events by parsing
                    // special NOP packets. For convenience lets assume that it does.
                    // gow3: after the writes before it (the buffer label: WriteData, which
                    // may still be queued on the draw recording thread).
                    if (rasterizer) {
                        rasterizer->RunInOrder(&SignalFlip, header, sizeof(u32),
                                               Gow3Toggle::PipelinedMemoryWrites);
                    } else {
                        Platform::IrqC::Instance()->Signal(Platform::InterruptId::GfxFlip);
                    }
                    break;
                }
                case PM4CmdNop::PayloadType::DebugMarkerPush: {
                    if (guest_markers_enabled) {
                        const auto marker_sz = nop->header.count.Value() * 2;
                        const std::string_view label{
                            reinterpret_cast<const char*>(&nop->data_block[1]), marker_sz};
                        rasterizer->ScopeMarkerBegin(label, true);
                    }
                    break;
                }
                case PM4CmdNop::PayloadType::DebugColorMarkerPush: {
                    if (guest_markers_enabled) {
                        const auto marker_sz = nop->header.count.Value() * 2;
                        const std::string_view label{
                            reinterpret_cast<const char*>(&nop->data_block[1]), marker_sz};
                        const u32 color = *reinterpret_cast<const u32*>(
                            reinterpret_cast<const u8*>(&nop->data_block[1]) + marker_sz);
                        rasterizer->ScopedMarkerInsertColor(label, color, true);
                    }
                    break;
                }
                case PM4CmdNop::PayloadType::DebugMarkerPop: {
                    if (guest_markers_enabled) {
                        rasterizer->ScopeMarkerEnd(true);
                    }
                    break;
                }
                default:
                    break;
                }
                break;
            }
            case PM4ItOpcode::ContextControl: {
                break;
            }
            case PM4ItOpcode::ClearState:
            case PM4ItOpcode::SetConfigReg: {
                break; // registers: ApplyGraphicsRegisterPacket
            }
            case PM4ItOpcode::SetContextReg: {
                const auto* set_data = reinterpret_cast<const PM4CmdSetData*>(header);
                const auto reg_addr = Regs::ContextRegWordOffset + set_data->reg_offset;
                const auto* payload = reinterpret_cast<const u32*>(header + 2);

                // In the case of HW, render target memory has alignment as color block operates on
                // tiles. There is no information of actual resource extents stored in CB context
                // regs, so any deduction of it from slices/pitch will lead to a larger surface
                // created. The same applies to the depth targets. Fortunately, the guest always
                // sends a trailing NOP packet right after the context regs setup, so we can use the
                // heuristic below and extract the hint to determine actual resource dims.

                switch (reg_addr) {
                case ContextRegs::CbColor0Base:
                case ContextRegs::CbColor1Base:
                case ContextRegs::CbColor2Base:
                case ContextRegs::CbColor3Base:
                case ContextRegs::CbColor4Base:
                case ContextRegs::CbColor5Base:
                case ContextRegs::CbColor6Base:
                case ContextRegs::CbColor7Base: {
                    const auto col_buf_id = (reg_addr - ContextRegs::CbColor0Base) /
                                            (ContextRegs::CbColor1Base - ContextRegs::CbColor0Base);
                    ASSERT(col_buf_id < NUM_COLOR_BUFFERS);

                    const auto nop_offset = header->type3.count;
                    if (nop_offset == 0x0e || nop_offset == 0x0d || nop_offset == 0x0b) {
                        ASSERT_MSG(payload[nop_offset] == 0xc0001000,
                                   "NOP hint is missing in CB setup sequence");
                        last_cb_extent[col_buf_id].raw = payload[nop_offset + 1];
                    } else {
                        last_cb_extent[col_buf_id].raw = 0;
                    }
                    break;
                }
                case ContextRegs::CbColor0Cmask:
                case ContextRegs::CbColor1Cmask:
                case ContextRegs::CbColor2Cmask:
                case ContextRegs::CbColor3Cmask:
                case ContextRegs::CbColor4Cmask:
                case ContextRegs::CbColor5Cmask:
                case ContextRegs::CbColor6Cmask:
                case ContextRegs::CbColor7Cmask: {
                    const auto col_buf_id =
                        (reg_addr - ContextRegs::CbColor0Cmask) /
                        (ContextRegs::CbColor1Cmask - ContextRegs::CbColor0Cmask);
                    ASSERT(col_buf_id < NUM_COLOR_BUFFERS);

                    const auto nop_offset = header->type3.count;
                    if (nop_offset == 0x04) {
                        ASSERT_MSG(payload[nop_offset] == 0xc0001000,
                                   "NOP hint is missing in CB setup sequence");
                        last_cb_extent[col_buf_id].raw = payload[nop_offset + 1];
                    }
                    break;
                }
                case ContextRegs::DbZInfo: {
                    if (header->type3.count == 8) {
                        ASSERT_MSG(payload[20] == 0xc0001000,
                                   "NOP hint is missing in DB setup sequence");
                        last_db_extent.raw = payload[21];
                    } else {
                        last_db_extent.raw = 0;
                    }
                    break;
                }
                default:
                    break;
                }
                break;
            }
            case PM4ItOpcode::SetShReg: {
                const auto* set_data = reinterpret_cast<const PM4CmdSetData*>(header);
                const auto set_size = (count - 1) * sizeof(u32);

                if (set_data->reg_offset >= 0x200 &&
                    set_data->reg_offset <= (0x200 + sizeof(ComputeProgram) / 4)) {
                    ASSERT(set_size <= sizeof(ComputeProgram));
                    auto* addr = reinterpret_cast<u32*>(&mapped_queues[GfxQueueId].cs_state) +
                                 (set_data->reg_offset - 0x200);
                    std::memcpy(addr, header + 2, set_size);
                } // other SH registers: ApplyGraphicsRegisterPacket
                break;
            }
            case PM4ItOpcode::SetUconfigReg: {
                break; // registers: ApplyGraphicsRegisterPacket
            }
            case PM4ItOpcode::SetPredication: {
                RestorePredicatedIndexBase();
                if (rasterizer && predication && predication->Enabled()) {
                    rasterizer->RunInOrder(&RunSetPredication, header,
                                           (header->type3.NumWords() + 1) * sizeof(u32));
                }
                break;
            }
            case PM4ItOpcode::IndexType: {
                break; // registers: ApplyGraphicsRegisterPacket
            }
            case PM4ItOpcode::DrawIndex2: {
                if (DebugState.DumpingCurrentReg()) {
                    DebugState.PushRegsDump(base_addr, reinterpret_cast<uintptr_t>(header), regs);
                }
                if (!rasterizer) {
                    break;
                }
                const auto cmd_address = reinterpret_cast<const void*>(header);
                const auto* prepared = draw_prep ? draw_prep->NextDraw() : nullptr;
                rasterizer->ScopeMarker("gfx:{}:DrawIndex2", fmt::make_format_args(cmd_address),
                                        [&] { rasterizer->Draw(true, 0, prepared); });
                break;
            }
            case PM4ItOpcode::DrawIndexOffset2: {
                const auto* draw_index_off =
                    reinterpret_cast<const PM4CmdDrawIndexOffset2*>(header);
                if (DebugState.DumpingCurrentReg()) {
                    DebugState.PushRegsDump(base_addr, reinterpret_cast<uintptr_t>(header), regs);
                }
                if (!rasterizer) {
                    break;
                }
                const auto cmd_address = reinterpret_cast<const void*>(header);
                const auto* prepared = draw_prep ? draw_prep->NextDraw() : nullptr;
                rasterizer->ScopeMarker(
                    "gfx:{}:DrawIndexOffset2", fmt::make_format_args(cmd_address),
                    [&] { rasterizer->Draw(true, draw_index_off->index_offset, prepared); });
                break;
            }
            case PM4ItOpcode::DrawIndexAuto: {
                const auto* draw_index = reinterpret_cast<const PM4CmdDrawIndexAuto*>(header);
                if (DebugState.DumpingCurrentReg()) {
                    DebugState.PushRegsDump(base_addr, reinterpret_cast<uintptr_t>(header), regs);
                }
                if (!rasterizer) {
                    break;
                }
                const auto cmd_address = reinterpret_cast<const void*>(header);
                const auto* prepared = draw_prep ? draw_prep->NextDraw() : nullptr;
                rasterizer->ScopeMarker("gfx:{}:DrawIndexAuto", fmt::make_format_args(cmd_address),
                                        [&] { rasterizer->Draw(false, 0, prepared); });
                break;
            }
            case PM4ItOpcode::DrawIndirect: {
                const auto* draw_indirect = reinterpret_cast<const PM4CmdDrawIndirect*>(header);
                const auto offset = draw_indirect->data_offset;
                const auto stride = sizeof(DrawIndirectArgs);
                if (DebugState.DumpingCurrentReg()) {
                    DebugState.PushRegsDump(base_addr, reinterpret_cast<uintptr_t>(header), regs);
                }
                if (!rasterizer) {
                    break;
                }
                const auto cmd_address = reinterpret_cast<const void*>(header);
                rasterizer->ScopeMarker(
                    "gfx:{}:DrawIndirect", fmt::make_format_args(cmd_address), [&] {
                        rasterizer->DrawIndirect(false, indirect_args_addr, offset, stride, 1, 0,
                                                 draw_indirect->base_vtx_loc,
                                                 draw_indirect->start_inst_loc);
                    });
                break;
            }
            case PM4ItOpcode::DrawIndirectMulti: {
                const auto* draw_indirect =
                    reinterpret_cast<const PM4CmdDrawIndirectMulti*>(header);
                const auto offset = draw_indirect->data_offset;
                if (DebugState.DumpingCurrentReg()) {
                    DebugState.PushRegsDump(base_addr, reinterpret_cast<uintptr_t>(header), regs);
                }
                if (!rasterizer) {
                    break;
                }
                const auto cmd_address = reinterpret_cast<const void*>(header);
                rasterizer->ScopeMarker(
                    "gfx:{}:DrawIndirectMulti", fmt::make_format_args(cmd_address), [&] {
                        rasterizer->DrawIndirect(false, indirect_args_addr, offset,
                                                 draw_indirect->stride, draw_indirect->count, 0,
                                                 draw_indirect->base_vtx_loc,
                                                 draw_indirect->start_inst_loc);
                    });
                break;
            }
            case PM4ItOpcode::DrawIndexIndirect: {
                const auto* draw_index_indirect =
                    reinterpret_cast<const PM4CmdDrawIndexIndirect*>(header);
                const auto offset = draw_index_indirect->data_offset;
                const auto stride = sizeof(DrawIndexedIndirectArgs);
                if (DebugState.DumpingCurrentReg()) {
                    DebugState.PushRegsDump(base_addr, reinterpret_cast<uintptr_t>(header), regs);
                }
                if (!rasterizer) {
                    break;
                }
                const auto cmd_address = reinterpret_cast<const void*>(header);
                rasterizer->ScopeMarker(
                    "gfx:{}:DrawIndexIndirect", fmt::make_format_args(cmd_address), [&] {
                        rasterizer->DrawIndirect(true, indirect_args_addr, offset, stride, 1, 0,
                                                 draw_index_indirect->base_vtx_loc,
                                                 draw_index_indirect->start_inst_loc);
                    });
                break;
            }
            case PM4ItOpcode::DrawIndexIndirectMulti: {
                const auto* draw_index_indirect =
                    reinterpret_cast<const PM4CmdDrawIndexIndirectMulti*>(header);
                const auto offset = draw_index_indirect->data_offset;
                if (DebugState.DumpingCurrentReg()) {
                    DebugState.PushRegsDump(base_addr, reinterpret_cast<uintptr_t>(header), regs);
                }
                if (!rasterizer) {
                    break;
                }
                const auto cmd_address = reinterpret_cast<const void*>(header);
                rasterizer->ScopeMarker(
                    "gfx:{}:DrawIndexIndirectMulti", fmt::make_format_args(cmd_address), [&] {
                        rasterizer->DrawIndirect(
                            true, indirect_args_addr, offset, draw_index_indirect->stride,
                            draw_index_indirect->count, 0, draw_index_indirect->base_vtx_loc,
                            draw_index_indirect->start_inst_loc);
                    });
                break;
            }
            case PM4ItOpcode::DrawIndirectCountMulti:
            case PM4ItOpcode::DrawIndexIndirectCountMulti: {
                const bool indexed = opcode == PM4ItOpcode::DrawIndexIndirectCountMulti;
                const auto* draw_index_indirect =
                    reinterpret_cast<const PM4CmdDrawIndexIndirectCountMulti*>(header);
                const auto offset = draw_index_indirect->data_offset;
                if (DebugState.DumpingCurrentReg()) {
                    DebugState.PushRegsDump(base_addr, reinterpret_cast<uintptr_t>(header), regs);
                }
                if (!rasterizer) {
                    break;
                }
                const auto cmd_address = reinterpret_cast<const void*>(header);
                rasterizer->ScopeMarker(
                    "gfx:{}:DrawIndexIndirectCountMulti", fmt::make_format_args(cmd_address), [&] {
                        rasterizer->DrawIndirect(
                            indexed, indirect_args_addr, offset, draw_index_indirect->stride,
                            draw_index_indirect->count,
                            draw_index_indirect->count_indirect_enable.Value()
                                ? draw_index_indirect->count_addr
                                : 0,
                            draw_index_indirect->base_vtx_loc, draw_index_indirect->start_inst_loc);
                    });
                break;
            }
            case PM4ItOpcode::DispatchDirect: {
                ++TlouWaitProgress::producer_epoch;
                const auto* dispatch_direct = reinterpret_cast<const PM4CmdDispatchDirect*>(header);
                auto& cs_program = GetCsRegs();
                cs_program.dim_x = dispatch_direct->dim_x;
                cs_program.dim_y = dispatch_direct->dim_y;
                cs_program.dim_z = dispatch_direct->dim_z;
                cs_program.dispatch_initiator = dispatch_direct->dispatch_initiator;
                if (DebugState.DumpingCurrentReg()) {
                    DebugState.PushRegsDumpCompute(base_addr, reinterpret_cast<uintptr_t>(header),
                                                   cs_program);
                }
                if (!rasterizer || (cs_program.dispatch_initiator & 1) == 0) {
                    break;
                }
                const auto cmd_address = reinterpret_cast<const void*>(header);
                rasterizer->ScopeMarker("gfx:{}:DispatchDirect", fmt::make_format_args(cmd_address),
                                        [&] { rasterizer->DispatchDirect(); });
                break;
            }
            case PM4ItOpcode::DispatchIndirect: {
                ++TlouWaitProgress::producer_epoch;
                const auto* dispatch_indirect =
                    reinterpret_cast<const PM4CmdDispatchIndirect*>(header);
                auto& cs_program = GetCsRegs();
                const auto offset = dispatch_indirect->data_offset;
                const auto size = sizeof(PM4CmdDispatchIndirect::GroupDimensions);
                if (DebugState.DumpingCurrentReg()) {
                    DebugState.PushRegsDumpCompute(base_addr, reinterpret_cast<uintptr_t>(header),
                                                   cs_program);
                }
                if (!rasterizer || (cs_program.dispatch_initiator & 1) == 0) {
                    break;
                }
                const auto cmd_address = reinterpret_cast<const void*>(header);
                rasterizer->ScopeMarker(
                    "gfx:{}:DispatchIndirect", fmt::make_format_args(cmd_address),
                    [&] { rasterizer->DispatchIndirect(indirect_args_addr, offset, size); });
                break;
            }
            case PM4ItOpcode::NumInstances:
            case PM4ItOpcode::IndexBase:
            case PM4ItOpcode::IndexBufferSize: {
                break; // registers: ApplyGraphicsRegisterPacket
            }
            case PM4ItOpcode::SetBase: {
                const auto* set_base = reinterpret_cast<const PM4CmdSetBase*>(header);
                ASSERT(set_base->base_index == PM4CmdSetBase::BaseIndex::DrawIndexIndirPatchTable);
                indirect_args_addr = set_base->Address<u64>();
                break;
            }
            case PM4ItOpcode::EventWrite: {
                const auto* event = reinterpret_cast<const PM4CmdEventWrite*>(header);
                LOG_DEBUG(Render, "Encountered EventWrite: event_type = {}, event_index = {}",
                          magic_enum::enum_name(event->event_type.Value()),
                          magic_enum::enum_name(event->event_index.Value()));
                if (event->event_type.Value() == EventType::SoVgtStreamoutFlush) {
                    // registers: ApplyGraphicsRegisterPacket
                } else if (predication && predication->Enabled() &&
                           (event->event_type.Value() == EventType::PixelPipeStatReset ||
                            event->event_type.Value() == EventType::PixelPipeStatControl ||
                            (event->event_index.Value() == EventIndex::ZpassDone &&
                             event->event_type.Value() == EventType::PixelPipeStatDump))) {
                    if (rasterizer) {
                        rasterizer->RunInOrder(&RunPixelPipeStat, header,
                                               (header->type3.NumWords() + 1) * sizeof(u32));
                    }
                } else if (event->event_index.Value() == EventIndex::ZpassDone &&
                           event->event_type.Value() == EventType::PixelPipeStatDump) {
                    // gow3: predication off: keep the previous counter simulation.
                    static constexpr u64 OcclusionCounterValidMask = 0x8000000000000000ULL;
                    static constexpr u64 OcclusionCounterStep = 0x2FFFFFFULL;
                    u64* results = event->Address<u64*>();
                    for (s32 i = 0; i < num_counter_pairs; ++i, results += 2) {
                        *results = pixel_counter | OcclusionCounterValidMask;
                    }
                    pixel_counter += OcclusionCounterStep;
                }
                break;
            }
            case PM4ItOpcode::EventWriteEos: {
                const auto* event_eos = reinterpret_cast<const PM4CmdEventWriteEos*>(header);
                if (rasterizer &&
                    rasterizer->RunInOrder(&RunEventWriteEos, event_eos, sizeof(*event_eos))) {
                    NotePendingFences(*event_eos);
                }
                break;
            }
            case PM4ItOpcode::EventWriteEop: {
                const auto* event_eop = reinterpret_cast<const PM4CmdEventWriteEop*>(header);
                if (rasterizer) {
                    if (rasterizer->RunInOrder(&RunEventWriteEop, event_eop, sizeof(*event_eop))) {
                        NotePendingFences(*event_eop);
                    }
                } else {
                    SignalEop(*event_eop);
                }
                break;
            }
            case PM4ItOpcode::DmaData: {
                const auto* dma_data = reinterpret_cast<const PM4DmaData*>(header);
                if (dma_data->dst_addr_lo == 0x3022C || !rasterizer) {
                    break;
                }
                if (rasterizer->RunInOrder(&RunDmaData, dma_data, sizeof(PM4DmaData),
                                           Gow3Toggle::PipelinedMemoryWrites) &&
                    (dma_data->dst_sel == DmaDataDst::Memory ||
                     dma_data->dst_sel == DmaDataDst::MemoryUsingL2)) {
                    rasterizer->NotePendingGpuWrite(dma_data->DstAddress<VAddr>(),
                                                    dma_data->NumBytes());
                }
                break;
            }
            case PM4ItOpcode::WriteData: {
                const auto* write_data = reinterpret_cast<const PM4CmdWriteData*>(header);
                ASSERT(write_data->dst_sel.Value() == 2 || write_data->dst_sel.Value() == 5);
                ASSERT(!write_data->wr_one_addr.Value());
                if (rasterizer) {
                    // In order with the draws (on the draw recording thread when in use).
                    Gow3WriteLog::NoteIntent(write_data->Address<u64>(), write_data->data,
                                           (count - 2) * sizeof(u32),
                                           Gow3WriteLog::WriteDataIntent);
                    if (rasterizer->RunInOrder(&RunWriteData, header, (count + 1) * sizeof(u32),
                                               Gow3Toggle::PipelinedMemoryWrites)) {
                        NotePendingWrite(*write_data, (count - 2) * sizeof(u32));
                        rasterizer->NotePendingGpuWrite(write_data->Address<VAddr>(),
                                                        (count - 2) * sizeof(u32));
                    }
                } else {
                    std::memcpy(write_data->Address<u64*>(), write_data->data, (count - 2) * 4);
                }
                break;
            }
            case PM4ItOpcode::CopyData: {
                const auto* copy_data = reinterpret_cast<const PM4CmdCopyData*>(header);
                LOG_WARNING(Render,
                            "unhandled IT_COPY_DATA src_sel = {}, dst_sel = {}, "
                            "count_sel = {}, wr_confirm = {}, engine_sel = {}",
                            u32(copy_data->src_sel.Value()), u32(copy_data->dst_sel.Value()),
                            copy_data->count_sel.Value(), copy_data->wr_confirm.Value(),
                            u32(copy_data->engine_sel.Value()));
                break;
            }
            case PM4ItOpcode::MemSemaphore: {
                // Keep the command immutable across yields. The counter itself stays live.
                if (header->type3.NumWords() != 2) {
                    std::fprintf(stderr, "TLOU2 malformed semaphore queue=gfx words=%u\n",
                                 unsigned(header->type3.NumWords() + 1));
                    break;
                }
                const auto sem = *reinterpret_cast<const PM4CmdMemSemaphore*>(header);
                auto* counter = sem.Address<u64*>();
                if (sem.IsSignaling()) {
                    SignalSemaphore(counter, sem.signal_type == PM4CmdMemSemaphore::SignalType::Write);
                } else {
                    unsigned polls = 0;
                    while (!TryConsumeSemaphore(counter)) {
                        if (!polls++ && rasterizer) rasterizer->Flush();
                        if (polls == 4096)
                            std::fprintf(stderr, "TLOU2 semaphore pending queue=gfx addr=%#llx\n",
                                         static_cast<unsigned long long>(sem.Address<VAddr>()));
                        if (num_commands) ProcessCommands();
                        if ((polls & 63u) == 0 && ready_queues.Only(curr_qid))
                            std::this_thread::sleep_for(std::chrono::microseconds(50));
                        YIELD_GFX();
                    }
                }
                break;
            }
            case PM4ItOpcode::AcquireMem: {
                // const auto* acquire_mem = reinterpret_cast<PM4CmdAcquireMem*>(header);
                break;
            }
            case PM4ItOpcode::Rewind: {
                if (!rasterizer) {
                    break;
                }
                const PM4CmdRewind* rewind = reinterpret_cast<const PM4CmdRewind*>(header);
                while (!rewind->Valid()) {
                    YIELD_GFX();
                }
                break;
            }
            case PM4ItOpcode::WaitRegMem: {
                if (Shader::Tlou2::Enabled()) {
                    // A flip command can arrive after Only(GfxQueueId) was checked.
                    // Return to ProcessCommands while blocked, including for video labels.
                    if (count + 1u > dcb.size() || count + 1u < sizeof(PM4CmdWaitRegMem) / sizeof(u32)) {
                        std::fprintf(stderr, "TLOU2 short gfx WAIT_REG_MEM\n");
                        break;
                    }
                    // Freeze the instruction across yields. Only the polled label is live.
                    const auto packet = *reinterpret_cast<const PM4CmdWaitRegMem*>(header);
                    if (rasterizer && !rasterizer->DrawPipeIdle())
                        rasterizer->DrainDrawPipe(static_cast<u32>(opcode));
                    TlouWaitProgress progress;
                    const bool video = vo_port && vo_port->IsVoLabel(packet.Address<u64*>());
                    while (!progress.Ready(packet, regs.reg_array, video)) {
                        progress.Poll("gfx", packet, rasterizer);
                        // Six queues may all be waiting on the same CPU producer.
                        // Once stalled, yield host time even if another queue is ready.
                        if (!num_commands && progress.polls >= 4096 && !(progress.polls & 63u) &&
                            (ready_queues.Only(curr_qid) || progress.polls >= 8192)) {
                            std::this_thread::sleep_for(std::chrono::microseconds(50));
                        }
                        YIELD_GFX();
                    }
                    if (!video && packet.mem_space.Value() == PM4CmdWaitRegMem::MemSpace::Memory)
                        published.Publish();
                    break;
                }
                // Generic WAIT_REG_MEM path.
                const auto* wait_reg_mem = reinterpret_cast<const PM4CmdWaitRegMem*>(header);
                // ASSERT(wait_reg_mem->engine.Value() == PM4CmdWaitRegMem::Engine::Me);
                // Optimization: VO label waits are special because the emulator
                // will write to the label when presentation is finished. So if
                // there are no other submits to yield to we can sleep the thread
                // instead and allow other tasks to run.
                const u64* wait_addr = wait_reg_mem->Address<u64*>();
                if (vo_port->IsVoLabel(wait_addr) &&
                    ready_queues.Only(GfxQueueId)) {
                    if (rasterizer) {
                        rasterizer->DrainDrawPipe(static_cast<u32>(opcode));
                    }
                    vo_port->WaitVoLabel([&] { return wait_reg_mem->Test(regs.reg_array); });
                    break;
                }
                // gow3: a fence handed to the draw recording thread counts as written: that
                // thread runs everything in stream order.
                if (u32 value; wait_reg_mem->mem_space.Value() ==
                                   PM4CmdWaitRegMem::MemSpace::Memory &&
                               !Shader::Tlou2::OrderedFences() &&
                               !Gow3Toggle::Disabled(Gow3Toggle::PendingFenceWaits) &&
                               PendingFenceValue(wait_reg_mem->Address<VAddr>(), value) &&
                               wait_reg_mem->TestValue(value)) {
                    break;
                }
                // Else the value may come from a fence that thread has yet to write: let it
                // catch up before yielding to other queues.
                while (!wait_reg_mem->Test(regs.reg_array)) {
                    if (rasterizer && !rasterizer->DrawPipeIdle()) {
                        rasterizer->DrainDrawPipe(static_cast<u32>(opcode));
                        continue;
                    }
                    YIELD_GFX();
                }
                break;
            }
            case PM4ItOpcode::IndirectBuffer: {
                const auto* indirect_buffer = reinterpret_cast<const PM4CmdIndirectBuffer*>(header);
                const bool complete = count + 1u <= dcb.size() &&
                    (u64(count) + 1) * sizeof(u32) >= sizeof(PM4CmdIndirectBuffer);
                const bool chain = complete && Shader::Tlou2::Enabled() && indirect_buffer->chain;
                if (!complete || (!chain && dcb_depth >= 32)) {
                    std::fprintf(stderr, "TLOU2 PM4: short or recursive IB depth=%d count=%u\n", dcb_depth, count);
                    break;
                }
                const auto* data = indirect_buffer->Address<const u32>();
                const size_t words = indirect_buffer->ib_size.Value();
                if (!words) break;
                if (!data) {
                    std::fprintf(stderr, "TLOU2 PM4: null IB words=%zu\n", words);
                    break;
                }
                // Snapshot at execution, after pending writes, not at top-level submit.
                if (rasterizer && !rasterizer->DrawPipeIdle()) {
                    rasterizer->DrainDrawPipe(static_cast<u32>(opcode));
                    rasterizer->WaitDeferredSignals();
                }
                std::unique_ptr<u32[]> snapshot(new u32[words]);
                std::memcpy(snapshot.get(), data, words * sizeof(u32));
                // Boboetto a1903eef: CHAIN replaces the current segment. Its stale
                // tail must never execute. Keep CE and the draw submission alive.
                if (chain) {
                    static unsigned transitions{};
                    if (++transitions <= 4)
                        std::fprintf(stderr, "TLOU2 IB chain gfx #%u words=%zu\n", transitions, words);
                    published = TlouPublishedCommands{{data, words}};
                    chain_words = std::move(snapshot);
                    dcb = {chain_words.get(), words};
                    base_addr = reinterpret_cast<uintptr_t>(dcb.data());
                    continue;
                }
                auto task = ProcessGraphics({snapshot.get(), words}, {}, NoSeq,
                    Shader::Tlou2::Enabled() ? std::span<const u32>{data, words} : std::span<const u32>{});
                task.handle.promise().gfx_words = std::move(snapshot);
                // Tasks start suspended: the nested body (and its scan) runs on this resume.
                g_dcb_depth = dcb_depth + 1;
                RESUME_GFX(task);
                g_dcb_depth = dcb_depth;

                while (!task.handle.done()) {
                    YIELD_GFX();
                    RESUME_GFX(task);
                }
                task.handle.destroy();
                break;
            }
            case PM4ItOpcode::IncrementDeCounter: {
                ++cblock.de_count;
                break;
            }
            case PM4ItOpcode::WaitOnCeCounter: {
                while (cblock.ce_count <= cblock.de_count && ce_task.handle &&
                       !ce_task.handle.done()) {
                    RESUME_GFX(ce_task);
                }
                break;
            }
            case PM4ItOpcode::PfpSyncMe: {
                break;
            }
            case PM4ItOpcode::StrmoutBufferUpdate: {
                const auto* strmout = reinterpret_cast<const PM4CmdStrmoutBufferUpdate*>(header);
                LOG_WARNING(Render_Vulkan,
                            "Unimplemented IT_STRMOUT_BUFFER_UPDATE, update_memory = {}, "
                            "source_select = {}, buffer_select = {}",
                            strmout->update_memory.Value(),
                            magic_enum::enum_name(strmout->source_select.Value()),
                            strmout->buffer_select.Value());
                break;
            }
            case PM4ItOpcode::GetLodStats: {
                LOG_WARNING(Render_Vulkan, "Unimplemented IT_GET_LOD_STATS");
                break;
            }
            case PM4ItOpcode::PredExec: {
                // Not implemented: the controlled region executes. Draws inside it are still
                // wrapped in conditional rendering from the active predicate.
                break;
            }
            case PM4ItOpcode::CondExec: {
                const auto* cond_exec = reinterpret_cast<const PM4CmdCondExec*>(header);
                if (ShouldSkipCondExec(*cond_exec)) {
                    dcb = NextPacket(dcb,
                                     header->type3.NumWords() + 1 + cond_exec->exec_count.Value());
                    continue;
                }
                break;
            }
            default:
                UNREACHABLE_MSG("Unknown PM4 type 3 opcode {:#x} with count {}",
                                static_cast<u32>(opcode), count);
            }
            dcb = NextPacket(dcb, header->type3.NumWords() + 1);
            break;
        }
    }

    if (ce_task.handle) {
        while (!ce_task.handle.done()) {
            RESUME_GFX(ce_task);
        }
        ce_task.handle.destroy();
    }

    if (rasterizer && seq != NoSeq) {
        rasterizer->RetireSubmission(); // prepared draws live until the recording thread is past
    }
    if (draw_prep) {
        draw_prep->EndSubmission();
    }
    if (seq != NoSeq && Gow3Stats::enabled) {
        Gow3Stats::submissions.fetch_add(1, std::memory_order_relaxed);
#ifndef _WIN32 // gow3: per-thread rusage statistics are Linux-only
        if (rusage usage{}; getrusage(RUSAGE_THREAD, &usage) == 0) {
            Gow3Stats::gpu_user_us.store(u64(usage.ru_utime.tv_sec) * 1000000 + usage.ru_utime.tv_usec,
                                       std::memory_order_relaxed);
            Gow3Stats::gpu_sys_us.store(u64(usage.ru_stime.tv_sec) * 1000000 + usage.ru_stime.tv_usec,
                                      std::memory_order_relaxed);
            Gow3Stats::gpu_invol_switches.store(usage.ru_nivcsw, std::memory_order_relaxed);
            Gow3Stats::gpu_vol_switches.store(usage.ru_nvcsw, std::memory_order_relaxed);
            Gow3Stats::gpu_minor_faults.store(usage.ru_minflt, std::memory_order_relaxed);
        }
#ifdef __ANDROID__
        // Attribute command-thread CPU time to the CPU observed at each submission boundary.
        // This is a low-rate residency sample, not a claim about total core utilization.
        if (Gow3Stats::enabled) {
            static thread_local std::uint64_t last_cpu_ns = 0;
            timespec sample{};
            if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &sample) == 0) {
                const std::uint64_t now_ns = std::uint64_t(sample.tv_sec) * 1000000000ull +
                                             std::uint64_t(sample.tv_nsec);
                const int core = sched_getcpu();
                if (last_cpu_ns && now_ns >= last_cpu_ns) {
                    const std::uint64_t delta = now_ns - last_cpu_ns;
                    if (core >= 0 && core < static_cast<int>(Gow3Stats::gpu_core_ns.size())) {
                        Gow3Stats::gpu_core_ns[core].fetch_add(delta, std::memory_order_relaxed);
                    } else {
                        Gow3Stats::gpu_core_unmapped_ns.fetch_add(delta, std::memory_order_relaxed);
                    }
                    Gow3Stats::gpu_core_samples.fetch_add(1, std::memory_order_relaxed);
                }
                last_cpu_ns = now_ns;
            }
        }
#endif
#endif
    }

    FIBER_EXIT;
}

template <bool is_indirect>
Liverpool::Task Liverpool::ProcessCompute(std::span<const u32> acb, u32 vqid) {
    FIBER_ENTER(acb_task_name[vqid]);
    auto& queue = asc_queues[{vqid}];

    struct IndirectPatch {
        const PM4Header* header;
        VAddr indirect_addr;
    };
    boost::container::small_vector<IndirectPatch, 4> indirect_patches;

    auto base_addr = reinterpret_cast<VAddr>(acb.data());
    size_t acb_size = acb.size_bytes();
    while (!acb.empty()) {
        ProcessCommands();
        if (rasterizer) {
            rasterizer->DrainDrawPipe(Vulkan::DrawPipe::ReasonCompute); // gow3: compute work uses the caches
        }

        auto* header = reinterpret_cast<const PM4Header*>(acb.data());
        u32 next_dw_off = header->type3.NumWords() + 1;

        // Type 2 is a single padding word regardless of its unused count bits.
        // A ring packet may be split across more than two doorbells. Never
        // consume a partial direct packet from an indirect command stream.
        if (header->type == 2) next_dw_off = 1;
        if constexpr (!is_indirect) {
            if (queue.tmp_dwords || next_dw_off > acb.size()) [[unlikely]] {
                if (queue.tmp_dwords)
                    header = reinterpret_cast<const PM4Header*>(queue.tmp_packet.data());
                const u32 total = header->type3.NumWords() + 1;
                if (!queue.tmp_dwords) queue.tmp_packet.resize(total);
                const u32 take = std::min<u32>(total - queue.tmp_dwords, acb.size());
                std::memcpy(queue.tmp_packet.data() + queue.tmp_dwords, acb.data(), take * sizeof(u32));
                queue.tmp_dwords += take;
                if (queue.tmp_dwords < total) {
                    *queue.read_addr = (*queue.read_addr + take) % queue.ring_size_dw;
                    break;
                }
                header = reinterpret_cast<const PM4Header*>(queue.tmp_packet.data());
                queue.tmp_dwords = 0;
                next_dw_off = take;
            }
        } else if (next_dw_off > acb.size()) {
            std::fprintf(stderr, "TLOU2 truncated compute IB words=%u available=%zu\n", next_dw_off, acb.size());
            break;
        }

        if (header->type == 2) {
            // Type-2 packet are used for padding purposes
            next_dw_off = 1;
            acb = NextPacket(acb, next_dw_off);
            if constexpr (!is_indirect) {
                *queue.read_addr += next_dw_off;
                *queue.read_addr %= queue.ring_size_dw;
            }
            continue;
        }

        if (header->type != 3) {
            // No other types of packets were spotted so far
            std::fprintf(stderr, "TLOU2 invalid compute packet queue=%u indirect=%d raw=%08x remaining=%zu\n",
                         vqid, int(is_indirect), *reinterpret_cast<const u32*>(header), acb.size());
            UNREACHABLE_MSG("Invalid PM4 type {}", header->type.Value());
        }

        const PM4ItOpcode opcode = header->type3.opcode;

        // Draw predication belongs to the graphics queue; compute queue packets execute as-is.
        packet_predicated = false;

        const auto* it_body = reinterpret_cast<const u32*>(header) + 1;
        switch (opcode) {
        case PM4ItOpcode::Nop: {
            const auto* nop = reinterpret_cast<const PM4CmdNop*>(header);
            break;
        }
        case PM4ItOpcode::IndirectBuffer: {
            const auto* indirect_buffer = reinterpret_cast<const PM4CmdIndirectBuffer*>(header);
            if (header->type3.NumWords() + 1u < sizeof(PM4CmdIndirectBuffer) / sizeof(u32)) {
                std::fprintf(stderr, "TLOU2 short compute IB\n");
                break;
            }
            const auto* target = indirect_buffer->Address<const u32>();
            const size_t words = indirect_buffer->ib_size.Value();
            if (!target || !words) break;
            if constexpr (is_indirect) {
                // The hardware ring still advances by the original packet size.
                // Preserve guest addresses for self-patching DMA and REWIND.
                if (Shader::Tlou2::Enabled() && indirect_buffer->chain) {
                    static unsigned transitions{};
                    if (++transitions <= 4)
                        std::fprintf(stderr, "TLOU2 IB chain compute #%u words=%zu\n", transitions, words);
                    acb = {target, words};
                    base_addr = reinterpret_cast<VAddr>(acb.data());
                    acb_size = acb.size_bytes();
                    indirect_patches.clear();
                    continue;
                }
            }
            auto task = ProcessCompute<true>({target, words}, vqid);
            RESUME_ASC(task, vqid);

            while (!task.handle.done()) {
                YIELD_ASC(vqid);
                RESUME_ASC(task, vqid);
            }
            task.handle.destroy();
            break;
        }
        case PM4ItOpcode::DmaData: {
            ++TlouWaitProgress::producer_epoch;
            const auto* dma_data = reinterpret_cast<const PM4DmaData*>(header);
            if (dma_data->dst_addr_lo == 0x3022C || !rasterizer) {
                break;
            }
            ASSERT(dma_data->command.das == 0);
            if (dma_data->src_sel == DmaDataSrc::Data && dma_data->dst_sel == DmaDataDst::Gds) {
                rasterizer->FillBuffer(dma_data->dst_addr_lo, dma_data->NumBytes(), dma_data->data,
                                       true);
            } else if ((dma_data->src_sel == DmaDataSrc::Memory ||
                        dma_data->src_sel == DmaDataSrc::MemoryUsingL2) &&
                       dma_data->dst_sel == DmaDataDst::Gds) {
                rasterizer->CopyBuffer(dma_data->dst_addr_lo, dma_data->SrcAddress<VAddr>(),
                                       dma_data->NumBytes(), true, false);
            } else if (dma_data->src_sel == DmaDataSrc::Data &&
                       (dma_data->dst_sel == DmaDataDst::Memory ||
                        dma_data->dst_sel == DmaDataDst::MemoryUsingL2)) {
                rasterizer->FillBuffer(dma_data->DstAddress<VAddr>(), dma_data->NumBytes(),
                                       dma_data->data, false);
            } else if (dma_data->src_sel == DmaDataSrc::Gds &&
                       (dma_data->dst_sel == DmaDataDst::Memory ||
                        dma_data->dst_sel == DmaDataDst::MemoryUsingL2)) {
                rasterizer->CopyBuffer(dma_data->DstAddress<VAddr>(), dma_data->src_addr_lo,
                                       dma_data->NumBytes(), false, true);
            } else if ((dma_data->src_sel == DmaDataSrc::Memory ||
                        dma_data->src_sel == DmaDataSrc::MemoryUsingL2) &&
                       (dma_data->dst_sel == DmaDataDst::Memory ||
                        dma_data->dst_sel == DmaDataDst::MemoryUsingL2)) {
                const u32 num_bytes = dma_data->NumBytes();
                const VAddr src_addr = dma_data->SrcAddress<VAddr>();
                const VAddr dst_addr = dma_data->DstAddress<VAddr>();
                const PM4Header* header =
                    reinterpret_cast<const PM4Header*>(dst_addr - sizeof(PM4Header));
                if (dst_addr >= base_addr && dst_addr < base_addr + acb_size &&
                    num_bytes == sizeof(PM4CmdDispatchIndirect::GroupDimensions) &&
                    header->type == 3 && header->type3.opcode == PM4ItOpcode::DispatchDirect) {
                    indirect_patches.emplace_back(header, src_addr);
                } else {
                    rasterizer->CopyBuffer(dst_addr, src_addr, num_bytes, false, false);
                }
            } else {
                UNREACHABLE_MSG("WriteData src_sel = {}, dst_sel = {}", u32(dma_data->src_sel),
                                u32(dma_data->dst_sel));
            }
            break;
        }
        case PM4ItOpcode::AcquireMem: {
            break;
        }
        case PM4ItOpcode::Rewind: {
            if (!rasterizer) {
                break;
            }
            const PM4CmdRewind* rewind = reinterpret_cast<const PM4CmdRewind*>(header);
            while (!rewind->Valid()) {
                YIELD_ASC(vqid);
            }
            break;
        }
        case PM4ItOpcode::SetShReg: {
            const auto* set_data = reinterpret_cast<const PM4CmdSetData*>(header);
            const auto set_size = (header->type3.NumWords() - 1) * sizeof(u32);

            if (set_data->reg_offset >= 0x200 &&
                set_data->reg_offset <= (0x200 + sizeof(ComputeProgram) / 4)) {
                ASSERT(set_size <= sizeof(ComputeProgram));
                auto* addr = reinterpret_cast<u32*>(&mapped_queues[vqid + 1].cs_state) +
                             (set_data->reg_offset - 0x200);
                std::memcpy(addr, header + 2, set_size);
            } else {
                std::memcpy(&regs.reg_array[Regs::ShRegWordOffset + set_data->reg_offset],
                            header + 2, set_size);
                // gow3: interleaves with the graphics stream at an unpredictable point, so
                // draw-preparation workers cannot reproduce it: make their checksums differ.
                gfx_reg_checksum = HashRegisterPacket(gfx_reg_checksum ^ 0xA5C0A5C0A5C0ull,
                                                      reinterpret_cast<const u32*>(header),
                                                      header->type3.NumWords() + 1);
            }
            break;
        }
        case PM4ItOpcode::SetQueueReg: {
            const auto* set_data = reinterpret_cast<const PM4CmdSetQueueReg*>(header);
            GowGraphicsLog::packets.fetch_add(1, std::memory_order_relaxed);
            static std::atomic<unsigned> repeated{};
            if (set_data->vqid.Value() == 4 && set_data->reg_offset.Value() == 0xb &&
                repeated.fetch_add(1, std::memory_order_relaxed) >= 2) break;
            LOG_WARNING(Render, "Encountered compute SetQueueReg: vqid = {}, reg_offset = {:#x}",
                        set_data->vqid.Value(), set_data->reg_offset.Value());
            break;
        }
        case PM4ItOpcode::DispatchDirect: {
            ++TlouWaitProgress::producer_epoch;
            const auto* dispatch_direct = reinterpret_cast<const PM4CmdDispatchDirect*>(header);
            if (auto it = std::ranges::find(indirect_patches, header, &IndirectPatch::header);
                it != indirect_patches.end()) {
                const auto size = sizeof(PM4CmdDispatchIndirect::GroupDimensions);
                rasterizer->DispatchIndirect(it->indirect_addr, 0, size);
                break;
            }
            auto& cs_program = GetCsRegs();
            cs_program.dim_x = dispatch_direct->dim_x;
            cs_program.dim_y = dispatch_direct->dim_y;
            cs_program.dim_z = dispatch_direct->dim_z;
            cs_program.dispatch_initiator = dispatch_direct->dispatch_initiator;
            if (DebugState.DumpingCurrentReg()) {
                DebugState.PushRegsDumpCompute(base_addr, reinterpret_cast<uintptr_t>(header),
                                               cs_program);
            }
            if (!rasterizer || (cs_program.dispatch_initiator & 1) == 0) {
                break;
            }
            const auto cmd_address = reinterpret_cast<const void*>(header);
            rasterizer->ScopeMarker("asc[{}]:{}:DispatchDirect",
                                    fmt::make_format_args(vqid, cmd_address),
                                    [&] { rasterizer->DispatchDirect(); });
            break;
        }
        case PM4ItOpcode::DispatchIndirect: {
            ++TlouWaitProgress::producer_epoch;
            const auto* dispatch_indirect =
                reinterpret_cast<const PM4CmdDispatchIndirectMec*>(header);
            auto& cs_program = GetCsRegs();
            const auto ib_address = dispatch_indirect->Address<VAddr>();
            const auto size = sizeof(PM4CmdDispatchIndirect::GroupDimensions);
            if (DebugState.DumpingCurrentReg()) {
                DebugState.PushRegsDumpCompute(base_addr, reinterpret_cast<uintptr_t>(header),
                                               cs_program);
            }
            if (!rasterizer || (cs_program.dispatch_initiator & 1) == 0) {
                break;
            }
            const auto cmd_address = reinterpret_cast<const void*>(header);
            rasterizer->ScopeMarker("asc[{}]:{}:DispatchIndirect",
                                    fmt::make_format_args(vqid, cmd_address),
                                    [&] { rasterizer->DispatchIndirect(ib_address, 0, size); });
            break;
        }
        case PM4ItOpcode::WriteData: {
            // gow3: copies deferred to the recording thread precede writes the guest sees, and
            // so do graphics fences deferred to it (the pipe was drained before this packet).
            if (rasterizer) {
                rasterizer->WaitHostCopies();
                rasterizer->WaitDeferredSignals();
            }
            const auto* write_data = reinterpret_cast<const PM4CmdWriteData*>(header);
            ASSERT(write_data->dst_sel.Value() == 2 || write_data->dst_sel.Value() == 5);
            const u32 data_size = (header->type3.count.Value() - 2) * 4;
            if (!write_data->wr_one_addr.Value()) {
                std::memcpy(write_data->Address<void*>(), write_data->data, data_size);
                if (Shader::Tlou2::Enabled() && data_size)
                    tlou_labels.Write(write_data->Address<VAddr>(),data_size,write_data->data[0],vqid+1,"write");
            } else {
                UNREACHABLE();
            }
            break;
        }
        case PM4ItOpcode::MemSemaphore: {
            // Keep the command immutable across yields. The counter itself stays live.
            if (header->type3.NumWords() != 2) {
                std::fprintf(stderr, "TLOU2 malformed semaphore queue=compute words=%u\n",
                             unsigned(header->type3.NumWords() + 1));
                break;
            }
            const auto sem = *reinterpret_cast<const PM4CmdMemSemaphore*>(header);
            auto* counter = sem.Address<u64*>();
            if (sem.IsSignaling()) {
                SignalSemaphore(counter, sem.signal_type == PM4CmdMemSemaphore::SignalType::Write);
            } else {
                unsigned polls = 0;
                while (!TryConsumeSemaphore(counter)) {
                    if (!polls++ && rasterizer) rasterizer->Flush();
                    if (polls == 4096)
                        std::fprintf(stderr, "TLOU2 semaphore pending queue=compute addr=%#llx\n",
                                     static_cast<unsigned long long>(sem.Address<VAddr>()));
                    if (num_commands) ProcessCommands();
                    if ((polls & 63u) == 0 && ready_queues.Only(curr_qid))
                        std::this_thread::sleep_for(std::chrono::microseconds(50));
                    YIELD_ASC(vqid);
                }
                static std::atomic<unsigned> consumed{};
                if (consumed.fetch_add(1, std::memory_order_relaxed) < 8)
                    std::fprintf(stderr, "TLOU2 semaphore acquired queue=%u polls=%u\n", vqid, polls);
            }
            break;
        }
        case PM4ItOpcode::WaitRegMem: {
            if (Shader::Tlou2::Enabled()) {
                // A flip command can arrive after Only(GfxQueueId) was checked.
                // Return to ProcessCommands while blocked, including for video labels.
                if (header->type3.NumWords() + 1u < sizeof(PM4CmdWaitRegMem) / sizeof(u32)) {
                    std::fprintf(stderr, "TLOU2 short compute WAIT_REG_MEM\n");
                    break;
                }
                // Freeze the instruction across yields. Only the polled label is live.
                const auto packet = *reinterpret_cast<const PM4CmdWaitRegMem*>(header);
                if (rasterizer && !rasterizer->DrawPipeIdle())
                    rasterizer->DrainDrawPipe(static_cast<u32>(opcode));
                TlouWaitProgress progress;
                const bool video = vo_port && vo_port->IsVoLabel(packet.Address<u64*>());
                while (!progress.Ready(packet, regs.reg_array, video)) {
                    progress.Poll("compute", packet, rasterizer);
                    // Six queues may all be waiting on the same CPU producer.
                    // Once stalled, yield host time even if another queue is ready.
                    if (!num_commands && progress.polls >= 4096 && !(progress.polls & 63u) &&
                        (ready_queues.Only(curr_qid) || progress.polls >= 8192)) {
                        std::this_thread::sleep_for(std::chrono::microseconds(50));
                    }
                    YIELD_ASC(vqid);
                }
                break;
            }
            // Generic WAIT_REG_MEM path.
            const auto* wait_reg_mem = reinterpret_cast<const PM4CmdWaitRegMem*>(header);
            ASSERT(wait_reg_mem->engine.Value() == PM4CmdWaitRegMem::Engine::Me);
            while (!wait_reg_mem->Test(regs.reg_array)) {
                YIELD_ASC(vqid);
            }
            break;
        }
        case PM4ItOpcode::ReleaseMem: {
            // gow3: copies deferred to the recording thread precede writes the guest sees, and
            // so do graphics fences deferred to it (the pipe was drained before this packet).
            if (rasterizer) {
                const auto packet = *reinterpret_cast<const PM4CmdReleaseMem*>(header);
                if (Shader::Tlou2::OrderedFences() &&
                    packet.data_sel.Value() != DataSelect::GdsMemStore) {
                    rasterizer->ProcessDownloadImages();
                    const auto token=BeginLabel(*rasterizer,packet.Address<VAddr>(),
                        FenceBytes(packet.data_sel.Value()),vqid+1,"release");
                    rasterizer->SignalAfterGpu([packet, pipe=queue.pipe_id,token] {
                        packet.SignalFence([pipe] {
                            Platform::IrqC::Instance()->Signal(static_cast<Platform::InterruptId>(pipe));
                        }, [](VAddr,u16,u16) { UNREACHABLE(); }, [token](void* dst,u64 value,u32 bytes) {
                            if (!Core::Memory::Instance()->TryWriteBacking(dst,&value,bytes))
                                std::memcpy(dst,&value,bytes);
                            tlou_labels.Complete(token,value);
                        });
                    });
                    break;
                }
                rasterizer->WaitHostCopies();
                rasterizer->WaitDeferredSignals();
            }
            const auto* release_mem = reinterpret_cast<const PM4CmdReleaseMem*>(header);
            if (rasterizer) {
                rasterizer->ProcessDownloadImages();
            }
            release_mem->SignalFence(
                [pipe_id = queue.pipe_id] {
                    Platform::IrqC::Instance()->Signal(static_cast<Platform::InterruptId>(pipe_id));
                },
                [this](VAddr dst, u16 gds_index, u16 num_dwords) {
                    rasterizer->CopyBuffer(dst, gds_index, num_dwords * sizeof(u32), false, true);
                });
            break;
        }
        case PM4ItOpcode::EventWrite: {
            // const auto* event = reinterpret_cast<const PM4CmdEventWrite*>(header);
            break;
        }
        case PM4ItOpcode::PredExec: {
            // Compute-queue predication is not implemented; execute the region.
            LOG_WARNING(Render, "Compute IT_PRED_EXEC ignored; executing region");
            break;
        }
        case PM4ItOpcode::CondExec: {
            const auto* cond_exec = reinterpret_cast<const PM4CmdCondExec*>(header);
            if (ShouldSkipCondExec(*cond_exec)) {
                next_dw_off += cond_exec->exec_count.Value();
            }
            break;
        }
        default:
            UNREACHABLE_MSG("Unknown PM4 type 3 opcode {:#x} with count {}",
                            static_cast<u32>(opcode), header->type3.NumWords());
        }

        acb = NextPacket(acb, next_dw_off);

        if constexpr (!is_indirect) {
            *queue.read_addr += next_dw_off;
            *queue.read_addr %= queue.ring_size_dw;
        }
    }

    FIBER_EXIT;
}

Liverpool::CmdBuffer Liverpool::CopyCmdBuffers(std::span<const u32> dcb, std::span<const u32> ccb) {
    auto& queue = mapped_queues[GfxQueueId];
    ASSERT_MSG(queue.dcb_buffer.capacity() >= queue.dcb_buffer_offset + dcb.size(),
               "dcb copy buffer out of reserved space");
    ASSERT_MSG(queue.ccb_buffer.capacity() >= queue.ccb_buffer_offset + ccb.size(),
               "ccb copy buffer out of reserved space");

    queue.dcb_buffer.resize(
        std::max(queue.dcb_buffer.size(), queue.dcb_buffer_offset + dcb.size()));
    queue.ccb_buffer.resize(
        std::max(queue.ccb_buffer.size(), queue.ccb_buffer_offset + ccb.size()));

    const u32 prev_dcb_buffer_offset = queue.dcb_buffer_offset;
    const u32 prev_ccb_buffer_offset = queue.ccb_buffer_offset;
    if (!dcb.empty()) {
        std::memcpy(queue.dcb_buffer.data() + queue.dcb_buffer_offset, dcb.data(),
                    dcb.size_bytes());
        queue.dcb_buffer_offset += dcb.size();
        dcb = std::span<const u32>{queue.dcb_buffer.begin() + prev_dcb_buffer_offset,
                                   queue.dcb_buffer.begin() + queue.dcb_buffer_offset};
    }

    if (!ccb.empty()) {
        std::memcpy(queue.ccb_buffer.data() + queue.ccb_buffer_offset, ccb.data(),
                    ccb.size_bytes());
        queue.ccb_buffer_offset += ccb.size();
        ccb = std::span<const u32>{queue.ccb_buffer.begin() + prev_ccb_buffer_offset,
                                   queue.ccb_buffer.begin() + queue.ccb_buffer_offset};
    }

    return std::make_pair(dcb, ccb);
}

void Liverpool::SubmitGfx(std::span<const u32> dcb, std::span<const u32> ccb) {
    ++TlouProgress::gfx;
    auto& queue = mapped_queues[GfxQueueId];

    const auto original = dcb;
    std::unique_ptr<u32[]> owned;
    if (EmulatorSettings.IsCopyGpuBuffers() && (!dcb.empty() || !ccb.empty())) {
        const size_t words = dcb.size() + ccb.size();
        owned.reset(new u32[words]);
        if (!dcb.empty()) std::memcpy(owned.get(), dcb.data(), dcb.size_bytes());
        if (!ccb.empty()) std::memcpy(owned.get() + dcb.size(), ccb.data(), ccb.size_bytes());
        dcb = std::span<const u32>{owned.get(), dcb.size()};
        ccb = std::span<const u32>{owned.get() + dcb.size(), ccb.size()};
    }

    // The copy for the draw preparation workers is made before taking the queue lock, which
    // the GPU thread needs to pick up work.
    auto* draw_prep = rasterizer ? &rasterizer->GetDrawPreparation() : nullptr;
    auto prep_submission = draw_prep ? draw_prep->Build(dcb) : nullptr;
    std::scoped_lock queue_lock{queue.m_access};
    {
        // Numbering, enqueueing and queueing under one lock keep the three orders identical.
        u64 seq = NoSeq;
        if (draw_prep) {
            seq = gfx_submit_seq++;
            draw_prep->Enqueue(seq, std::move(prep_submission));
        }
        auto task = ProcessGraphics(dcb, ccb, seq,
            owned && Shader::Tlou2::Enabled() ? original : std::span<const u32>{});
        task.handle.promise().gfx_words = std::move(owned);
        queue.submits.emplace(task.handle);
    }

    std::scoped_lock lk{submit_mutex};
    ++gfx_submitted;
    const bool wake = num_submits.fetch_add(1) == 0;
    ready_queues.Publish(GfxQueueId);
    work_retired = false;
    if (wake) submit_cv.notify_one();
}

void Liverpool::SubmitAsc(u32 gnm_vqid, std::span<const u32> acb) {
    ++TlouProgress::compute;
    ASSERT_MSG(gnm_vqid > 0 && gnm_vqid < NumTotalQueues, "Invalid virtual ASC queue index");
    auto& queue = mapped_queues[gnm_vqid];

    const auto vqid = gnm_vqid - 1;
    const auto& task = ProcessCompute(acb, vqid);
    std::scoped_lock queue_lock{queue.m_access};
    queue.submits.emplace(task.handle);

    std::scoped_lock lk{submit_mutex};
    const bool wake = num_submits.fetch_add(1) == 0;
    ready_queues.Publish(gnm_vqid);
    if (Shader::Tlou2::Enabled()) compute_arrived.store(true, std::memory_order_release);
    work_retired = false;
    if (wake) submit_cv.notify_one();
}

} // namespace AmdGpu

extern "C" __attribute__((visibility("default"))) unsigned long long tlou2_boot_tick() {
    // Restrict the driver-stall guard to early boot.
    return TlouProgress::presented.load() < 120 ? TlouProgress::submitted.load() : 0;
}

extern "C" __attribute__((visibility("default"))) void tlou2_report_progress() {
    using namespace TlouProgress;
    std::fprintf(stderr, "TLOU2 state phase=%s gfx=%llu compute=%llu boundary=%llu vk_enter=%llu vk_return=%llu flips_prepared=%llu presented=%llu\n",
        stage.load(), gfx.load(), compute.load(), retired.load(), submitted.load(), returned.load(),
        prepared.load(), presented.load());
}
