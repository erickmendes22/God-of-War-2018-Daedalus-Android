# TLOU2 graphics / SRT driver source checkpoint

This directory is source-only. The Android driver manifest must not be changed
until a new AArch64 driver has been built and its archive and library hashes
verified. No change to SYSMEM is part of this checkpoint.

## Provenance

* R51 APK `PINNED-DRIVER.json`: Mesa
  `da3f9ea9b11fc3cf1967a4893a6a78d284652d52`, StevenMXZ recipe
  `bd4d551b3bc41a97efe6f54c8314678f3ed32540`, WinlatorComponents source
  `4e51210adc7ee8363c24db1cd0e51e6ebd37e252/turnip-v41`.
  R51 driver library hash:
  `c8e425347e4518f05157c044eae4b87bc1092edbd750658dbe4eac03924a7f7d`.
* Linux comparison: Mesa 26.2.6 `8e87a503ebd91408c88596d1b9eeb5f4c0b2088d`.
* Bachata APK comparison: one bundled Gen8 v5 package uses
  `9c7e022677dfa3abb356c2b6732cbd2e25783d01`.
  The APK contains several drivers: this is **not** evidence that this
  particular package was selected in the user's successful gameplay.

The pinned base is not the final V41 tree. `prepare-v41-source.sh` replays
the source/recipe patches on a clean checkout and checks four intermediate
SHA-256 values from the original build recipe before applying the TLOU2
patches. The two missing local patches named by the R51 manifest have not
been recovered byte-for-byte. The new descriptor patch is independently
reconstructed from the exact source, not attributed to the old binary.

## Graphics findings / scope

| Path | Linux | Bachata Gen8 v5 | V41 / proposed fix |
|---|---|---|---|
| Nonuniform descriptor lowering | No extra IR3 flag-removal pass at this revision | Has NIR nonuniform optimization | R48 preserves nonuniform flags; do not assume that alone fixes SRT |
| Raw descriptor dword load | Does not use V41's helper | Different descriptor read path | Preserves the originating handle's proof before marking the raw load reorderable/speculatable |
| Variable-length descriptor binding | Different implementation | Predicate differs for last binding | Retain V41's correct last-binding rejection, including zero-size scalar dereference |
| Combined texture/sampler | Older path | Overwrites combined validity accumulator | Accumulate validity across both sources |
| Early preamble | Older path | Newer IR3 | Reject unproven texture operations in early preamble and avoid rematerialized unproven descriptor prefetch |
| LRZ | Different older LRZ lifecycle | More recent LRZ | V41 already has partial-clear and depth/stencil safety logic absent from older Linux; no blind downgrade |
| SYSMEM | Has a downstream SYSMEM-specific patch | Different KGSL configuration | No imported SYSMEM change |

## Port-side recovery

The R51 ELF exposes `BoundScalarTable`, `FindSrtGuard`,
`CollectSrtGuards` and `FilterSrtDataSlots`. The scalar lookup design has
been reconstructed with affine stride, overflow checks, finite range proof,
and exclusions for descriptor/pointer dependencies. This is not a byte-for-byte
reconstruction. The branch-based SRT skip mechanism is intentionally not
restored wholesale: the R51 capture exhibits very large counts of empty
buffer bindings, so an unproven skip is not acceptable. The unresolved
reads still require real shader replay/trace validation.

The R51 test reported 2,226 unresolved walker operations and zero indexed
operations. It also recorded 5,923 missing sharp words. These are compiler
diagnostics, not counts of confirmed visual artifacts. The scalar range
test suite and Android translation-unit syntax checks do not establish
correctness for all of those reads or the final rendered fog.

The recovered R51 `SnapshotSrtRead` and `SrtScope::TrySnapshot` path is
reimplemented separately: a dirty-page false positive is allowed to read
the CPU backing only if no GPU-owned byte interval overlaps, the mapping
is complete, and a concurrent draw recorder is absent. An actual GPU
write still takes the synchronized readback path. Failed strict snapshots
leave the destination unchanged.

