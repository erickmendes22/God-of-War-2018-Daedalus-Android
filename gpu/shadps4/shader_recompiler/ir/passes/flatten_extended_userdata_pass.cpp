// SPDX-FileCopyrightText: Copyright 2024-2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <unordered_map>
#include "tlou2_lights.h"
#include "tlou2_srt_range.h"
#include "tlou2_scalar_table.h"
#include "shader_recompiler/ir/passes/resource_pass.h"
#include "tlou2_phi.h"
#include "tlou2_split.h"
#include "shader_recompiler/tlou2_gpu.h"
#include <cstdio>
#include "video_core/gow_graphics_log.h"
#include <boost/container/flat_map.hpp>
#include <cstring>
#include <queue>
#include "common/arch.h"
#ifdef ARCH_X86_64
#include <mutex>
#include <xbyak/xbyak.h>
#include <xbyak/xbyak_util.h>
#else
#include <atomic>
#include <vector>
#include <memory>
#include <mutex>
#include <cstdlib>
#ifdef ARCH_ARM64
#include <sys/mman.h>
#include <unistd.h>
#endif
#include "shader_recompiler/ir/passes/srt_arm64.h"
#include "../../../../../src/runtime.h"
#endif
#include "common/decoder.h"
#include "common/io_file.h"
#include "common/logging/log.h"
#include "common/path_util.h"
#include "common/signal_context.h"
#include "core/emulator_settings.h"
#include "core/memory.h"
#include "core/signals.h"
#include "shader_recompiler/info.h"
#include "shader_recompiler/ir/ir_emitter.h"
#include "shader_recompiler/ir/opcodes.h"
#include "shader_recompiler/ir/passes/srt.h"
#include "shader_recompiler/ir/program.h"
#include "shader_recompiler/ir/reg.h"
#include "shader_recompiler/ir/srt_gvn_table.h"
#include "shader_recompiler/ir/value.h"

#ifdef ARCH_X86_64

using namespace Xbyak::util;

static Xbyak::CodeGenerator g_srt_codegen(32_MB);
static const u8* g_srt_codegen_start = nullptr;
// gow3: the shader compiler and the background cache warm-up append walkers from different
// threads.
static std::mutex g_srt_codegen_mutex;

namespace Shader {

PFN_SrtWalker RegisterWalkerCode(const u8* ptr, size_t size) {
    std::scoped_lock lock{g_srt_codegen_mutex};
    const auto func_addr = (PFN_SrtWalker)g_srt_codegen.getCurr();
    g_srt_codegen.db(ptr, size);
    g_srt_codegen.ready();
    return func_addr;
}

} // namespace Shader

