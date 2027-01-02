#!/bin/bash
# Check both directions of the actual Bionic patch stack before fetching the NDK dependencies.
set -euo pipefail
root=$(realpath "$1")
# The TLOU2 runtime no longer loads the GOW2018 parallel variant.
if [[ ${TLOU2_LEGACY_PARALLEL:-0} != 1 ]]; then
    grep -q 'GOW3_DRAW_PIPE=0 GOW3_VK_RECORD_THREAD=1' "$root/tools/android/bionic/run-bionic.sh"
    grep -q 'cp "$out/lib/libgow3gpu.so" "$out/parallel/libgow3gpu.so"' "$root/tools/android/bionic/build_gpu.sh"
    echo "TLOU2 base renderer policy and compatibility slot verified"
    exit 0
fi
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cd "$tmp"
cp -a "$root/gpu" "$root/src" "$root/tools" .
mapfile -t variants < <(sed -n 's|^    [a-z0-9_]*=\(tools/.*patch\)$|\1|p' tools/android/bionic/build_gpu.sh)
[[ ${#variants[@]} -gt 0 ]]
apply_variant() {
    local patch_file="$1"
    shift
    if [[ $patch_file == *parallel.patch ]]; then
        git apply --recount "$@" "$patch_file"
    else
        git apply "$@" "$patch_file"
    fi
}
for p in "${variants[@]}"; do apply_variant "$p"; done
grep -q 'Shader::Tlou2::OrderedFences' gpu/shadps4/video_core/amdgpu/liverpool.cpp
grep -q 'void Rasterizer::SyncSrtRead' gpu/shadps4/video_core/renderer_vulkan/vk_rasterizer.cpp
for ((i=${#variants[@]}-1;i>=0;i--)); do apply_variant "${variants[i]}" -R; done
diff -qr "$root/gpu" gpu
echo "${#variants[@]} parallel patches applied and reversed"