Validation of the reconstructed driver: all three altered translation
units (`tu_shader.cc`, `ir3_nir.c`, `ir3_nir_opt_preamble.c`) compiled on
the host and with the Android NDK r29 ARM64 toolchain. Runtime device
validation of the TLOU2 scene is still pending.

## Follow-up: complete FS descriptor prefetch and runtime scalar paths

The public Linux port was refreshed to main `3f2e5e6bf0b9969eb764f9afb52c763006193039`
and launcher `ec400c3a5cd213b8df17d7e14e31576f527b7f31`. The launcher
commit adds frame-interpolation settings, not a new GPU correctness path.

* `ir3_nir_lower_tex_prefetch.c` was byte-identical in the two reference
  Mesa commits (SHA-256
  `5e3e2421d767aa5944f4e0d845dcf4e36e24497acbf1c4d64fe218867339c71e`).
  Its bindless FS pre-dispatch path admitted constant numeric indices without
  checking the descriptor speculation proof. The local R53 patch requires
  both handle proofs and the texture's can_speculate flag, preserving the
  ordinary shader read otherwise. The non-bindless path is unchanged.
* The port now lowers live ReadConst with an invariant pointer and proven
  finite offset extent to an ordinary synchronized read-only SSBO. Bounds
  are limited by the proven range, checked guest aperture and actual mapping.
  Existing draw-time staging/synchronization remains in use. No global DMA
  or SYSMEM setting is changed. This does not handle arbitrary GPU-produced
  base addresses or unbounded offsets, nor does it repair all missing V#/T#/S#.
* Validate candidate table textures against the base mip-slice mapping and
  supported format before the representative can change the SPIR-V image
  type. Preserve original table slot indices.
* Linux 3f2e5e6's KeepDepth correction: a full expanded single-layer HTILE
  fill must remain non-cleared even if the next depth binding has a new
  image UID. The Android marker is geometry-qualified, invalidated on
  subsequent writes and expires after two flips. Multi-layer fills retain
  previous behavior as in the reference. The adjacent SRT cache-line copy
  optimization already exists in RunSrtProgram; no second copy path added.
* The Linux 3fe8e3f lane-mask hoist, narrow buffer offsets, fog lane writes,
  volume selection and history retention already have Android counterparts.
  The latest Linux 1024x1024 sun-shadow setting is a quality/performance
  choice, not a required SRT fix, and is not imported.

Internal driver ARM64 link succeeded. The prefetch predicate fixture passed
all eight combinations of texture and handle proof bits, the dynamic-index
case, encoding limit and legacy path. Source-level tests and Android syntax
checks do not prove on-device correctness.
The remaining live unresolved reads are counted separately after DCE; the old
walker diagnostic is emitted before DCE. No reduction in real shader errors
is inferred from those older counters.
The R51 capture only contains four GCN dumps, none matching its 82 shader
hashes with unresolved SRT accesses. The supplied eboot also does not contain
those exact hashes as raw 64-bit values. The unbounded and GPU-computed
reads still require a safe GPU-address path or complete shader trace replay.

## Public source checkpoint

`Turnip-V41-reconstructed-source.patch` preserves the aggregated recovered
Mesa source changes for the pinned base revision independently of the recipe
checkout. It is a backup of that reconstructed source, not an additional
patch to apply on top of the full replay. The R53 prefetch patch remains
separate in the recipe. The existing public R45 packaged driver and its
verification hash remain unchanged until the new driver is built and checked.

## R60 additional exact Bachata driver source comparison

The Bachata APK also bundles Mesa 27.0-devel f2ccbe6bf in Bionic and glibc
packages, Vulkan 1.4.368. The glibc metadata records upstream main + the
A825, UBWC and KGSL backend patches. The exact upstream commit is present
in the public whitebelyash/mesa-unified mirror. The following files were
retrieved from that commit (not assumed to be the selected runtime driver):

- `src/freedreno/vulkan/tu_shader.cc` blob
  `a105e39048e38b2ac756af23db1a8e8f2d8f607e`.