namespace {

static void DumpSrtProgram(const Shader::Info& info, const u8* code, size_t codesize) {
    using namespace Common::FS;

    const auto dump_dir = GetUserPath(PathType::ShaderDir) / "dumps";
    if (!std::filesystem::exists(dump_dir)) {
        std::filesystem::create_directories(dump_dir);
    }
    const auto filename = fmt::format("{}_{:#018x}.srtprogram.txt", info.hw_stage, info.pgm_hash);
    const auto file = IOFile{dump_dir / filename, FileAccessMode::Create, FileType::TextFile};

    u64 address = reinterpret_cast<u64>(code);
    u64 code_end = address + codesize;
    ZydisDecodedInstruction instruction;
    ZydisDecodedOperand operands[ZYDIS_MAX_OPERAND_COUNT];
    ZyanStatus status = ZYAN_STATUS_SUCCESS;
    while (address < code_end && ZYAN_SUCCESS(Common::Decoder::Instance()->decodeInstruction(
                                     instruction, operands, reinterpret_cast<void*>(address)))) {
        std::string s =
            Common::Decoder::Instance()->disassembleInst(instruction, operands, address);
        s += "\n";
        file.WriteString(s);
        address += instruction.length;
    }
}

static bool SrtWalkerSignalHandler(void* context, void* fault_address) {
    // Only handle if the fault address is within the SRT code range
    const u8* code_start = g_srt_codegen_start;
    const u8* code_end = code_start + g_srt_codegen.getSize();
    const void* code = Common::GetRip(context);
    if (code < code_start || code >= code_end) {
        return false; // Not in SRT code range
    }

    // Patch instruction to zero register
    ZydisDecodedInstruction instruction;
    ZydisDecodedOperand operands[ZYDIS_MAX_OPERAND_COUNT];
    ZyanStatus status = Common::Decoder::Instance()->decodeInstruction(instruction, operands,
                                                                       const_cast<void*>(code), 15);

    ASSERT(ZYAN_SUCCESS(status) && instruction.mnemonic == ZYDIS_MNEMONIC_MOV &&
           operands[0].type == ZYDIS_OPERAND_TYPE_REGISTER &&
           operands[1].type == ZYDIS_OPERAND_TYPE_MEMORY);

    size_t len = instruction.length;
    const size_t patch_size = 3;
    u8* code_patch = const_cast<u8*>(reinterpret_cast<const u8*>(code));

    // We can only encounter rdi or r10d as the first operand in a
    // fault memory access for SRT walker.
    switch (operands[0].reg.value) {
    case ZYDIS_REGISTER_RDI:
        // mov rdi, [rdi + (off_dw << 2)] -> xor rdi, rdi
        code_patch[0] = 0x48;
        code_patch[1] = 0x31;
        code_patch[2] = 0xFF;
        break;
    case ZYDIS_REGISTER_R10D:
        // mov r10d, [rdi + (off_dw << 2)] -> xor r10d, r10d
        code_patch[0] = 0x45;
        code_patch[1] = 0x31;
        code_patch[2] = 0xD2;
        break;
    default:
        UNREACHABLE_MSG("Unsupported register for SRT walker patch");
        return false;
    }

    // Fill nops
    memset(code_patch + patch_size, 0x90, len - patch_size);

    LOG_WARNING(Render_Recompiler, "Patched SRT walker at {}, fault address {}", code,
                fault_address);

    return true;
}

#else

namespace {
using namespace Shader::Arm64Srt;
} // namespace

namespace Shader {

struct NativeSrtCode {
    using Function = void (*)(const u32*, u32*);
    Function function{};
    std::atomic<bool> enabled{true};
    void* mapping = nullptr;
    size_t size{};
    ~NativeSrtCode() {
#ifdef ARCH_ARM64
        if (mapping) munmap(mapping, size);
#endif
    }
};

static NativeSrtCode* CompileNativeSrt(std::span<const u32> program) {
#ifdef ARCH_ARM64
    static const bool enabled = [] {
        const char* value = std::getenv("GOW3_SRT_NATIVE");
        return !value || value[0] != '0';
    }();
    if (!enabled) return nullptr;
    const auto code = Arm64Srt::Compile(program);
    if (code.empty()) return nullptr;
    const long page = sysconf(_SC_PAGESIZE);
    if (page <= 0) return nullptr;
    auto native = std::make_unique<NativeSrtCode>();
    native->size = (code.size() * sizeof(u32) + size_t(page) - 1) & ~(size_t(page) - 1);
    native->mapping = mmap(nullptr, native->size, PROT_READ | PROT_WRITE,
                           MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (native->mapping == MAP_FAILED) { native->mapping = nullptr; return nullptr; }
    std::memcpy(native->mapping, code.data(), code.size() * sizeof(u32));
    auto* begin = static_cast<char*>(native->mapping);
    __builtin___clear_cache(begin, begin + native->size);
    if (mprotect(native->mapping, native->size, PROT_READ | PROT_EXEC)) return nullptr;
    native->function = reinterpret_cast<NativeSrtCode::Function>(native->mapping);
    static std::mutex mutex;
    static std::vector<std::unique_ptr<NativeSrtCode>> mappings;
    std::scoped_lock lock{mutex};
    auto* result = native.get();
    mappings.push_back(std::move(native));
    return result;
#else
    (void)program;
    return nullptr;
#endif
}

struct SrtProgram {
    std::vector<u32> words;
    NativeSrtCode* native{};
};

const void* SrtProgramCode(const SrtProgram* program) {
    return program ? program->words.data() : nullptr;
}

void RunSrtWalker(SrtProgram* stored, const u32* user_data, u32* flat) {
    const auto* program = stored->words.data();
    auto* native = stored->native;
    if (!Shader::Tlou2::SrtScope::current && native && native->enabled.load(std::memory_order_relaxed)) {
        // Use the runtime's existing fault boundary. A fault retries with the interpreter,
        // which zeros just the failing operation and retains the original cache bytecode.
        sigjmp_buf* const previous = runtime_fault_recover;
        sigjmp_buf recover;
        if (sigsetjmp(recover, 0) == 0) {
            runtime_fault_recover = &recover;
            native->function(user_data, flat);
            runtime_fault_recover = previous;
            return;
        }
        runtime_fault_recover = previous;
        native->enabled.store(false, std::memory_order_relaxed);
    }
    RunSrtProgram(program, user_data, flat);
}


PFN_SrtWalker RegisterWalkerCode(const u8* ptr, size_t size) {
    u32 magic = 0;
    if (size < 8 || size % 4 != 0 ||
        (std::memcpy(&magic, ptr, sizeof(magic)), magic != SrtMagic)) {
        LOG_ERROR(Render_Recompiler, "SRT walker in shader cache is not an SRT program");
        return {};
    }
    auto program = std::make_unique<SrtProgram>();
    program->words.resize(size / sizeof(u32));
    std::memcpy(program->words.data(), ptr, size);
    program->native = CompileNativeSrt(program->words);
    static std::mutex mutex;
    static std::vector<std::unique_ptr<SrtProgram>> programs;
    std::scoped_lock lock{mutex};
    auto* result = program.get();
    programs.push_back(std::move(program));
    return SrtWalker{result};
}

// Only walkers that failed native execution or lack native code take this path.
// A bad address belongs to one invocation. Keep the shared bytecode immutable.
template<class T>
static T ReadSrtWord(const u8* base, u32 offset, bool root = false) {
    if (!base) {
        GowGraphicsLog::srtNull.fetch_add(1, std::memory_order_relaxed);
        return 0;
    }
    if (root && (u64(offset) + sizeof(T) > NUM_USER_DATA_REGS * sizeof(u32))) return 0;
    T word{};
    if (!root && Shader::Tlou2::SrtScope::TrySnapshot(
            reinterpret_cast<uintptr_t>(base)+offset,&word,sizeof(T))) return word;
    if (!root && !Shader::Tlou2::SrtScope::Before(reinterpret_cast<uintptr_t>(base)+offset,sizeof(T))) return 0;
    sigjmp_buf* const previous = runtime_fault_recover;
    sigjmp_buf recover;
    if (sigsetjmp(recover, 0)) {
        runtime_fault_recover = previous;
        static std::atomic<unsigned> samples{};
        if (samples.fetch_add(1,std::memory_order_relaxed)<48)
            std::fprintf(stderr,"GOW2018 SRT fault: base=%p offset=%u bytes=%zu\n",
                         static_cast<const void*>(base),offset,sizeof(T));
        GowGraphicsLog::srtFault.fetch_add(1, std::memory_order_relaxed);
        return 0;
    }
    runtime_fault_recover = &recover;
    std::memcpy(&word, base + offset, sizeof(word));
    runtime_fault_recover = previous;
    return word;
}

// Combine adjacent source/destination words without changing the cache format.
// Never cross a cache line. A fault retries with the original per-word reader.
static bool ReadSrtLine(const u8* base, u32 offset, u32* dst, u32 words) {
    if (Shader::Tlou2::SrtScope::TrySnapshot(reinterpret_cast<uintptr_t>(base)+offset,dst,words*4))
        return true;
    if (!Shader::Tlou2::SrtScope::Before(reinterpret_cast<uintptr_t>(base)+offset,words*4)) return false;
    sigjmp_buf* const previous = runtime_fault_recover;
    sigjmp_buf recover;
    if (sigsetjmp(recover,0)) {
        runtime_fault_recover=previous;
        return false;
    }
    runtime_fault_recover=&recover;
    u32 tmp[16];
    std::memcpy(tmp,base+offset,words*4);
    runtime_fault_recover=previous;
    std::memcpy(dst,tmp,words*4);
    return true;
}

void RunSrtProgram(const u32* code, const u32* user_data, u32* flat) {
    GowGraphicsLog::srtRuns.fetch_add(1, std::memory_order_relaxed);
    const u8* stack[MaxDepth];
    u32 values[MaxValues];
    u32 depth = 0, count = 0;
    const u8* pointer = reinterpret_cast<const u8*>(user_data);

    for (u32 pc = 1;;) {
        const u32 op = code[pc++] & ~OpZeroed;
        if (op == OpPushComputed) {
            u64 next{};
            if (depth == MaxDepth || !PopComputedPointer(values, count, next)) return;
            stack[depth++] = pointer;
            pointer = reinterpret_cast<const u8*>(next);
            continue;
        }
        if (op >= OpFPFloor32) {
            if (!EvaluateOffset(op, values, count)) return;
            continue;
        }
        if (count >= MaxValues && (op == OpImm || op == OpFlat || op == OpUserData)) return;
        switch (op) {
        case OpEnd:
            return;
        case OpPushImm:
        case OpPushDyn: {
            if (depth == MaxDepth || (op == OpPushDyn && !count)) return;
            const u32 offset = (op == OpPushImm ? code[pc++] : values[--count]) << 2;
            const u64 next = ReadSrtWord<u64>(pointer, offset, depth == 0 && Shader::Tlou2::Enabled());
            stack[depth++] = pointer;
            pointer = reinterpret_cast<const u8*>(next & 0xFFFFFFFFFFull);
            break;
        }
        case OpPop:
            if (!depth) return;
            pointer = stack[--depth];
            break;
        case OpCopyImm:
        case OpCopyDyn: {
            if (op == OpCopyDyn && !count) return;
            const u32 offset = (op == OpCopyImm ? code[pc++] : values[--count]) << 2;
            if (op==OpCopyImm && depth && pointer && Shader::Tlou2::SrtScope::current) {
                const u32 slot=code[pc];
                const u32 room=(64-((reinterpret_cast<uintptr_t>(pointer)+offset)&63u))/4;
                u32 n=1;
                while (n<room && offset<=0xffffffffu-4*n && code[pc+3*n-2]==OpCopyImm &&
                       code[pc+3*n-1]==(offset>>2)+n && code[pc+3*n]==slot+n) ++n;
                if (n>1 && ReadSrtLine(pointer,offset,flat+slot,n)) {
                    pc+=3*n-2;
                    break;
                }
            }
            const u32 value = ReadSrtWord<u32>(pointer, offset, depth == 0 && Shader::Tlou2::Enabled());
            flat[code[pc++]] = value;
            break;
        }
        case OpUserData:
        case OpFlat:
            values[count++] = flat[code[pc++]];
            break;
        case OpImm:
            values[count++] = code[pc++];
            break;
        case OpFindILsb32:
            values[count - 1] = FindLowestBit(values[count - 1]);
            break;
        case OpFloatToSigned: {
            const float x = std::bit_cast<float>(values[count-1]);
            // Match FCVTZS for NaN, out-of-range values and truncation.
            values[count-1] = x != x ? 0u : x >= 2147483648.f ? 0x7fffffffu :
                x <= -2147483648.f ? 0x80000000u : u32(static_cast<int32_t>(x));
            break;
        }
        case OpSignedToFloat:
            values[count-1] = std::bit_cast<u32>(float(std::bit_cast<int32_t>(values[count-1])));
            break;
        case OpUnsignedToFloat:
            values[count-1] = std::bit_cast<u32>(float(values[count-1]));
            break;
        case OpNot:
            values[count - 1] = ~values[count - 1];
            break;
        case OpBitFieldUExtract: {
            const u32 bits = values[--count];
            const u32 offset = values[--count];
            u32& base = values[count - 1];
            base = (base >> (offset & 31)) & ((1u << (bits & 31)) - 1);
            break;
        }
        default: {
            const u32 b = values[--count];
            u32& a = values[count - 1];
            switch (op) {
            case OpAdd: a += b; break;
            case OpSub: a -= b; break;
            case OpUMulHi: a = u32((u64(a) * b) >> 32); break;
            case OpMul: a *= b; break;
            case OpShl: a <<= b & 31; break;
            case OpShr: a >>= b & 31; break;
            case OpAnd: a &= b; break;
            case OpOr: a |= b; break;
            case OpXor: a ^= b; break;
            case OpUMin: a = std::min(a, b); break;
            case OpUMax: a = std::max(a, b); break;
            case OpSMin: a = (a ^ 0x80000000u) < (b ^ 0x80000000u) ? a : b; break;
            case OpSMax: a = (a ^ 0x80000000u) > (b ^ 0x80000000u) ? a : b; break;
            default: UNREACHABLE_MSG("Bad SRT program op {}", op);
            }
            break;
        }
        }
    }
}

} // namespace Shader

#endif

namespace Shader {
void Info::RefreshGowTable(const ImageResource& image) {
#ifndef ARCH_X86_64
    const auto& t = image.table;
    auto& flat = flattened_ud_buf;
    const size_t end = size_t(t.flat) + 8u * t.count;
    if (!t.count || end > flat.size() || !t.PointerFits(t.flat)) return;
    auto* out = flat.data() + t.flat;
    std::memset(out, 0, t.count * 32u);
    const u64 raw=u64(flat[t.PointerWord(0)]) | (u64(flat[t.PointerWord(1)])<<32);
    const u64 base = raw & 0xffffffffffULL;
    if (!base || (base & 3) || t.stride < 32) return;
    const u64 step = (raw >> 48) & 0x3fff;
    const u64 limit = t.buffer ? std::min<u64>((step ? step : 1) * flat[t.PointerWord(2)],
                                                (1ULL << 40) - base) : (1ULL << 40) - base;
    static const bool tlou2 = [] {
        const char* flag = std::getenv("DAEDALUS_TLOU2_LIGHTS");
        return flag && std::strcmp(flag, "1") == 0;
    }();
    const bool light_records = tlou2 && Tlou2::IsLightTable(t.buffer, t.offset, t.stride);
    const u32 slots = image.is_written ? t.count - 1u : t.count;
    // Synchronize only bytes actually read, not the potentially huge prefix of
    // the allocation. Contiguous descriptors can be synchronized in one run.
    const bool contiguous = t.stride == 32 && !light_records;
    bool contiguous_ready = false;
    if (contiguous && slots) {
        const u64 span = Tlou2::ContiguousTableBytes(limit, t.offset, slots);
        if (span) contiguous_ready = Tlou2::SrtScope::Before(base + t.offset, span);
    }
    // Reading a table is speculative. A bad page must not unwind the draw worker.
    sigjmp_buf* const prior = runtime_fault_recover;
    sigjmp_buf guard;
    // A fault in a sparse slot must not discard the rest of the light table.
    // The cursor is volatile because siglongjmp restores the caller registers.
    volatile u32 next_slot=0;
    if (sigsetjmp(guard, 0) && !tlou2) {
        runtime_fault_recover=prior;
        return;
    }
    runtime_fault_recover=prior;
    while (next_slot < slots) {
        const u32 n=next_slot;
        next_slot=n+1;
        const u64 off = t.offset + u64(n) * t.stride;
        if (!Tlou2::TableReadFits(limit, off, 32)) break;
        runtime_fault_recover=prior;
        if (light_records) {
            const u64 flags_offset = u64(n) * t.stride + 33;
            if (!Tlou2::TableReadFits(limit, flags_offset, 1)) continue;
            const u64 flags = base + flags_offset;
            if (!Core::Memory::Instance()->ClampRangeSize(flags, 1)) continue;
            u8 flag{};
            if (!Tlou2::SrtScope::TrySnapshot(flags,&flag,1)) {
                if (!Tlou2::SrtScope::Before(flags, 1)) continue;
                runtime_fault_recover=&guard;
                flag = *reinterpret_cast<const u8*>(flags);
                runtime_fault_recover=prior;
            }
            if (!Tlou2::HasImage(t.stride, flag)) continue;
        }
        if (Core::Memory::Instance()->ClampRangeSize(base + off, 32) < 32) {
            if (tlou2) continue;
            break;
        }
        AmdGpu::Image desc{};
        static_assert(sizeof(desc) == 32);
        u32 words[8];
        if (!Tlou2::SrtScope::TrySnapshot(base+off,words,32)) {
            if (!contiguous_ready && !Tlou2::SrtScope::Before(base + off, 32)) continue;
            runtime_fault_recover=&guard;
            std::memcpy(words, reinterpret_cast<const void*>(base + off), 32);
            runtime_fault_recover=prior;
        }
        for (unsigned k = 0; k < 8; ++k) words[k] &= ~image.sharp_fetch.clear_masks[k];
        std::memcpy(&desc, words, 32);
        const auto reserved = [](u32 x) { return x == 2 || x == 3; };
        if (reserved(desc.dst_sel_x) || reserved(desc.dst_sel_y) ||
            reserved(desc.dst_sel_z) || reserved(desc.dst_sel_w)) continue;
        if (!desc || !desc.Valid() || desc.Address() >= (1ULL << 40) ||
            // A 32-byte window after the table can be arbitrary data. Reject
            // descriptors whose aligned row pitch cannot contain their width.
            ((u32(desc.pitch) & ~7u) + 8u <= u32(desc.width)) ||
            !desc.data_format || desc.base_level > desc.last_level ||
            desc.base_array > desc.last_array ||
            Core::Memory::Instance()->ClampRangeSize(desc.Address(), 1) == 0 ||
            !magic_enum::enum_contains(desc.GetDataFmt()) ||
            !magic_enum::enum_contains(desc.GetNumberFmt()) ||
            AmdGpu::IsFmask(desc.GetDataFmt())) continue;
        std::memcpy(out + 8*n, &desc, 32);
    }
    runtime_fault_recover = prior;
#endif
}
} // namespace Shader

namespace {
using namespace Shader;

struct PassInfo {
    u32 phiDepth{}, phiResolved{}, phiBlocked{}, flatBlocked{}, opBlocked{};
    const char* phiCause{"none"};
    struct PointerListCompare {
        bool operator()(const IR::Value& a, const IR::Value& b) const {
            // Keep order with the following criteria:
            // 1. If immediate, sort by immediate value
            // 2. If not immediate, sort by instruction order
            // 3. Immediates come first, then instructions
            if (a.IsImmediate() && b.IsImmediate()) {
                return a.U32() < b.U32();
            } else if (!a.IsImmediate() && !b.IsImmediate()) {
                auto a_inst = a.Inst();
                auto b_inst = b.Inst();
                auto a_block = a_inst->GetParent();
                auto b_block = b_inst->GetParent();
                if (a_block != b_block) {
                    return a_block < b_block; // Sort by block address
                }

                auto it = a_block->Instructions().iterator_to(*a_inst);
                auto end = a_block->Instructions().end();
                for (; it != end; ++it) {
                    if (&*it == b_inst) {
                        return true;
                    }
                }
                return false;
            } else {
                return a.IsImmediate(); // Immediates come first
            }
        }
    };

