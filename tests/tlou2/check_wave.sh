#!/bin/bash
set -eu
root=$(cd "$(dirname "$0")/../.." && pwd)
temp=$(mktemp -d)
trap 'rm -rf "$temp"' EXIT
mkdir -p "$temp/tools" "$temp/gpu/shadps4/video_core" "$temp/gpu/shadps4/shader_recompiler/frontend"
cp -r "$root/tools/tlou2" "$temp/tools/"
cp -r "$root/gpu/shadps4/video_core/cpu_shaders" "$temp/gpu/shadps4/video_core/"
cp "$root/gpu/shadps4/shader_recompiler/frontend/opcodes.h" "$temp/gpu/shadps4/shader_recompiler/frontend/"
# Synthetic scalar move and s_endpgm. No guest files needed.
printf '\xff\x03\xeb\xbe\x02\x00\x00\x00\x00\x00\x81\xbf' >"$temp/000000018989f8c7.gcn"
python3 "$temp/tools/tlou2/generate_cpu.py" "$temp"
"${CXX:-clang++}" -std=c++23 -O2 -I"$temp/gpu/shadps4" "$root/tests/tlou2/cpu_wave.cpp" -o "$temp/test" "$@"
"$temp/test"
echo 'CPU wave, masks, barriers, local translation, unsupported dispatch and fallback OK'
