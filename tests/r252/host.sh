#!/bin/bash
# Arguments are the source tree with Android patches applied and a scratch directory.
set -eu
r="$1/gpu/shadps4/video_core/renderer_vulkan"
out="$2"
mkdir -p "$out"
sed '/#include "run.inc"/,$d' tests/r208/work.cpp.in >"$out/stubs.h"
sed -n '/^namespace Vulkan {/,$p' "$r/vk_draw_pipe.h" >"$out/pipe.inc"
sed -n '/    const auto note252 =/,/    bool eligible61=dc61.begin/{/    bool eligible61=dc61.begin/!p;}' "$r/vk_pipeline_common.cpp" >"$out/direct.inc"
for test in check bench queue;do
 g++ -std=c++20 -O3 -pthread -I"$out" -I"$r" tests/r252/"$test".cpp -o "$out/$test"
done
"$out/check"
