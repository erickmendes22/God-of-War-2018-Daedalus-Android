#!/bin/bash
set -euo pipefail
src=$(realpath "$1")
cd "$(dirname "$0")"
temp=$(mktemp -d)
trap 'rm -rf "$temp"' EXIT
unset TLOU2_BASE_VIDEO TLOU2_JOB_SPIN GOW3_DMEM_MB DAEDALUS_RETAIL_MEMORY
cc -std=c11 -I"$src" -I"$src/src" -fsyntax-only "$src/src/probe.c"
cc -O2 -I"$src/src" memory.c -pthread -o "$temp/mem"
"$temp/mem"
for neo in 0 1; do for ext in 0 1; do "$temp/mem" "$neo" "$ext"; done; done
for ext in 0 1; do TLOU2_BASE_VIDEO=1 "$temp/mem" 1 "$ext" mobile; done
cc -O2 -I"$src/src" flex_split.c -pthread -o "$temp/split"
for offset in 2 37 84; do "$temp/split" "$offset"; done
cc -O2 -I"$src/src" upload.c -pthread -o "$temp/upload"
(ulimit -c 0; "$temp/upload")
c++ -std=c++20 -O2 -I"$src" display.cpp -o "$temp/display"
"$temp/display"
python3 overlap.py
python3 submission.py
python3 gnm_sync.py
python3 doorbell.py
python3 scalar_cache.py
python3 clock.py
cc -std=c11 -O2 -I"$src/src" -ffunction-sections -Wl,--gc-sections event_flag.c -pthread -o "$temp/event_flag"
"$temp/event_flag"
c++ -std=c++20 -O2 -pthread -I"$src" flip.cpp -o "$temp/flip"
"$temp/flip"
python3 shader.py "$src"
python3 gpu_limits.py
python3 quad_blend.py
python3 fences.py "$src"
python3 pool_refresh.py "$src"
python3 wait_progress.py "$src"
c++ -std=c++20 -O2 -pthread -I"$src/gpu/shadps4" label_tracker.cpp -o "$temp/labels"
"$temp/labels"
python3 command_affinity.py "$src"
python3 ib_chain.py
python3 published.py
python3 ce_counters.py
python3 boot_imports.py "$src"
cc -O2 -ffunction-sections -fdata-sections -Wl,--gc-sections "$src/tests/r147/prt.c" -o "$temp/prt"
printf '1100000000 98304\n1300000000 262144\n4210000000 262144\n' | "$temp/prt"
c++ -std=c++20 -O2 -fsanitize=undefined "$src/tests/r147/sparse.cpp" -o "$temp/sparse"
"$temp/sparse"
c++ -std=c++20 -I"$src" lights.cpp -o "$temp/lights"
"$temp/lights"
PYTHONPATH="$src/scripts:$src/tests" python3 mobile.py
sh -n "$src/tools/android/bionic/run-bionic.sh"
for test in services content locks images http dates unwind; do
    cc -O2 -I"$src" -I"$src/src" -pthread -ffunction-sections -fdata-sections \
        -Wl,--gc-sections "$test.c" -o "$temp/$test"
    "$temp/$test"
done
runner="$src/tools/android/bionic/run-bionic.sh"
grep -q 'GOW3_DRAW_PIPE=0 GOW3_VK_RECORD_THREAD=1' "$runner"
grep -q 'LD_LIBRARY_PATH="\$runtime/lib:' "$runner"
if grep -q '^export LD_LIBRARY_PATH=.*runtime/parallel' "$runner"; then exit 1; fi
# Check both the launch policy and the enum that consumes it.
grep -q ' GOW3_READBACKS=2 ' "$src/tools/android/bionic/run-bionic.sh"
grep -q 'GpuReadbacksMode : int { Disabled, Relaxed, Precise }' "$src/gpu/shim/core/emulator_settings.h"
for test in "$src/tests/test_fiber_bionic.cpp" fiber.cpp; do
    c++ -std=c++20 -O2 -pthread -I"$src/src" "$test" -o "$temp/fiber"
    "$temp/fiber"
done
cc -std=c11 -O2 -I"$src/src" -I"$src" audio.c -pthread -lm -o "$temp/audio"
"$temp/audio"
c++ -std=c++20 -O2 -I"$src/gpu/shadps4" depth_copy.cpp -o "$temp/depth_copy"
"$temp/depth_copy"
python3 publication_and_handles.py
python3 surface_pairs.py
python3 table_shape.py
python3 vector_offsets.py
python3 buffer_formats.py
c++ -std=c++20 -O2 -I"$src/gpu/shadps4" transfer.cpp -o "$temp/transfer"
"$temp/transfer"
python3 htile_slice.py
python3 htile_copy.py
python3 capture_poll.py
python3 srt_computed.py
python3 texture_inner_copy.py
python3 srt_capture.py

python3 srt_arithmetic.py
python3 image_range.py
python3 table_budget.py

c++ -std=c++20 -O2 -I"$src/gpu/shadps4" dma_faults.cpp -o "$temp/dma_faults"
"$temp/dma_faults"
python3 dma_address.py