- `src/freedreno/ir3/ir3_nir_lower_tex_prefetch.c` blob
  `169865e9db68ebdb02c83012da947d849a1ad268`.
- `src/freedreno/ir3/ir3_nir_opt_preamble.c` blob
  `53bce135de50ddbc43af7d6583ff103b4931ae47`.
- `src/freedreno/ir3/ir3_nir.c` blob
  `6e6f09e7b08d64533aeed66947d17866678bfeb0`.

Gen8 v5 uses the incorrect variable-last-binding equality check; 27.0
uses the proper inequality (like V41). Both still overwrite the combined
descriptor validity accumulator and accept numeric FS prefetch indices
without checking the source proof; 27.0 also rematerializes a preamble
descriptor when its proof is false. The existing R52/R53 patch set already
addresses these differences, so no duplicate speculative patch is added.
The actual 27.0 FS prefetch file was hash-verified, the R53 patch applied
cleanly, and `tests/tlou2/turnip_prefetch.py` compiled both exact
eligibility functions: reference safe=1 unsafe=7 rejected_safe=0;
patched safe=1 unsafe=0 rejected_safe=0. All 64 combinations and indexed
boundary controls ran. This is a source-level result, not proof of a
rendered scene or a newly deployed Turnip binary.

Other APK source refs retrieved for comparison: mojo/26.1
`08e74439b86d87df4b705edc00e47a5ef1e3b637` (tu_shader blob
`0347db46acdaf1d409dc3dff61f104a96352fd03`) and Vauzi-17/mesa-tu8 gen8
`9e646d59830fa220fff9a94ef2ed4a6ce418e254` (blob
`edc0ce1f6fec133d269ca4a826416a5a31b9a362`); the older source layouts
do not have the modern descriptor-proof helper, so the new logic is not
treated as a simple patch applicable to those older revisions. The
manifest remains unchanged.

## R63
The selective physical-read path is gated on Vulkan BDA, Int64, writable
shader stages, sparse residency/aliasing and descriptor support. Addresses
are checked before table indexing, offsets are extended before multiplying,
and the page table is addressed physically instead of binding a 512 MiB
storage descriptor. Mapping revocations, alias migration and GPU barriers
are tracked; this is independent of SYSMEM. A new guest page can still
return zero on the first access until fault processing makes it resident.
The IR3 UBO merge now intersects speculation proofs and revisits a swapped
neighbor, and range widening rejects overflow. The production helpers
passed 100,000 valid synthetic ranges; both 16/64 KiB production dynamic
SPIR-V helper variants passed Vulkan 1.2 spirv-val. These tests do not
establish that the original 82 game shaders or visual artifacts are fixed.

Rebuild using NDK r29, Meson, Mako, Ninja, bison, flex, m4 and glslangValidator:
`GOW3_NDK=/path/to/ndk bash tools/android/bionic/turnip-tlou2/build-r63.sh`.
The output includes a validated Android ARM64 library and per-build hash
manifest. The default TLOU2 runtime only loads the base renderer; the
parallel slot required by older launchers contains the same current binary.

## R64: GPU-computed V# reads

The CPU resource tracker can only bind a fixed V# when every component is
snapshotted or immediate. It previously converted unresolved descriptor words
and table-indexed values into a null/fixed descriptor. Preserve the original
GPU V# expression for read-only untyped dword operations, and lower it through
the existing guarded physical read path. This includes scalar reads and 1–4
dword MUBUF loads, the ordinary indexed/offset and swizzled address forms,
stride, lane addressing and descriptor byte bounds. Invalid descriptors,
null pointers and out-of-aperture addresses cannot generate memory requests.
Formatted operations, writes, atomics, and dynamic T#/S# are not converted.
The R63 Turnip binary/recipe remains unchanged; this is a renderer fix.

The synthetic test evaluates the address IR produced by the actual lowering
for 36,000 component accesses with randomized flags and boundary conditions,
against a separate native reference. The optional local GCN inventory
decodes supplied shader blobs with the production decoder; it does not
publish their content and cannot prove the dynamic descriptor dependency
or rendered output from opcode counts alone.