    // map offset to inst
    using PtrUserList =
        boost::container::flat_map<IR::Value, Shader::IR::Inst*, PointerListCompare>;

    Optimization::SrtGvnTable gvn_table;
    // keys are GetUserData, ReadConst or ReadConstBuffer instructions that are used as pointers
    std::unordered_map<IR::Inst*, PtrUserList> pointer_uses;
    // GetUserData instructions corresponding to sgpr_base of SRT roots
    boost::container::small_flat_map<IR::ScalarReg, IR::Inst*, 1> srt_roots;

    // pick a single inst for a given value number
    std::unordered_map<u32, IR::Inst*> vn_to_inst;

    // Bumped during codegen to assign offsets to readconsts
    u16 dst_off_dw;
    std::unordered_set<IR::Inst*> non_scalar_reads;
    std::vector<Info::ScalarTable> scalar_tables;
    // The two pointer words may be computed independently; never infer
    // the high word from the address of the low word in that case.
    std::vector<IR::Inst*> computed_pointer_reads;

    PtrUserList* GetUsesAsPointer(IR::Inst* inst) {
        auto it = pointer_uses.find(inst);
        if (it != pointer_uses.end()) {
            return &it->second;
        }
        return nullptr;
    }

    // Return a single instruction that this instruction is identical to, according
    // to value number
    // The "original" is arbitrary. Here it's the first instruction found for a given value number
    IR::Inst* DeduplicateInstruction(IR::Inst* inst) {
        auto it = vn_to_inst.try_emplace(gvn_table.GetValueNumber(inst), inst);
        return it.first->second;
    }
};
} // namespace

namespace Shader::Optimization {

namespace {

static inline u16 GetFlatbufOffset(const IR::Inst* inst) {
    if (inst->GetOpcode() == IR::Opcode::ReadConstBuffer) {
        auto inst_info = inst->Flags<IR::BufferInstInfo>();
        return inst_info.flatbuf_off_dw;
    }
    if (inst->GetOpcode() == IR::Opcode::ReadConst) {
        return inst->Flags<u16>();
    }
    UNREACHABLE_MSG("Instruction not supported");
}

static inline void SetFlatbufOffset(IR::Inst* inst, u16 offset) {
    if (inst->GetOpcode() == IR::Opcode::ReadConstBuffer) {
        auto inst_info = inst->Flags<IR::BufferInstInfo>();
        inst_info.flatbuf_off_dw.Assign(offset);
        inst->SetFlags(inst_info);
        return;
    }
    if (inst->GetOpcode() == IR::Opcode::ReadConst) {
        inst->SetFlags(offset);
        return;
    }
    UNREACHABLE_MSG("Instruction not supported");
}

#ifdef ARCH_X86_64
static bool ComputeOffset(Xbyak::CodeGenerator& c, Xbyak::Reg32 reg, PassInfo& pass_info,
                          const IR::Value& off_dw);

#define ABORT_ON_FAILURE(expr)                                                                     \
    if (!(expr)) {                                                                                 \
        return false;                                                                              \
    }

#define POP_ABORT_ON_FAILURE(expr)                                                                 \
    if (!(expr)) {                                                                                 \
        c.add(rsp, 8);                                                                             \
        return false;                                                                              \
    }

static bool EmitComputeOffsetIAdd32(Xbyak::CodeGenerator& c, Xbyak::Reg32 reg, PassInfo& pass_info,
                                    IR::Inst* inst) {
    ASSERT(!inst->AreAllArgsImmediates());
    if (inst->Arg(0).IsImmediate()) {
        ABORT_ON_FAILURE(ComputeOffset(c, reg, pass_info, inst->Arg(1)));
        c.add(reg, inst->Arg(0).U32());
    } else if (inst->Arg(1).IsImmediate()) {
        ABORT_ON_FAILURE(ComputeOffset(c, reg, pass_info, inst->Arg(0)));
        c.add(reg, inst->Arg(1).U32());
    } else {
        ABORT_ON_FAILURE(ComputeOffset(c, reg, pass_info, inst->Arg(0)));
        c.push(reg.cvt64());
        POP_ABORT_ON_FAILURE(ComputeOffset(c, reg, pass_info, inst->Arg(1)));
        c.add(reg, dword[rsp]);
        c.add(rsp, 8);
    }
    return true;
}

static bool EmitComputeOffsetISub32(Xbyak::CodeGenerator& c, Xbyak::Reg32 reg, PassInfo& pass_info,
                                    IR::Inst* inst) {
    ASSERT(!inst->AreAllArgsImmediates());
    if (inst->Arg(0).IsImmediate()) {
        ABORT_ON_FAILURE(ComputeOffset(c, reg, pass_info, inst->Arg(1)));
        c.neg(reg);
        c.add(reg, inst->Arg(0).U32());
    } else if (inst->Arg(1).IsImmediate()) {
        ABORT_ON_FAILURE(ComputeOffset(c, reg, pass_info, inst->Arg(0)));
        c.sub(reg, inst->Arg(1).U32());
    } else {
        ABORT_ON_FAILURE(ComputeOffset(c, reg, pass_info, inst->Arg(0)));
        c.push(reg.cvt64());
        POP_ABORT_ON_FAILURE(ComputeOffset(c, reg, pass_info, inst->Arg(1)));
        c.neg(reg);
        c.add(reg, dword[rsp]);
        c.add(rsp, 8);
    }
    return true;
}

static bool EmitComputeOffsetIMul32(Xbyak::CodeGenerator& c, Xbyak::Reg32 reg, PassInfo& pass_info,
                                    IR::Inst* inst) {
    ASSERT(!inst->AreAllArgsImmediates());
    if (inst->Arg(0).IsImmediate()) {
        ABORT_ON_FAILURE(ComputeOffset(c, reg, pass_info, inst->Arg(1)));
        c.imul(reg, reg, inst->Arg(0).U32());
    } else if (inst->Arg(1).IsImmediate()) {
        ABORT_ON_FAILURE(ComputeOffset(c, reg, pass_info, inst->Arg(0)));
        c.imul(reg, reg, inst->Arg(1).U32());
    } else {
        ABORT_ON_FAILURE(ComputeOffset(c, reg, pass_info, inst->Arg(0)));
        c.push(reg.cvt64());
        POP_ABORT_ON_FAILURE(ComputeOffset(c, reg, pass_info, inst->Arg(1)));
        c.imul(reg, dword[rsp]);
        c.add(rsp, 8);
    }
    return true;
}

static bool EmitComputeOffsetShiftLeftLogical32(Xbyak::CodeGenerator& c, Xbyak::Reg32 reg,
                                                PassInfo& pass_info, IR::Inst* inst) {
    ASSERT(!inst->AreAllArgsImmediates());
    if (inst->Arg(0).IsImmediate()) {
        ABORT_ON_FAILURE(ComputeOffset(c, reg, pass_info, inst->Arg(1)));
        c.shl(reg, inst->Arg(0).U32());
        c.mov(ecx, reg);
        c.mov(reg, inst->Arg(0).U32());
        c.shl(reg, cl);
    } else if (inst->Arg(1).IsImmediate()) {
        ABORT_ON_FAILURE(ComputeOffset(c, reg, pass_info, inst->Arg(0)));
        c.shl(reg, inst->Arg(1).U32());
    } else {
        ABORT_ON_FAILURE(ComputeOffset(c, reg, pass_info, inst->Arg(1)));
        c.push(reg.cvt64());
        POP_ABORT_ON_FAILURE(ComputeOffset(c, reg, pass_info, inst->Arg(0)));
        c.pop(rcx);
        c.shl(reg, cl);
    }
    return true;
}

static bool EmitComputeOffsetShiftRightLogical32(Xbyak::CodeGenerator& c, Xbyak::Reg32 reg,
                                                 PassInfo& pass_info, IR::Inst* inst) {
    ASSERT(!inst->AreAllArgsImmediates());
    if (inst->Arg(0).IsImmediate()) {
        ABORT_ON_FAILURE(ComputeOffset(c, reg, pass_info, inst->Arg(1)));
        c.mov(ecx, reg);
        c.mov(reg, inst->Arg(0).U32());
        c.shr(reg, cl);
    } else if (inst->Arg(1).IsImmediate()) {
        ABORT_ON_FAILURE(ComputeOffset(c, reg, pass_info, inst->Arg(0)));
        c.shr(reg, inst->Arg(1).U32());
    } else {
        ABORT_ON_FAILURE(ComputeOffset(c, reg, pass_info, inst->Arg(1)));
        c.push(reg.cvt64());
        POP_ABORT_ON_FAILURE(ComputeOffset(c, reg, pass_info, inst->Arg(0)));
        c.pop(rcx);
        c.shr(reg, cl);
    }
    return true;
}

static bool EmitComputeOffsetBitwiseAnd32(Xbyak::CodeGenerator& c, Xbyak::Reg32 reg,
                                          PassInfo& pass_info, IR::Inst* inst) {
    ASSERT(!inst->AreAllArgsImmediates());
    if (inst->Arg(0).IsImmediate()) {
        ABORT_ON_FAILURE(ComputeOffset(c, reg, pass_info, inst->Arg(1)));
        c.and_(reg, inst->Arg(0).U32());
    } else if (inst->Arg(1).IsImmediate()) {
        ABORT_ON_FAILURE(ComputeOffset(c, reg, pass_info, inst->Arg(0)));
        c.and_(reg, inst->Arg(1).U32());
    } else {
        ABORT_ON_FAILURE(ComputeOffset(c, reg, pass_info, inst->Arg(0)));
        c.push(reg.cvt64());
        POP_ABORT_ON_FAILURE(ComputeOffset(c, reg, pass_info, inst->Arg(1)));
        c.and_(reg, dword[rsp]);
        c.add(rsp, 8);
    }
    return true;
}

static bool EmitComputeOffsetBitwiseOr32(Xbyak::CodeGenerator& c, Xbyak::Reg32 reg,
                                         PassInfo& pass_info, IR::Inst* inst) {
    ASSERT(!inst->AreAllArgsImmediates());
    if (inst->Arg(0).IsImmediate()) {
        ABORT_ON_FAILURE(ComputeOffset(c, reg, pass_info, inst->Arg(1)));
        c.or_(reg, inst->Arg(0).U32());
    } else if (inst->Arg(1).IsImmediate()) {
        ABORT_ON_FAILURE(ComputeOffset(c, reg, pass_info, inst->Arg(0)));
        c.or_(reg, inst->Arg(1).U32());
    } else {
        ABORT_ON_FAILURE(ComputeOffset(c, reg, pass_info, inst->Arg(0)));
        c.push(reg.cvt64());
        POP_ABORT_ON_FAILURE(ComputeOffset(c, reg, pass_info, inst->Arg(1)));
        c.or_(reg, dword[rsp]);
        c.add(rsp, 8);
    }
    return true;
}

static bool EmitComputeOffsetBitwiseXor32(Xbyak::CodeGenerator& c, Xbyak::Reg32 reg,
                                          PassInfo& pass_info, IR::Inst* inst) {
    ASSERT(!inst->AreAllArgsImmediates());
    if (inst->Arg(0).IsImmediate()) {
        ABORT_ON_FAILURE(ComputeOffset(c, reg, pass_info, inst->Arg(1)));
        c.xor_(reg, inst->Arg(0).U32());
    } else if (inst->Arg(1).IsImmediate()) {
        ABORT_ON_FAILURE(ComputeOffset(c, reg, pass_info, inst->Arg(0)));
        c.xor_(reg, inst->Arg(1).U32());
    } else {
        ABORT_ON_FAILURE(ComputeOffset(c, reg, pass_info, inst->Arg(0)));
        c.push(reg.cvt64());
        POP_ABORT_ON_FAILURE(ComputeOffset(c, reg, pass_info, inst->Arg(1)));
        c.xor_(reg, dword[rsp]);
        c.add(rsp, 8);
    }
    return true;
}

static bool EmitComputeOffsetBitwiseNot32(Xbyak::CodeGenerator& c, Xbyak::Reg32 reg,
                                          PassInfo& pass_info, IR::Inst* inst) {
    ASSERT(!inst->AreAllArgsImmediates());
    ABORT_ON_FAILURE(ComputeOffset(c, reg, pass_info, inst->Arg(0)));
    c.not_(reg);
    return true;
}

static bool EmitComputeOffsetUMin32(Xbyak::CodeGenerator& c, Xbyak::Reg32 reg, PassInfo& pass_info,
                                    IR::Inst* inst) {
    ASSERT(!inst->AreAllArgsImmediates());
    if (inst->Arg(0).IsImmediate()) {
        ABORT_ON_FAILURE(ComputeOffset(c, reg, pass_info, inst->Arg(1)));
        c.mov(ecx, inst->Arg(0).U32());
        c.cmp(reg, ecx);
        c.cmova(reg, ecx);
    } else if (inst->Arg(1).IsImmediate()) {
        ABORT_ON_FAILURE(ComputeOffset(c, reg, pass_info, inst->Arg(0)));
        c.mov(ecx, inst->Arg(1).U32());
        c.cmp(reg, ecx);
        c.cmova(reg, ecx);
    } else {
        ABORT_ON_FAILURE(ComputeOffset(c, reg, pass_info, inst->Arg(0)));
        c.push(reg.cvt64());
        POP_ABORT_ON_FAILURE(ComputeOffset(c, reg, pass_info, inst->Arg(1)));
        c.cmp(reg, dword[rsp]);
        c.cmova(reg, dword[rsp]);
        c.add(rsp, 8);
    }
    return true;
}

static bool EmitComputeOffsetUMax32(Xbyak::CodeGenerator& c, Xbyak::Reg32 reg, PassInfo& pass_info,
                                    IR::Inst* inst) {
    ASSERT(!inst->AreAllArgsImmediates());
    if (inst->Arg(0).IsImmediate()) {
        ABORT_ON_FAILURE(ComputeOffset(c, reg, pass_info, inst->Arg(1)));
        c.mov(ecx, inst->Arg(0).U32());
        c.cmp(reg, ecx);
        c.cmovb(reg, ecx);
    } else if (inst->Arg(1).IsImmediate()) {
        ABORT_ON_FAILURE(ComputeOffset(c, reg, pass_info, inst->Arg(0)));
        c.mov(ecx, inst->Arg(1).U32());
        c.cmp(reg, ecx);
        c.cmovb(reg, ecx);
    } else {
        ABORT_ON_FAILURE(ComputeOffset(c, reg, pass_info, inst->Arg(0)));
        c.push(reg.cvt64());
        POP_ABORT_ON_FAILURE(ComputeOffset(c, reg, pass_info, inst->Arg(1)));
        c.cmp(reg, dword[rsp]);
        c.cmovb(reg, dword[rsp]);
        c.add(rsp, 8);
    }
    return true;
}

static bool EmitComputeOffsetBitFieldUExtract(Xbyak::CodeGenerator& c, Xbyak::Reg32 reg,
                                              PassInfo& pass_info, IR::Inst* inst) {
    // We asume that the count is always less than 32, Is this correct?
    ASSERT(!inst->AreAllArgsImmediates());
    if (inst->Arg(0).IsImmediate()) {
        c.mov(reg, inst->Arg(0).U32());
    } else {
        ABORT_ON_FAILURE(ComputeOffset(c, reg, pass_info, inst->Arg(0)));
    }
    bool in_stack = false;
    if (inst->Arg(1).IsImmediate()) {
        c.shr(reg, inst->Arg(1).U32());
    } else {
        c.push(reg.cvt64());
        in_stack = true;
        POP_ABORT_ON_FAILURE(ComputeOffset(c, reg, pass_info, inst->Arg(1)));
        c.mov(ecx, reg);
        c.shr(dword[rsp], cl);
    }
    if (inst->Arg(2).IsImmediate()) {
        if (in_stack) {
            c.pop(reg.cvt64());
        }
        c.and_(reg, (1U << inst->Arg(2).U32()) - 1);
    } else {
        if (!in_stack) {
            c.push(reg.cvt64());
        }
        POP_ABORT_ON_FAILURE(ComputeOffset(c, reg, pass_info, inst->Arg(2)));
        c.mov(ecx, reg);
        c.mov(edx, 1);
        c.shl(edx, cl);
        c.dec(edx);
        c.and_(dword[rsp], edx);
        c.pop(reg.cvt64());
    }
    return true;
}

#endif

static bool IsAllowedOffsetInstruction(const IR::Inst* inst) {
    if (inst->GetOpcode() == IR::Opcode::Phi) return EmulatorSettings.UseGowShaderTables();
    switch (inst->GetOpcode()) {
    case IR::Opcode::GetUserData:
    case IR::Opcode::ReadConst:
    case IR::Opcode::ReadConstBuffer:
    case IR::Opcode::IAdd32:
    case IR::Opcode::ISub32:
    case IR::Opcode::IMul32:
    case IR::Opcode::ShiftLeftLogical32:
    case IR::Opcode::ShiftRightLogical32:
    case IR::Opcode::BitwiseAnd32:
    case IR::Opcode::BitwiseOr32:
    case IR::Opcode::BitwiseXor32:
    case IR::Opcode::BitwiseNot32:
    case IR::Opcode::FindILsb32:
    case IR::Opcode::UMin32:
    case IR::Opcode::UMax32:
    case IR::Opcode::BitFieldUExtract:
        return true;
#ifndef ARCH_X86_64
    case IR::Opcode::CompositeExtractU32x2:
    case IR::Opcode::CompositeExtractU32x3:
    case IR::Opcode::CompositeExtractU32x4:
    case IR::Opcode::CompositeExtractF32x2:
    case IR::Opcode::CompositeExtractF32x3:
    case IR::Opcode::CompositeExtractF32x4:
    case IR::Opcode::CompositeConstructU32x2:
    case IR::Opcode::CompositeConstructU32x3:
    case IR::Opcode::CompositeConstructU32x4:
    case IR::Opcode::CompositeConstructF32x2:
    case IR::Opcode::CompositeConstructF32x3:
    case IR::Opcode::CompositeConstructF32x4:
    case IR::Opcode::FPSaturate32:
    case IR::Opcode::ConvertF32F16:
    case IR::Opcode::ConvertF16F32:
    case IR::Opcode::BitCastF16U16:
    case IR::Opcode::BitCastU16F16:
    case IR::Opcode::ConvertU32U16:
    case IR::Opcode::ConvertU16U32:
    case IR::Opcode::INotEqual64:
    case IR::Opcode::Ballot:
    case IR::Opcode::BallotFindLsb:
    case IR::Opcode::ShuffleXor:
        return Shader::Tlou2::Enabled();
#endif
    default:
        return false;
    }
}

#ifdef ARCH_X86_64
static bool ComputeOffset(Xbyak::CodeGenerator& c, Xbyak::Reg32 reg, PassInfo& pass_info,
                          const IR::Value& off_dw) {
    ASSERT(reg != ecx && reg != edx);
    auto inst = off_dw.Inst();
    switch (inst->GetOpcode()) {
    case IR::Opcode::GetUserData:
        c.mov(reg, ptr[rsi + (static_cast<u32>(inst->Arg(0).ScalarReg()) << 2)]);
        return true;
    case IR::Opcode::ReadConst:
    case IR::Opcode::ReadConstBuffer:
        if (u16 offset = GetFlatbufOffset(pass_info.DeduplicateInstruction(inst)); offset != 0) {
            c.mov(reg, ptr[rsi + (offset << 2)]);
            return true;
        }
        return false;
    case IR::Opcode::IAdd32:
        ABORT_ON_FAILURE(EmitComputeOffsetIAdd32(c, reg, pass_info, inst));
        return true;
    case IR::Opcode::ISub32:
        ABORT_ON_FAILURE(EmitComputeOffsetISub32(c, reg, pass_info, inst));
        return true;
    case IR::Opcode::IMul32:
        ABORT_ON_FAILURE(EmitComputeOffsetIMul32(c, reg, pass_info, inst));
        return true;
    case IR::Opcode::ShiftLeftLogical32:
        ABORT_ON_FAILURE(EmitComputeOffsetShiftLeftLogical32(c, reg, pass_info, inst));
        return true;
    case IR::Opcode::ShiftRightLogical32:
        ABORT_ON_FAILURE(EmitComputeOffsetShiftRightLogical32(c, reg, pass_info, inst));
        return true;
    case IR::Opcode::BitwiseAnd32:
        ABORT_ON_FAILURE(EmitComputeOffsetBitwiseAnd32(c, reg, pass_info, inst));
        return true;
    case IR::Opcode::BitwiseOr32:
        ABORT_ON_FAILURE(EmitComputeOffsetBitwiseOr32(c, reg, pass_info, inst));
        return true;
    case IR::Opcode::BitwiseXor32:
        ABORT_ON_FAILURE(EmitComputeOffsetBitwiseXor32(c, reg, pass_info, inst));
        return true;
    case IR::Opcode::BitwiseNot32:
        ABORT_ON_FAILURE(EmitComputeOffsetBitwiseNot32(c, reg, pass_info, inst));
        return true;
    case IR::Opcode::UMin32:
        ABORT_ON_FAILURE(EmitComputeOffsetUMin32(c, reg, pass_info, inst));
        return true;
    case IR::Opcode::UMax32:
        ABORT_ON_FAILURE(EmitComputeOffsetUMax32(c, reg, pass_info, inst));
        return true;
    case IR::Opcode::BitFieldUExtract:
        ABORT_ON_FAILURE(EmitComputeOffsetBitFieldUExtract(c, reg, pass_info, inst));
        return true;
    default:
        LOG_ERROR(Render_Recompiler, "Unexpected instruction for offset computation, {}",
                  magic_enum::enum_name(inst->GetOpcode()));
        return false;
    }
}

#endif

#ifdef ARCH_X86_64
static inline bool PushPtr(Xbyak::CodeGenerator& c, PassInfo& pass_info, const IR::Value& off_dw) {
    c.push(rdi);
    if (off_dw.IsImmediate()) {
        c.mov(rdi, ptr[rdi + (off_dw.U32() << 2)]);
    } else {
        ABORT_ON_FAILURE(ComputeOffset(c, r10d, pass_info, off_dw));
        c.shl(r10d, 2);
        c.mov(r10d, r10d);
        c.mov(rdi, ptr[rdi + r10]);
    }
    c.mov(r10, 0xFFFFFFFFFFFFULL);
    c.and_(rdi, r10);
    return true;
}

static inline void PopPtr(Xbyak::CodeGenerator& c) {
    c.pop(rdi);
}

static void VisitPointer(const IR::Value& off_dw, IR::Inst* subtree, PassInfo& pass_info,
                         Xbyak::CodeGenerator& c) {
    if (subtree->GetOpcode() == IR::Opcode::ReadConst && subtree->Flags<u16>() == 0 ||
        subtree->GetOpcode() == IR::Opcode::ReadConstBuffer &&
            subtree->Flags<IR::BufferInstInfo>().flatbuf_off_dw == 0) {
        return;
    }

    if (!PushPtr(c, pass_info, off_dw)) {
        LOG_ERROR(Render_Recompiler, "Failed to compute offset for SRT walker");
        return;
    }
    PassInfo::PtrUserList* use_list = pass_info.GetUsesAsPointer(subtree);
    ASSERT(use_list);

    // First copy all the src data from this tree level
    // That way, all data that was contiguous in the guest SRT is also contiguous in the
    // flattened buffer.
    // TODO src and dst are contiguous. Optimize with wider loads/stores
    // TODO if this subtree is dynamically indexed, don't compact it (keep it sparse)
    for (auto [src_off_dw, use] : *use_list) {
        if (src_off_dw.IsImmediate()) {
            c.mov(r10d, ptr[rdi + (src_off_dw.U32() << 2)]);
        } else {
            if (!ComputeOffset(c, r10d, pass_info, src_off_dw)) {
                LOG_ERROR(Render_Recompiler, "Failed to compute offset for SRT walker");
                continue;
            }
            c.shl(r10d, 2);
            c.mov(r10d, r10d);
            c.mov(r10d, dword[rdi + r10]);
        }
        c.mov(ptr[rsi + (pass_info.dst_off_dw << 2)], r10d);

        SetFlatbufOffset(use, pass_info.dst_off_dw);
        pass_info.dst_off_dw++;
    }

    // Then visit any children used as pointers
    for (const auto [src_off_dw, use] : *use_list) {
        if (pass_info.GetUsesAsPointer(use)) {
            VisitPointer(src_off_dw, use, pass_info, c);
        }
    }

    PopPtr(c);
}

static void GenerateSrtProgram(Info& info, PassInfo& pass_info) {
    Xbyak::CodeGenerator& c = g_srt_codegen;

    if (pass_info.srt_roots.empty()) {
        return;
    }
    std::scoped_lock lock{g_srt_codegen_mutex};

    // Register the signal handler for SRT walker, if not already registered
    if (g_srt_codegen_start == nullptr) {
        g_srt_codegen_start = c.getCurr();
        auto* signals = Core::Signals::Instance();
        // Call after the memory invalidation handler
        constexpr u32 priority = 1;
        signals->RegisterAccessViolationHandler(SrtWalkerSignalHandler, priority);
    }

    info.srt_info.walker_func = c.getCurr<PFN_SrtWalker>();
    pass_info.dst_off_dw = NUM_USER_DATA_REGS;
    ASSERT(pass_info.dst_off_dw == info.srt_info.flattened_bufsize_dw);

    for (const auto& [sgpr_base, root] : pass_info.srt_roots) {
        VisitPointer(IR::Value(static_cast<u32>(sgpr_base)), root, pass_info, c);
    }

    c.ret();
    c.ready();

    info.srt_info.walker_func_size =
        c.getCurr() - reinterpret_cast<const u8*>(info.srt_info.walker_func);

    if (EmulatorSettings.IsDumpShaders()) {
        DumpSrtProgram(info, reinterpret_cast<const u8*>(info.srt_info.walker_func),
                       info.srt_info.walker_func_size);
    }

    info.srt_info.flattened_bufsize_dw = pass_info.dst_off_dw;
}

#else

using SrtProgram = std::vector<u32>;
struct SrtProgress {
    u32 missed{};
    u32 indexed{};
};

#define ABORT_ON_FAILURE(expr)                                                                     \
    if (!(expr)) {                                                                                 \
        return false;                                                                              \
    }

static bool ComputeOffset(SrtProgram& p, PassInfo& pass_info, const IR::Value& off_dw);

static bool EmitOperand(SrtProgram& p, PassInfo& pass_info, const IR::Value& value) {
    if (value.IsImmediate()) {
        p.insert(p.end(), {OpImm, value.Type() == IR::Type::F32 ? std::bit_cast<u32>(value.F32()) :
            value.Type() == IR::Type::U16 ? u32(value.U16()) :
            value.Type() == IR::Type::U1 ? u32(value.U1()) : value.U32()});
        return true;
    }
    return ComputeOffset(p, pass_info, value);
}

static bool EmitComputeOffsetOp(SrtProgram& p, PassInfo& pass_info, IR::Inst* inst,
                                SrtOp op, size_t args) {
    // The ARM walker also accepts constants originating outside SplitOffsetReads.
    // Emit one immediate for a literal index, otherwise retain normal operand
    // encoding (OpImm supports literal operands on either side).
    if (inst->AreAllArgsImmediates()) {
        if (args==2 && inst->Arg(0).Type()==IR::Type::U32 && inst->Arg(1).Type()==IR::Type::U32) {
            if (auto value=Shader::Tlou2::FoldOffset(inst->GetOpcode(),inst->Arg(0).U32(),
                                                    inst->Arg(1).U32())) {
                p.insert(p.end(), {OpImm,*value});
                return true;
            }
        }
    }
    for (size_t i = 0; i < args; ++i) {
        ABORT_ON_FAILURE(EmitOperand(p, pass_info, inst->Arg(i)));
    }
    p.push_back(op);
    return true;
}

static bool ComputeOffset(SrtProgram& p, PassInfo& pass_info, const IR::Value& off_dw) {
    auto inst = off_dw.Inst();
    switch (inst->GetOpcode()) {
    case IR::Opcode::Phi: {
        if (EmulatorSettings.UseGowShaderTables()) {
            // SSA nodes on different edges can compute the same value. A direct
            // self edge retains the last value. Never guess a varying index.
            auto reject = [&](const char* reason) {
                if (pass_info.phiBlocked++ == 0) pass_info.phiCause = reason;
                return false;
            };
            if (pass_info.phiDepth >= 12) return reject("cycle-or-depth");
            const auto entry = IR::UniformSharpIndex(inst, [&](IR::Value lhs, IR::Value rhs) {
                return pass_info.gvn_table.GetValueNumber(lhs) == pass_info.gvn_table.GetValueNumber(rhs);
            });
            if (!entry) return reject("varying");
            ++pass_info.phiDepth;
            const bool ok = EmitOperand(p, pass_info, *entry);
            --pass_info.phiDepth;
            if (!ok) return reject("dependency");
            ++pass_info.phiResolved;
            return true;
        }
        // Uniform incoming offsets are independent of the execution path (#5673).
        if (!inst->NumArgs()) return false;
        const auto first = inst->Arg(0);
        for (size_t i = 1; i < inst->NumArgs(); ++i) {
            if (inst->Arg(i) != first) return false;
        }
        // Do not follow a loop back edge into the same offset expression.
        if (!first.IsImmediate()) {
            const auto op = first.Inst()->GetOpcode();
            if (op != IR::Opcode::GetUserData && op != IR::Opcode::ReadConst &&
                op != IR::Opcode::ReadConstBuffer) return false;
        }
        return EmitOperand(p, pass_info, first);
    }
    case IR::Opcode::GetUserData:
        p.insert(p.end(), {OpUserData, static_cast<u32>(inst->Arg(0).ScalarReg())});
        return true;
    case IR::Opcode::ReadConst:
    case IR::Opcode::ReadConstBuffer:
        if (u16 offset = GetFlatbufOffset(pass_info.DeduplicateInstruction(inst)); offset != 0 &&
            std::ranges::none_of(pass_info.scalar_tables,[offset](const auto& table) {
                return offset >= table.slot && offset < table.slot + table.count;
            })) {
            p.insert(p.end(), {OpFlat, offset});
            return true;
        }
        ++pass_info.flatBlocked;
        return false;
    case IR::Opcode::CompositeExtractU32x2:
    case IR::Opcode::CompositeExtractU32x3:
    case IR::Opcode::CompositeExtractU32x4:
    case IR::Opcode::CompositeExtractF32x2:
    case IR::Opcode::CompositeExtractF32x3:
    case IR::Opcode::CompositeExtractF32x4: {
        // Resolve only a component whose producer is a local constructor.
        // Dynamic vectors (memory, vertex attributes) need GPU-side indexing.
        const auto vec = inst->Arg(0), index = inst->Arg(1);
        if (!Shader::Tlou2::Enabled() || vec.IsImmediate() || !index.IsImmediate() ||
            index.Type() != IR::Type::U32) return false;
        auto* producer = vec.TryInst();
        if (!producer || index.U32() >= producer->NumArgs()) return false;
        switch (producer->GetOpcode()) {
        case IR::Opcode::CompositeConstructU32x2:
        case IR::Opcode::CompositeConstructU32x3:
        case IR::Opcode::CompositeConstructU32x4:
        case IR::Opcode::CompositeConstructF32x2:
        case IR::Opcode::CompositeConstructF32x3:
        case IR::Opcode::CompositeConstructF32x4:
            return EmitOperand(p, pass_info, producer->Arg(index.U32()));
        default:
            ++pass_info.opBlocked;
            return false;
        }
    }
    case IR::Opcode::ConvertF32F16:
    case IR::Opcode::ConvertF16F32:
    case IR::Opcode::FPSaturate32:
        if (!Shader::Tlou2::Enabled() || !EmitOperand(p, pass_info, inst->Arg(0))) return false;
        p.push_back(inst->GetOpcode() == IR::Opcode::ConvertF32F16 ? OpHalfToFloat :
                    inst->GetOpcode() == IR::Opcode::ConvertF16F32 ? OpFloatToHalf : OpSaturate);
        return true;
    case IR::Opcode::BitCastF16U16:
    case IR::Opcode::BitCastU16F16:
    case IR::Opcode::ConvertU32U16:
    case IR::Opcode::ConvertU16U32:
        if (!Shader::Tlou2::Enabled() || !EmitOperand(p, pass_info, inst->Arg(0))) return false;
        p.insert(p.end(), {OpImm, 0xffffu, OpAnd});
        return true;
    case IR::Opcode::BallotFindLsb: {
        // An explicit nonzero 64-bit mask has an exact first set bit.
        // Do not assume that the first active lane in a runtime ballot is 0.
        const auto mask=inst->Arg(0);
        if (!Shader::Tlou2::Enabled() || !mask.IsImmediate() ||
            mask.Type()!=IR::Type::U64 || !mask.U64()) return false;
        p.insert(p.end(),{OpImm,u32(std::countr_zero(mask.U64()))});
        return true;
    }
    case IR::Opcode::INotEqual64: {
        // Only ballot(predicate) != 0 is reducible to a uniform predicate.
        const auto lhs = inst->Arg(0), rhs = inst->Arg(1);
        auto* vote = lhs.IsImmediate() ? nullptr : lhs.TryInst();
        if (!Shader::Tlou2::Enabled() || !vote || vote->GetOpcode() != IR::Opcode::Ballot ||
            !rhs.IsImmediate() || rhs.Type() != IR::Type::U64 || rhs.U64() != 0) return false;
        return EmitOperand(p, pass_info, vote->Arg(0));
    }
    case IR::Opcode::ShuffleXor:
        // Lane-dependent loads still fail recursively in the scalar walker.
        return Shader::Tlou2::Enabled() && EmitOperand(p, pass_info, inst->Arg(0));
    case IR::Opcode::FPFloor32: return EmitComputeOffsetOp(p, pass_info, inst, OpFPFloor32, 1);
    case IR::Opcode::FPTrunc32: return EmitComputeOffsetOp(p, pass_info, inst, OpFPTrunc32, 1);
    case IR::Opcode::FPAbs32: return EmitComputeOffsetOp(p, pass_info, inst, OpFPAbs32, 1);
    case IR::Opcode::FPNeg32: return EmitComputeOffsetOp(p, pass_info, inst, OpFPNeg32, 1);
    case IR::Opcode::FPAdd32: return EmitComputeOffsetOp(p, pass_info, inst, OpFPAdd32, 2);
    case IR::Opcode::FPSub32: return EmitComputeOffsetOp(p, pass_info, inst, OpFPSub32, 2);
    case IR::Opcode::FPMul32: return EmitComputeOffsetOp(p, pass_info, inst, OpFPMul32, 2);
    case IR::Opcode::FPMin32: return EmitComputeOffsetOp(p, pass_info, inst, OpFPMin32, 2);
    case IR::Opcode::FPMax32: return EmitComputeOffsetOp(p, pass_info, inst, OpFPMax32, 2);
    case IR::Opcode::FPFma32: return EmitComputeOffsetOp(p, pass_info, inst, OpFPFma32, 3);
    case IR::Opcode::SelectF32: return EmitComputeOffsetOp(p, pass_info, inst, OpSelectF32, 3);
    case IR::Opcode::SelectU32: return EmitComputeOffsetOp(p, pass_info, inst, OpSelectU32, 3);
    case IR::Opcode::IEqual32: return EmitComputeOffsetOp(p, pass_info, inst, OpIEqual32, 2);
    case IR::Opcode::INotEqual32: return EmitComputeOffsetOp(p, pass_info, inst, OpINotEqual32, 2);
    case IR::Opcode::SLessThan32: return EmitComputeOffsetOp(p, pass_info, inst, OpSLessThan32, 2);
    case IR::Opcode::SGreaterThan32: return EmitComputeOffsetOp(p, pass_info, inst, OpSGreaterThan32, 2);
    case IR::Opcode::SLessThanEqual32: return EmitComputeOffsetOp(p, pass_info, inst, OpSLessThanEqual32, 2);
    case IR::Opcode::SGreaterThanEqual32: return EmitComputeOffsetOp(p, pass_info, inst, OpSGreaterThanEqual32, 2);
    case IR::Opcode::ConvertU32F32: return EmitComputeOffsetOp(p, pass_info, inst, OpFloatToUnsigned, 1);
    case IR::Opcode::ULessThan32: return EmitComputeOffsetOp(p, pass_info, inst, OpULessThan32, 2);
    case IR::Opcode::UGreaterThan32: return EmitComputeOffsetOp(p, pass_info, inst, OpUGreaterThan32, 2);
    case IR::Opcode::ULessThanEqual32: return EmitComputeOffsetOp(p, pass_info, inst, OpULessThanEqual32, 2);
    case IR::Opcode::UGreaterThanEqual32: return EmitComputeOffsetOp(p, pass_info, inst, OpUGreaterThanEqual32, 2);
    case IR::Opcode::LogicalNot: return EmitComputeOffsetOp(p, pass_info, inst, OpLogicalNot, 1);
    case IR::Opcode::LogicalAnd: return EmitComputeOffsetOp(p, pass_info, inst, OpLogicalAnd, 2);
    case IR::Opcode::LogicalOr: return EmitComputeOffsetOp(p, pass_info, inst, OpLogicalOr, 2);
    case IR::Opcode::IAdd32: return EmitComputeOffsetOp(p, pass_info, inst, OpAdd, 2);
    case IR::Opcode::ISub32: return EmitComputeOffsetOp(p, pass_info, inst, OpSub, 2);
    case IR::Opcode::IMul32: return EmitComputeOffsetOp(p, pass_info, inst, OpMul, 2);
    case IR::Opcode::ShiftLeftLogical32: return EmitComputeOffsetOp(p, pass_info, inst, OpShl, 2);
    case IR::Opcode::ShiftRightLogical32: return EmitComputeOffsetOp(p, pass_info, inst, OpShr, 2);
    case IR::Opcode::BitwiseAnd32: return EmitComputeOffsetOp(p, pass_info, inst, OpAnd, 2);
    case IR::Opcode::BitwiseOr32: return EmitComputeOffsetOp(p, pass_info, inst, OpOr, 2);
    case IR::Opcode::BitwiseXor32: return EmitComputeOffsetOp(p, pass_info, inst, OpXor, 2);
    case IR::Opcode::FindILsb32:
        ABORT_ON_FAILURE(EmitOperand(p, pass_info, inst->Arg(0)));
        p.push_back(OpFindILsb32);
        return true;
    case IR::Opcode::BitwiseNot32: return EmitComputeOffsetOp(p, pass_info, inst, OpNot, 1);
    case IR::Opcode::BitCastF32U32:
    case IR::Opcode::BitCastU32F32:
        return EmitOperand(p, pass_info, inst->Arg(0));
    case IR::Opcode::ConvertS32F32:
    case IR::Opcode::ConvertF32S32:
    case IR::Opcode::ConvertF32U32:
        ABORT_ON_FAILURE(EmitOperand(p, pass_info, inst->Arg(0)));
        p.push_back(inst->GetOpcode() == IR::Opcode::ConvertS32F32 ? OpFloatToSigned :
                    inst->GetOpcode() == IR::Opcode::ConvertF32S32 ? OpSignedToFloat : OpUnsignedToFloat);
        return true;
    case IR::Opcode::UMulHi: return EmitComputeOffsetOp(p, pass_info, inst, OpUMulHi, 2);
    case IR::Opcode::SMin32: return EmitComputeOffsetOp(p, pass_info, inst, OpSMin, 2);
    case IR::Opcode::SMax32: return EmitComputeOffsetOp(p, pass_info, inst, OpSMax, 2);
    case IR::Opcode::ReadLane:
    case IR::Opcode::ReadFirstLane: {
        // The walker knows only scalar data. It cannot evaluate a varying
        // attribute or assume that lane zero is the first active lane.
        auto src = inst->Arg(0);
        if (inst->GetOpcode() == IR::Opcode::ReadLane && inst->Arg(1).IsImmediate()) {
            const u32 lane = inst->Arg(1).U32();
            if (lane >= 64) return false;
            for (unsigned depth = 0; depth < 64 && !src.IsImmediate(); ++depth) {
                auto* write = src.TryInst();
                if (!write || write->GetOpcode() != IR::Opcode::WriteLane) break;
                if (!write->Arg(2).IsImmediate() || write->Arg(2).U32() >= 64) return false;
                if (write->Arg(2).U32() == lane) {
                    src = write->Arg(1);
                    break;
                }
                src = write->Arg(0);
            }
        }
        if (!src.IsImmediate() && !src.TryInst()) return false;
        return EmitOperand(p, pass_info, src);
    }
    case IR::Opcode::UMin32: return EmitComputeOffsetOp(p, pass_info, inst, OpUMin, 2);
    case IR::Opcode::UMax32: return EmitComputeOffsetOp(p, pass_info, inst, OpUMax, 2);
    case IR::Opcode::ShiftRightArithmetic32:
        return Tlou2::Enabled() && EmitComputeOffsetOp(p, pass_info, inst, OpArithmeticShift, 2);
    case IR::Opcode::LogicalXor:
        return Tlou2::Enabled() && EmitComputeOffsetOp(p, pass_info, inst, OpLogicalXor, 2);
    case IR::Opcode::BitFieldSExtract:
        return Tlou2::Enabled() && EmitComputeOffsetOp(p, pass_info, inst, OpBitFieldExactS, 3);
    case IR::Opcode::BitFieldUExtract:
        return EmitComputeOffsetOp(p, pass_info, inst,
            Tlou2::Enabled() ? OpBitFieldExactU : OpBitFieldUExtract, 3);
    default:
        ++pass_info.opBlocked;
        LOG_ERROR(Render_Recompiler, "Unexpected instruction for offset computation, {}",
                  magic_enum::enum_name(inst->GetOpcode()));
        return false;
    }
}

// Shared by adjacent and computed pointer walks. Snapshot ordinary scalar
// data only, retaining the actual GPU index and sparse stride in metadata.
static bool SnapshotBoundedScalar(IR::Inst* read, IR::Value index, PassInfo& pass_info,
                                  SrtProgram& p, SrtProgress& progress) {
    if (!Tlou2::Enabled() || read->GetOpcode()!=IR::Opcode::ReadConst ||
        pass_info.non_scalar_reads.contains(read)) return false;
    const auto range=Tlou2::BoundScalarTable(index);
    if (!range) return false;
    const u32 count=(range->last-range->first)/range->stride+1;
    if (u32(pass_info.dst_off_dw)+count>=65535 ||
        pass_info.dst_off_dw+count>16384) return false;
    const u32 first_slot=pass_info.dst_off_dw;
    for (u32 i=0;i<count;++i)
        p.insert(p.end(),{OpCopyImm,range->first+i*range->stride,pass_info.dst_off_dw++});
    SetFlatbufOffset(read,first_slot);
    pass_info.scalar_tables.push_back({first_slot,range->first,count,range->stride});
    ++progress.indexed;
    return true;
}

static void VisitPointer(const IR::Value& off_dw, IR::Inst* subtree, PassInfo& pass_info,
                         SrtProgram& p, SrtProgress& progress) {
    const auto begin = p.size();
    const auto before = pass_info.dst_off_dw;
    if (subtree->GetOpcode() == IR::Opcode::ReadConst && subtree->Flags<u16>() == 0 ||
        subtree->GetOpcode() == IR::Opcode::ReadConstBuffer &&
            subtree->Flags<IR::BufferInstInfo>().flatbuf_off_dw == 0) {
        return;
    }
    if (off_dw.IsImmediate()) {
        p.insert(p.end(), {OpPushImm, off_dw.U32()});
    } else {
        SrtProgram offset;
        if (!ComputeOffset(offset, pass_info, off_dw)) {
            LOG_ERROR(Render_Recompiler, "Failed to compute offset for SRT walker");
            return;
        }
        p.insert(p.end(), offset.begin(), offset.end());
        p.push_back(OpPushDyn);
    }
    auto* use_list = pass_info.GetUsesAsPointer(subtree);
    ASSERT(use_list);
    for (auto [src_off_dw, use] : *use_list) {
        if (GetFlatbufOffset(use)) continue;
        if (src_off_dw.IsImmediate()) {
            p.insert(p.end(), {OpCopyImm, src_off_dw.U32(), pass_info.dst_off_dw});
        } else {
            SrtProgram offset;
            if (!ComputeOffset(offset, pass_info, src_off_dw)) {
                if (SnapshotBoundedScalar(use,src_off_dw,pass_info,p,progress)) continue;
                ++progress.missed;
                continue;
            }
            ++progress.indexed;
            p.insert(p.end(), offset.begin(), offset.end());
            p.insert(p.end(), {OpCopyDyn, pass_info.dst_off_dw});
        }
        SetFlatbufOffset(use, pass_info.dst_off_dw++);
    }
    for (const auto [src_off_dw, use] : *use_list) {
        if (pass_info.GetUsesAsPointer(use)) {
            VisitPointer(src_off_dw, use, pass_info, p, progress);
        }
    }
    if (pass_info.dst_off_dw == before) {
        p.resize(begin);
    } else {
        p.push_back(OpPop);
    }
}

// Emit a read from the exact low/high expressions, not from an assumed
// adjacent 64-bit load. Both halves and the offset must be walker-computable.
static bool VisitComputedPointer(IR::Inst* read, PassInfo& pass_info,
                                 SrtProgram& program, SrtProgress& progress) {
    if (GetFlatbufOffset(read)) return true;
    const auto* base=read->Arg(0).TryInst();
    if (!base || base->NumArgs()<2 ||
        (base->GetOpcode()!=IR::Opcode::CompositeConstructU32x2 &&
         base->GetOpcode()!=IR::Opcode::CompositeConstructU32x4)) return false;
    SrtProgram words, offset;
    if (!EmitOperand(words,pass_info,base->Arg(0)) ||
        !EmitOperand(words,pass_info,base->Arg(1))) return false;
    const auto index=read->Arg(1);
    const bool cpu_index=index.IsImmediate() || ComputeOffset(offset,pass_info,index);
    if (pass_info.dst_off_dw >= 16384) return false;
    const size_t start=program.size();
    program.insert(program.end(),words.begin(),words.end());
    program.push_back(OpPushComputed);
    if (!cpu_index) {
        // The two pointer words can be CPU-uniform even if the index is
        // selected in a GPU loop. The previous computed path rejected
        // this entire class, unlike the adjacent path.
        if (!SnapshotBoundedScalar(read,index,pass_info,program,progress)) {
            program.resize(start);
            return false;
        }
        program.push_back(OpPop);
        return true;
    }
    if (index.IsImmediate()) program.insert(program.end(),{OpCopyImm,index.U32()});
    else {
        program.insert(program.end(),offset.begin(),offset.end());
        program.push_back(OpCopyDyn);
    }
    program.push_back(pass_info.dst_off_dw);
    SetFlatbufOffset(read,pass_info.dst_off_dw++);
    ++progress.indexed;
    if (pass_info.GetUsesAsPointer(read)) VisitPointer(index,read,pass_info,program,progress);
    program.push_back(OpPop);
    return true;
}

static void GenerateSrtProgram(Info& info, PassInfo& pass_info) {
    if (pass_info.srt_roots.empty() && pass_info.computed_pointer_reads.empty()) {
        return;
    }
    SrtProgram program{SrtMagic};
    pass_info.dst_off_dw = NUM_USER_DATA_REGS;
    ASSERT(pass_info.dst_off_dw == info.srt_info.flattened_bufsize_dw);
    // An index can depend on a constant reached through a later root.
    // Append only newly resolved loads, preserving the initial slot layout.
    SrtProgress progress{};
    u32 retries = 0;
    for (;;) {
        const auto before = pass_info.dst_off_dw;
        progress.missed = 0;
        pass_info.phiBlocked = pass_info.flatBlocked = pass_info.opBlocked = 0;
        pass_info.phiCause = "none";
        for (const auto& [sgpr_base, root] : pass_info.srt_roots) {
            VisitPointer(IR::Value(static_cast<u32>(sgpr_base)), root, pass_info, program, progress);
        }
        for (auto* read:pass_info.computed_pointer_reads)
            if (!VisitComputedPointer(read,pass_info,program,progress)) ++progress.missed;
        if (!progress.missed || before == pass_info.dst_off_dw || retries == 8) break;
        ++retries;
    }
    if (progress.indexed || progress.missed) {
        std::fprintf(stderr, "GOW2018 SRT: hash=%#llx indexed=%u unresolved=%u retries=%u phiResolved=%u phiBlocked=%u cause=%s flatBlocked=%u unsupported=%u\n",
                     static_cast<unsigned long long>(info.pgm_hash), progress.indexed,
                     progress.missed, retries, pass_info.phiResolved, pass_info.phiBlocked,
                     pass_info.phiCause, pass_info.flatBlocked, pass_info.opBlocked);
    }
    program.push_back(OpEnd);
    const size_t size = program.size() * sizeof(u32);
    info.srt_info.walker_func = RegisterWalkerCode(reinterpret_cast<const u8*>(program.data()), size);
    info.srt_info.walker_func_size = size;
    info.srt_info.flattened_bufsize_dw = pass_info.dst_off_dw;
    info.scalar_tables = std::move(pass_info.scalar_tables);
}

#endif

static bool IsReadConstSource(const IR::Value base) {
    auto* inst = base.TryInst();
    if (!inst) {
        return false;
    }
    return inst->GetOpcode() == IR::Opcode::GetUserData ||
           inst->GetOpcode() == IR::Opcode::ReadConst ||
           inst->GetOpcode() == IR::Opcode::ReadConstBuffer;
}

void SimplifyReadConstAddressAdd(IR::Inst& inst) {
    // This handles the following pattern by combining the addition with the offset
    // s_add_u32    s12, s2, <offset>
    // s_addc_u32   s13, s3, 0
    // s_load_dword s16, s[12:13], 0x0

    if (inst.GetOpcode() != IR::Opcode::ReadConst) {
        return;
    }
    IR::Inst* addr = inst.Arg(0).TryInst();
    if (!addr || addr->GetOpcode()!=IR::Opcode::CompositeConstructU32x2) return;
    IR::Inst* hi = addr->Arg(1).TryInst();
    IR::Inst* lo = addr->Arg(0).TryInst();
    if (!hi || !lo) {
        return;
    }

    if (lo->GetOpcode() != IR::Opcode::IAdd32 || hi->GetOpcode() != IR::Opcode::IAdd32) {
        return;
    }

    IR::Value add_offset;
    IR::Value base;
    if (base = lo->Arg(0); IsReadConstSource(base)) {
        add_offset = lo->Arg(1);
    } else if (base = lo->Arg(1); IsReadConstSource(base)) {
        add_offset = lo->Arg(0);
    } else {
        return;
    }

    IR::Inst* sel = hi->Arg(1).TryInst();
    if (!sel || sel->GetOpcode() != IR::Opcode::SelectU32) {
        return;
    }

    IR::Value sel_true = sel->Arg(1);
    IR::Value sel_false = sel->Arg(2);
    if (!sel_true.IsImmediate() || !sel_false.IsImmediate() || sel_true.U32() != 1 ||
        sel_false.U32() != 0) {
        return;
    }

    if (Tlou2::Enabled()) {
        // The high word must contain exactly the carry of this low-word
        // addition, not an arbitrary select. The shift must not round a
        // byte address down or discard a carry from the combined offset.
        const auto* carry=sel->Arg(0).TryInst();
        if (!carry || carry->GetOpcode()!=IR::Opcode::ULessThan32 ||
            carry->Arg(0)!=IR::Value{lo} ||
            (carry->Arg(1)!=base && carry->Arg(1)!=add_offset) ||
            !IsReadConstSource(hi->Arg(0))) return;
        const auto bytes=Tlou2::BoundScalarTable(add_offset,1u<<30);
        if (!bytes || (bytes->first&3u) ||
            (bytes->first!=bytes->last && (bytes->stride&3u))) return;
        for (const auto& [user,operand]:addr->Uses()) {
            if (user->GetOpcode()!=IR::Opcode::ReadConst || operand!=0) return;
            const auto index=Tlou2::BoundScalarTable(user->Arg(1),1u<<30);
            if (!index || u64(index->last)+(bytes->last>>2)>0x3fffffffu) return;
        }
    }
    addr->SetArg(0, base);
    addr->SetArg(1, hi->Arg(0));
    for (auto [user, operand] : addr->Uses()) {
        ASSERT(user->GetOpcode() == IR::Opcode::ReadConst && operand == 0);
        IR::IREmitter ir{*user->GetParent(), IR::Block::InstructionList::s_iterator_to(*user)};
        IR::U32 offset = IR::U32{user->Arg(1)};
        IR::U32 dw_add_offset =
            add_offset.IsImmediate()
                ? ir.Imm32(add_offset.U32() >> 2u)
                : IR::U32{ir.ShiftRightLogical(IR::U32{add_offset}, ir.Imm32(2u))};
        if (offset.IsImmediate() && dw_add_offset.IsImmediate()) {
            user->SetArg(1, ir.Imm32(offset.U32() + dw_add_offset.U32()));
        } else {
            user->SetArg(1, ir.IAdd(offset, dw_add_offset));
        }
    }
}

} // Anonymous namespace

static bool AdjacentPointerWords(IR::Value low, IR::Value high, PassInfo& info) {
    const auto* a=low.TryInst();
    const auto* b=high.TryInst();
    if (!a || !b || a->GetOpcode()!=b->GetOpcode()) return false;
    if (a->GetOpcode()==IR::Opcode::GetUserData)
        return u32(a->Arg(0).ScalarReg())+1==u32(b->Arg(0).ScalarReg()) &&
               u32(b->Arg(0).ScalarReg())<NUM_USER_DATA_REGS;
    if (a->GetOpcode()!=IR::Opcode::ReadConst && a->GetOpcode()!=IR::Opcode::ReadConstBuffer)
        return false;
    const auto equal=[&](IR::Value x, IR::Value y) {
        return x==y || info.gvn_table.GetValueNumber(x)==info.gvn_table.GetValueNumber(y);
    };
    if (!equal(a->Arg(0),b->Arg(0))) return false;
    const auto x=a->Arg(1), y=b->Arg(1);
    if (x.IsImmediate() && y.IsImmediate()) return x.U32()<0x3fffffffu && y.U32()==x.U32()+1;
    // For dynamically calculated addresses the exact expression is safer
    // (including carry/wrap); the computed walker can resolve both words.
    return false;
}

void PrepareSrtOffsetReads(IR::Program& program) {
    if (!Tlou2::Enabled()) return;
    for (auto* block : program.blocks)
        for (auto& op : *block)
            if (op.GetOpcode()==IR::Opcode::ReadConst) SimplifyReadConstAddressAdd(op);
    // Preserve indexed T#/S# expressions for table matching; perform IR
    // replacements before discovery retains references to descriptor words.
    std::unordered_set<const IR::Inst*> protected_reads;
    std::vector<IR::Value> work;
    for (auto* block:program.blocks)
        for (auto& op:*block)
            if (IsImageInstruction(op)) {
                work.push_back(op.Arg(0));
                if (op.GetOpcode()==IR::Opcode::ImageSampleRaw) work.push_back(op.Arg(1));
            }
    while (!work.empty()) {
        auto value=work.back();work.pop_back();
        const auto* def=value.TryInst();
        if (!def || !protected_reads.insert(def).second) continue;
        for (u32 i=0;i<def->NumArgs();++i) work.push_back(def->Arg(i));
    }
    if (const auto count=Tlou2::SplitOffsetReads(program,IsAllowedOffsetInstruction,&protected_reads)) {
        static std::atomic_uint reports{};
        if (reports.fetch_add(1)<48)
            std::fprintf(stderr,"TLOU2 SRT split hash=%016llx reads=%u\n",
                         static_cast<unsigned long long>(program.info.pgm_hash),count);
    }
}

void FlattenExtendedUserdataPass(IR::Program& program, const ResourceDiscoveryList& resources) {
    program.info.scalar_tables.clear();
    auto& post_order = program.post_order_blocks;
    PassInfo pass_info;

    // traverse at end and assign offsets to duplicate readconsts, using
    // vn_to_inst as the source
    boost::container::small_vector<IR::Inst*, 32> all_readconsts, visited;
    std::queue<IR::Inst*> queue;

    for (auto it = post_order.rbegin(); it != post_order.rend(); it++) {
        IR::Block* block{*it};
        for (IR::Inst& inst : *block) {
            if (inst.GetOpcode() != IR::Opcode::ReadConst &&
                inst.GetOpcode() != IR::Opcode::ReadConstBuffer) {
                continue;
            }

            if (inst.GetOpcode() == IR::Opcode::ReadConstBuffer) {
                // Only flatten ReadConstBuffer if it was marked as a sharp source in the
                // resource discovery pass
                auto inst_info = inst.Flags<IR::BufferInstInfo>();
                if (!inst_info.sharp_source) {
                    continue;
                }
            }

            if (!Shader::Tlou2::Enabled()) SimplifyReadConstAddressAdd(inst);

            all_readconsts.push_back(&inst);

            auto offset = inst.Arg(1);
            if (offset.IsImmediate()) {
                continue;
            }

            queue.push(offset.Inst());
            while (!queue.empty()) {
                IR::Inst* inst{queue.front()};
                queue.pop();

                if (inst->GetOpcode() == IR::Opcode::ReadConstBuffer) {
                    auto buffer_inst_info = inst->Flags<IR::BufferInstInfo>();
                    if (!buffer_inst_info.sharp_source.Value()) {
                        all_readconsts.push_back(inst);
                        auto offset = inst->Arg(1);
                        if (!offset.IsImmediate()) {
                            auto arg_inst = offset.Inst();
                            if (std::ranges::find(visited, arg_inst) == visited.end()) {
                                visited.push_back(arg_inst);
                                queue.push(arg_inst);
                            }
                        }
                    }
                    continue;
                }
                if (inst->GetOpcode() == IR::Opcode::GetUserData ||
                    inst->GetOpcode() == IR::Opcode::ReadConst ||
                    !IsAllowedOffsetInstruction(inst)) {
                    continue;
                }
                for (size_t arg = inst->NumArgs(); arg--;) {
                    const IR::Value arg_value = inst->Arg(arg);
                    if (arg_value.IsImmediate()) {
                        continue;
                    }
                    IR::Inst* arg_inst = arg_value.Inst();
                    if (std::ranges::find(visited, arg_inst) == visited.end()) {
                        visited.push_back(arg_inst);
                        queue.push(arg_inst);
                    }
                }
            }
        }
    }

    for (auto inst : all_readconsts) {
        if (pass_info.DeduplicateInstruction(inst) != inst) {
            // This is a duplicate of a readconst we've already visited
            continue;
        }

        IR::Inst* base = inst->Arg(0).TryInst();
        // ADDR64 is per lane; do not send its computed address to the CPU
        // SRT walker, including when compiling on the x86 reference host.
        if (Tlou2::Enabled() && base && base->GetOpcode()==IR::Opcode::UnpackUint2x32)
            continue;
#ifndef ARCH_X86_64
        if (Tlou2::Enabled()) {
            if (!base || base->NumArgs()<2 ||
                (base->GetOpcode()!=IR::Opcode::CompositeConstructU32x2 &&
                 base->GetOpcode()!=IR::Opcode::CompositeConstructU32x4) ||
                !AdjacentPointerWords(base->Arg(0),base->Arg(1),pass_info)) {
                pass_info.computed_pointer_reads.push_back(inst);
                continue;
            }
        }
#endif
        if (auto* inst = base->Arg(0).TryInst();
            inst && inst->GetOpcode() == IR::Opcode::ReadFirstLane) {
            continue;
        }
        ASSERT_MSG(IsReadConstSource(base->Arg(0)), "ReadConst base low not from constant memory");
        ASSERT_MSG(IsReadConstSource(base->Arg(1)), "ReadConst base high not from constant memory");

        IR::Inst* ptr_lo = base->Arg(0).Inst();
        ptr_lo = pass_info.DeduplicateInstruction(ptr_lo);

        auto ptr_uses_kv = pass_info.pointer_uses.try_emplace(ptr_lo, PassInfo::PtrUserList{});
        PassInfo::PtrUserList& user_list = ptr_uses_kv.first->second;

        user_list[inst->Arg(1)] = inst;

        if (ptr_lo->GetOpcode() == IR::Opcode::GetUserData) {
            IR::ScalarReg ud_reg = ptr_lo->Arg(0).ScalarReg();
            pass_info.srt_roots[ud_reg] = ptr_lo;
        }
    }

    if (Tlou2::Enabled()) {
        // Mark every read on a descriptor/pointer dependency chain. This
        // traverses the full expression DAG, including cyclic phis, once.
        // GVN maps duplicates to the same canonical read before allocation.
        std::vector<IR::Value> work;
        std::unordered_set<IR::Inst*> visited;
        for (const auto& resource:resources) {
            if (resource.user && resource.user->NumArgs()) work.push_back(resource.user->Arg(0));
            for (const auto& sharp:resource.sharps)
                for (u32 i=0;i<sharp.num_dwords;++i) work.push_back(sharp.dwords[i]);
        }
        for (auto* read:all_readconsts) {
            work.push_back(read->Arg(0));
            work.push_back(read->Arg(1));
        }
        while (!work.empty()) {
            auto v=work.back(); work.pop_back();
            auto* def=v.TryInst();
            if (!def || !visited.insert(def).second) continue;
            if (def->GetOpcode()==IR::Opcode::ReadConst ||
                def->GetOpcode()==IR::Opcode::ReadConstBuffer)
                pass_info.non_scalar_reads.insert(pass_info.DeduplicateInstruction(def));
            for (u32 i=0;i<def->NumArgs();++i) work.push_back(def->Arg(i));
        }
    }
    GenerateSrtProgram(program.info, pass_info);

    // Assign offsets to duplicate readconsts
    for (IR::Inst* readconst : all_readconsts) {
        ASSERT(pass_info.vn_to_inst.contains(pass_info.gvn_table.GetValueNumber(readconst)));
        IR::Inst* original = pass_info.DeduplicateInstruction(readconst);
        SetFlatbufOffset(readconst, GetFlatbufOffset(original));
    }

    program.info.RefreshFlatBuf();
}

} // namespace Shader::Optimization
