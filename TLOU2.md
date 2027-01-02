# TLOU2 Android compatibility branch

Experimental ARM64/Bionic runtime based on GOW 2018 at 6121a584. The launcher uses the separate com.daedalus.tlou2 package. Device boot, frame output, GPU stability and fog rendering remain unverified. This branch contains no game files.

## Title profiles

The merged game directory determines the title and version. TLOU2 skips the GOW version check, WAD path, resolution writes and driver generation selection. The runtime prepares a separate linked image and graphics cache. It reads the requested flexible memory from the process parameters. The default Pro model is a working assumption. Set DAEDALUS_RETAIL_MEMORY=base for comparison.

- CUSA07820 01.09 uses Mobile 720p with a 30 FPS target. TLOU2_RESOLUTION=native opts out.
- CUSA07820, CUSA10249, CUSA13986 and CUSA14006 01.09 use the idle-worker sleep policy. TLOU2_JOB_SPIN=1 opts out.
- Each patch group requires every expected value in the decoded ELF and the linked image. A mismatch skips the entire affected group. Other revisions use neither patch group.
- Dynamic image tables depend on the Vulkan device features. The title profile checks whether a light record contains a texture before fetching its descriptor. Existing pitch, mapping and format checks remain in place.

## Reference and validation

The reference is [Bachata S4 v0.2.8](https://github.com/JICA98/Bachata-S4/releases/tag/v0.2.8), including TheLastOfUsPartII_Resolution720.xml, the Mobile 720p preset and the behavior of ApplyLastOfUs2JobWorkerSleep and GetTableSharp. This is an independent adaptation to Daedalus. The release source revision 6196df92e was unavailable for a source comparison. Memory accounting follows the public [ARM64 core](https://github.com/zenithblue-oss/shadps4-arm64/tree/be6bc2e9c60799e071dd2fafa6216e8d80ec619c). Integer comparison dispatch extends the existing Daedalus translator.

Run `bash tests/tlou2/check.sh .` from the repository root on Linux with Python 3, GCC and C++20. The suite uses synthetic images, memory maps, flag combinations and a CPU model of shader comparisons. It cannot validate Android execution. Before distribution, check the actual imports, memory budget, applied group counts, first frame and lighting on device.

## R2 GPU compatibility

The Bionic launcher selects DAEDALUS_TLOU2_GPU and fresh gpu-r2 and mesa-r2 caches for the TLOU2 profile. The reference APK is Bachata S4 v0.2.8 (SHA-256 484c11d66e236a62b2e88e9c6013bd4eaa50dcf1793ad62594aad9bfadab3b9f).

- The fog shader matches the upper hash word 0x68c5b04e. Before resource tracking, replace its scalar U32, scalar F32 and formatted F32 buffer reads with the full-range HTile encoding 0xfffc000f. The formatted vector has zeroes in the remaining lanes. HTile fills use the same encoding throughout this profile.
- The list guard matches the lower hash word 0x4418b57b. Skip that compute dispatch only with at least two user words and a captured word 16 above 128.
- Reject unsupported color and vertex formats. The Daedalus draw path also keeps a copy of the checked vertex descriptors through recording and uses the runtime fault handler for indirect descriptor loads. Rejected work can cause missing geometry or effects. Check those cases on device.

Run `bash tests/tlou2/check_gpu.sh` on Linux with GCC 14, the GPU dependencies and initialized submodules. Pass extra include paths as absolute -I arguments. Set FMT_SOURCE to the absolute path of fmt/src/format.cc to build fmt from source. The harness uses the real IR and vertex fetch code with both profile states. On Linux x86-64 it also tests an inaccessible descriptor page. It does not execute Vulkan or verify which shader variants the game submits.

## R3 depth metadata

Bachata's HandOverHtileMeta preserves HTile ownership during an alias swap. In Daedalus the TLOU2 profile transfers the live slice mask and ownership after a depth overlap copy or image expansion, before the old image is freed. The guest image address must match, the destination HTile address must match or be unset, and the source must still own the record. Rebinding to a different HTile address releases the previous owned record. The GPU suite tests the transfer using a robin map, including conflicting addresses, stale owners and partially cleared slices. Device validation still needs a scene that reuses depth memory.

## R5 and R6

R5 accounts for the loaded image against flexible memory before guest entry.
For CUSA07820 01.09 the linked modules occupy 77,447,168 bytes of the 206 MiB
request. The remaining 138,559,488 bytes avoid the unsigned startup underflow.

R6 selects Precise buffer readbacks (2) for the TLOU2 launcher. In the reference
0.2.8 ARM64 runtime, Core::Emulator::Run enables tlou2_uc4_paths for IsLastOfUs2
unless nd_uc4_off is set. IsUncharted4Engine then selects the precise override
unless uc4_readbacks_relaxed is set. GetReadbacksMode returns 2 for that override.
This is independent of linear image downloads. Daedalus handles a CPU read fault
through PageManager, Rasterizer::ReadMemory and BufferCache::ReadMemory. Confirm
GPU completion, stalls and first frame on a device. Audio3D and Vdecsw imports
remain unresolved and may stop execution if called.

The reference meta_write_run path also updates metadata clear state without
consuming the dispatch. R6 keeps that compute work for TLOU2 and visits every
written metadata target. The CPU harness checks both profile states, two
outputs, metadata reads and the existing XOR exclusion.

## R7 fiber startup

The R5 device log confirmed 63.86 MiB of code and global data and reached
CreateFiber line 455 after mapping all 100 stacks. The guest did not log
the exact return code. On CUSA07820 01.09 only, a fingerprinted FEX hook at
0x328a constructs the name and default options natively and calls the fiber
service directly. It resumes at the original result test at 0x32ea. No error
is forced to success. The hook only changes the in-memory guest mapping.
Check for bridge=active, successful creations 1, 36, 37 and 100, or a failure
code. The host test simulates the dispatcher and does not exercise FEX JIT.

## R8

The R7 device log showed a null job object with a valid entry and 512 KiB
stack. On the verified CUSA07820 01.09 wrapper, R8 tracks the original
100-object array and restores a lost pointer for the same scheduler. The
allocation and first loop are fingerprinted independently of the wrapper.
On a missing initial allocation the bridge can reserve 64,000 bytes in low VA.
The original return test remains active. Check the fiber counters in the log.

The [ARM launcher](https://github.com/Boboetto/TLOU2-ARM-Launcher/tree/f1328f53ad93c80ca9cf1891886f642a973700aa)
publishes shadPS4 changes in patches/0001-shadps4-linux-arm64-and-cross-build.patch.
R8 incorporates the GPL readlane elimination fix and adapts wave writes,
stencil masks, LDS fallback, computed descriptor fields and array bounds.
The launcher's 768 MiB texture profile uses a different table location here.
Validate all four rows in the ELF and linked image before applying it.
TLOU2_TEXTURE_POOL=original leaves the layout alone.

Audio3d and Vdecsw follow the ABI in [shadPS4](https://github.com/shadps4-emu/shadPS4/tree/c8cca1063f9f821761dde6dbda08a19781f121de/src/core/libraries).
Audio is a stereo mix. Video uses synchronous FFmpeg AVC decoding with
queued input completions and NV12 outputs. HEVC and spatial HRTF are not
implemented. The filesystem scheduling request is a host-managed hint.
The PlayGo dialog uses local installation state. The host tests in tests/tlou2
simulate the dispatcher and audio. For video, compile video.c with the same
FFmpeg 7.1 libraries as the APK and run at repository root with tests/data/tiny.h264.
Android boot, presentation, timing and rendering still need device validation.

## R54 graphics source checkpoint (no APK)

The historical R51 diagnostics contained 82 unique unresolved SRT shader
identifiers, 120 reports and 2,226 unresolved operations before dead-code
elimination (858 PHI-dependent, 1,183 flat dependencies and 185 unsupported).
These are not counts of failed draws or live unresolved shader instructions.
Use `tests/tlou2/audit_srt_hashes.py` to regenerate the inventory from a local
log and optional frame trace/reference patch. A trace identifier or matching
low 32-bit word is not proof of a matching full shader hash.

Bachata v0.2.8 ARM64 disassembly of FlattenExtendedUserdataPass at 0x3877828
calls MatchSharpTable with four words and 16-byte stride, checks alignment and
accepts lengths 1 through 24; subsequent calls at 0x3877a50, 0x3877a78,
0x3877aa0 and 0x3877ac8 materialize four words per entry. The 32-byte image
table path is distinct. Daedalus now recognizes proven finite V# tables for
read-only buffer operations, retaining all four correlated descriptor words,
and rejects unbounded domains or requests beyond descriptor budget. No
arbitrary address, buffer stores or atomics are substituted. Computed SRT
pointer paths resolve both actual words rather than assuming adjacent SGPRs.
Carry folding requires proof of alignment and matching carry expression.

The Linux launcher patch at revision 3f2e5e6bf0 also handles partial GPU
texture writes. The Android adaptation invalidates overlapping uploaded
textures for 256-byte to 64-MiB writes while preserving GPU-rendered,
GPU-dirty and aliased image ownership. This targets stale streaming mips
without globally discarding render targets. No SYSMEM changes.

Explicit local GPU capture now saves exact-hash metadata-validated GCN for
all pipeline stages with live unresolved reads or incomplete descriptors,
within 128 shaders / 16 MiB per capture thread. Shader metadata version is
54. Tests cover the portable interpreter, bounded buffer descriptor selection,
partial texture invalidation and the capture path. The reference cache
and historical captures do not contain the 82 original GCN programs; no
claim is made that all shader variants or visual defects have been validated.

## R55 comparative synthetic graphics checkpoint

The portable walker now preserves a 32-bit SRT bitfield extraction instead of
masking its width to zero. It supports signed extraction, arithmetic shifts and
logical XOR in the TLOU2 path. Other profiles retain the old opcode selection.
The Linux offset evaluator also recognizes signed arithmetic shifts. A directly
self-referencing PHI can retain the finite range of its entry values; a computed
induction edge must still have an independent finite bound.

The bounded scalar snapshot path is shared between adjacent and computed pointer
walks. A pointer composed from two uniform words can now snapshot a dynamically
indexed but proven finite data table; descriptor and pointer dependency words
remain excluded from this fallback. Shader metadata version is 55.

The Linux texture-cache selector chooses the newest valid exact-size overlapping
image instead of the first registration. The same selection is used here in
the TLOU2 profile, retaining the original behavior outside it.

Comparative checks (without an Android device):

- `python3 tests/tlou2/srt_arithmetic.py --baseline 3872ff6`: R54 reads
  synthetic value 10 instead of 40 on width 32; current reads 40. All 6,720
  legal signed/unsigned field cases match the independent integer model.
- `python3 tests/tlou2/image_range.py --baseline 3872ff6`: R54 returns the
  older image ID 1 despite a newer valid exact allocation; current selects ID 2.
- `python3 tests/tlou2/turnip_prefetch.py CURRENT --reference REFERENCE`:
  exercises the actual IR3 eligibility functions (64 bindless combinations).
  Both saved Linux and Bachata Gen8 reference sources accept seven unproven
  combinations; the corrected source accepts zero, preserves the proven
  valid case and passes the nonbindless boundary checks. The test covers the
  driver correction already introduced in R53, not a new driver change.
- Full host IR suite, original and TLOU2 profiles, including computed pointer
  scalar table expansion with four entries, descriptor exclusion, and rollback
  of unresolved requests; HTile, HDR and layered light checks pass.

These tests are the comparative acceptance gate. They do not count each of the
82 historical real shader IDs as resolved, since their original programs are not
in the synthetic fixture. No device test is required to continue the source work.

The R51 capture also identified the compute shader 0x306c42603ba4ae00 using
a 64-entry sampled table at SGPR pair 0:1 with offset 0, stride 32 and all 64
slots bound. The recovered source had a default of 32. R55 restores 64 only
for this exact historical layout with a sufficient descriptor budget, reserving
three 31-extra-descriptor units instead of one. Other shaders retain their
existing table size. The layout now stores independent flat slots for pointer
and V# count words rather than assuming physical adjacency. Synthetic tests
admit both two-word and four-word scattered layouts, reject inconsistent roots
and bounds, and verify the correct 40-bit address and record count.

`python3 tests/tlou2/table_budget.py --baseline 3872ff6` exercises the exact
production allocation function with synthetic device limits. R54 allocates
32 entries (272 flattened words); R55 allocates 64 (528 words), rejects two
available budget units and accepts three, retains 32 for unrelated hashes,
rejects snapshot overflow and reuses the existing table without new allocation.

## R56 source checkpoint (not an APK)

Reconstruct correlated V#, T# and S# PHIs/selects for read-only operations
with a bounded binding budget. Rebuild uniform branch-local constants at the
actual use and preserve incoming edge order. Do not duplicate stores or
atomics or hoist GPU-varying loads. Normalize/split SRT reads before resource
discovery retains IR references, preserving texture table expressions.
Descriptor fetches now check actual flat-buffer bounds and do not interpret
arbitrary instruction flags as slots. Shader metadata version 56.

Synthetic host and GPU-IR suites passed on the restored R55 baseline.
The same branch-local V# test was rejected by R55 and accepted by R56;
R55 interpreted a PHI type flag as slot 512, R56 rejects it. Tests exercise
8 correlated image/sampler cases (full descriptors, R128, sampler-only,
reordered edges, mismatches and resource-budget exhaustion). The 82 original
GCN programs are not in the available captures: these are synthetic
regressions, not a claim of 82 successful shader replays. No intermediate APK.
The existing published R45 driver archive remains selected until a replacement
is built and verified. The recovered source and patches are checked in.

## R57 comparative SRT and interpolation source checkpoint (not an APK)

Use full 64-bit instruction flags end to end; the former u32 IR constructor
silently truncated BufferInstInfo.pc and flatbuf_off_dw. The raw SRT pass now
preserves literal/flat-slot distinctions (including zero), correlated address
pairs selected by PHI or Select, and proven bounds. Resource allocation is
transactional; mismatched control flow, invalid alignment, sparse table
interior and handle-budget exhaustion cannot partially allocate descriptors.
Mixed flat/smooth fragment interpolation retains the existing smooth primary
and auxiliary qualifier in the TLOU2 profile, as in the Linux reference.
Shader metadata version 57.

The same host-built GPU IR fixture ran the published R56 pass and the current
pass: seven bounded reads that R56 failed to lower now lower, while four
invalid plans stay rejected. Full original and TLOU2 GPU IR suites passed,
including 64-bit flag preservation, interpolation, fog, HTile, HDR and
layered-light fixtures. These are synthetic tests, not replays of the 82
unavailable original shader programs. No APK was generated.

## R58 MUBUF ADDR64 source checkpoint (not an APK)

The Linux shader frontend reconstructs the full per-lane ADDR64 address
used by character matrices, hair, transparency and particles. The TLOU2
frontend now produces that same 64-bit expression via Addr64Base, instead
of incorrectly taking the two VGPRs as ordinary buffer offset/index.
The CPU walker skips these per-lane expressions, including on the x86
reference host. The final compiler pass converts two bounded cases
(invariant V# base or invariant VGPR base with zero-high displacement)
into an ordinary synchronized SSBO, preserving scalar/immediate offsets,
dword alignment, 40-bit pointer and the full access length. A VGPR absolute
address checks all high bits; V# flags remain masked. Resource allocation
remains atomic. Cache metadata version 58.

R57's real published raw-pass code fails both bounded address forms.
R58 resolves both; six unsafe forms (unknown high, misalignment,
unbounded displacement, excessive range, null base, unaligned scalar)
are rejected. The fixture evaluates 1,024 lane inputs per supported form
against a separate byte-address model. The original profile is unchanged.
Full GPU IR fixture, prior SRT, fog, HDR, HTile and layered-light tests,
host regression suite and ARM64 syntax checks are the acceptance checks.

Arbitrary per-lane absolute addresses are NOT yet implemented without
direct memory access; they stay in live unresolved counts. The SPIR-V
fallback for these newly translated computed addresses returns zero
rather than reading unrelated SGPR0, and is not a correctness solution
for a valid unmapped address. Global DMA and SYSMEM settings are unchanged.
The Linux direct-memory fault/arena mechanism cannot simply be enabled as
a substitute for the still-missing address mapping path. No APK generated.

## R59 ADDR64 carry source checkpoint (not an APK)

Recognize the actual V_ADD_I32 / V_ADDC_U32 producer: the two low-word
addends, the low result's unsigned carry comparison, and the high-word
addition of exactly that 0/1 carry. If the other base is proven zero,
the bounded aligned displacement can be represented by an ordinary
read-only SSBO without losing the high-word carry across 4 GiB.
Unrelated or missing carry, unbounded/unaligned offsets and nonzero
unaccounted base are not accepted. Shader metadata version 59.

The R58 published planner rejects both equivalent correct carry shapes,
whereas R59 accepts them. An independent address model checks 1,024 lane
values for each shape, including carry across the 32-bit boundary; five
unsafe forms remain rejected. Prior R56/R57/R58 fixtures and original
GPU profile, fog, HDR, HTile, layered-light and ARM64 syntax checks pass.
Arbitrary absolute addresses without a bounded inferred base remain
unresolved. No additional DMA/SYSMEM settings or APK.

## R60 two-base ADDR64 source checkpoint (not an APK)

When both the V# and VGPR base words are invariant per draw, snapshot all
four words independently. This also handles a correlated low-word carry
with a nonzero or draw-varying V# base. Recompute the actual base sum on
every draw, reject high bits outside the 40-bit aperture, null/misaligned
addresses and extents outside the aperture. Bind the proven bounded
displacement through the existing synchronized SSBO path; duplicate reads
reuse a single binding with the largest needed extent. This does not
permit arbitrary GPU-varying V# addresses. Shader metadata version 60.

R59 source fails three two-base forms; R60 lowers their six reads. The
fixture checks change of V# to zero at the next draw, four-gigabyte carry,
base overflow and alignment rejection, size growth, and rejects a V#
whose base is not invariant. R58's former low-word offset-limit negative
case is now expressed as a genuinely varying bounded-but-oversize offset:
a known invariant base can correctly be bound at its exact summed address
without allocating the intervening address range.

Original and TLOU2 GPU IR, prior comparative tests, full host suite and
four affected ARM64 syntax checks passed. No SYSMEM or DMA switch and no
APK. Arbitrary GPU-derived pointer values and the original historical 82
shader programs remain outside the verified coverage.

## R61 mixed varying and scalar per-vertex source checkpoint (not an APK)

A decoded fragment shader may read one location via both V_INTERP_P1/P2
and V_INTERP_MOV. The Linux reference reports overlapping qualifier use;
on a device with a real AMD explicit-parameter or KHR barycentric path,
select existing manual interpolation only for overlapping locations in the
TLOU2 profile. This preserves smooth results alongside explicit vertex
reads without switching every fragment input to manual interpolation.
On a device without either vertex-parameter feature, preserve the R57
mixed flat/smooth fallback; Linux's geometry-shader emulation is not
implemented by this change.

Fix scalar per-vertex access in the SPIR-V backend: KHR arrays of scalar
inputs take one array index; AMD loaded scalar values are already scalars,
not vectors that can be extracted. Keep AMD's input shape when both
extensions are available, consistent with the existing AMD-first extension
selection. Cache metadata version 61.

`tests/tlou2/per_vertex.py` compiles the actual R60 source body: scalar
KHR and AMD cases abort; current helper passes both, with six vector
controls preserved. The GPU IR suite checks 2,048 ordered attribute
pairings, 60 scalar/vector vertex/component/path cases, and all existing
SRT/fog/HDR/HTile/layered-light fixtures. Six affected ARM64 translation
units passed syntax checking. Actual 82 historical shader programs and
visual output remain unverified; these are comparative synthetic tests,
not an APK or a claim of complete graphical correctness.

## R62 dynamic SRT fault recovery source checkpoint (not an APK)

The existing indirect-read infrastructure had a forward-progress issue:
the fault resolver calls ObtainBuffer on the faulted page; a 16-KiB
read-only page can use the temporary stream buffer and never be made
resident in the sparse device-address table. ResolveDmaFaultRange now
validates the guest mapping, clips to full sparse pages, splits at arena
boundaries, forces residency, and synchronizes the actual mapped bytes.
The fault bitmap parser retains unserved bits when its output queue
fills; unlike the previous code, the next scan can recover them. Use
512 guest pages per invocation, matching the Linux grouping, and leave
all unvisited words untouched on overflow. The unmodified settings
still disable global DMA; the change is preparation for the selective
dynamic SRT backend, not a claim that arbitrary pointers already work.

Synthetic comparison: 131,072 queued pages, prior parser loses 130,049 on
overflow; current model drains all in 129 scans, with 10,000 arena-boundary
checks plus invalid/partial mapping cases. The actual modified GLSL
compiled to Vulkan 1.2 SPIR-V; ARM64 syntax of buffer cache, fault manager
and rasterizer passed. No SYSMEM, no APK.
