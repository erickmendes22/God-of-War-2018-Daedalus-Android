#!/usr/bin/env bash
# Reconstruct the driver source identified by the R51 APK metadata.
# Run only on a clean, disposable Mesa checkout. Does not produce an APK.
set -euo pipefail
if [[ $# != 3 ]]; then
    echo "Usage: $0 <clean Mesa checkout> <StevenMXZ recipe checkout> <WinlatorComponents checkout>" >&2
    exit 2
fi
patchdir=$(cd "$(dirname "$0")" && pwd)
mesa=$(cd "$1" && pwd)
recipe=$(cd "$2" && pwd)
boost=$(cd "$3" && pwd)/turnip-v41
test "$(git -C "$mesa" rev-parse HEAD)" = da3f9ea9b11fc3cf1967a4893a6a78d284652d52
test "$(git -C "$recipe" rev-parse HEAD)" = bd4d551b3bc41a97efe6f54c8314678f3ed32540
test "$(git -C "$boost" rev-parse HEAD)" = 4e51210adc7ee8363c24db1cd0e51e6ebd37e252
for tree in "$mesa" "$recipe" "$boost"; do
    test -z "$(git -C "$tree" status --porcelain --untracked-files=no)"
done
# Replay the pinned recipe functions, not its download/package main.
test "$(tail -n 1 "$recipe/build_turnip.sh")" = 'main "$@"'
source <(sed '$d' "$recipe/build_turnip.sh")
REPO_ROOT="$recipe"
VARIANT=a8xx-patched
cd "$mesa"
apply_variant_patches
apply_android_ndk_fixes
python3 -B "$recipe/patches/a7xx/apply_a7xx_gen1_quirks.py"
python3 -B "$boost/apply_a7xx.py" "$PWD"
python3 -B "$boost/apply_r8.py" "$PWD"
python3 -B "$boost/apply_elden.py" "$PWD"
python3 -B "$boost/apply_er5.py" "$PWD/src/freedreno/vulkan"
git apply "$boost/er6.patch"
git apply "$boost/er8.patch"
cp "$boost"/{er8.h,er7_mrt.h,er6_pass.h,er6_nir.h,test_er6_nir.cpp} src/freedreno/vulkan/
# Four exact intermediate source hashes from the pinned user's recipe.
sha256sum -c <<'HASHES'
7c46d0f566870165d1405244420c4b5603fdac9eb7892d703aff168fec322d76  src/freedreno/ir3/ir3_nir.c
8eb3749a38ed65de4581ba89d9c7d588a03f158e2eab742c7bafe854804d6805  src/freedreno/vulkan/tu_shader.cc
b01b261178405b5f1860e1ba7394d8419687f406fe0ca89bc29cceafaf5608d8  src/freedreno/vulkan/tu_cmd_buffer.cc
c4376ca8a085cfcfc949c254f75ce4c76d58ef9902dd120368c3257c58918c37  src/freedreno/vulkan/tu_descriptor_set.cc
HASHES
for p in er11 er11-release er11-sat er11-next er11-tail er11-pages er11-vertex er11-issue er11-history er11-two er11-depth er11-address er12-submit er13 er14 er14-five er15 er16-tiling gow53; do
    git apply "$boost/$p.patch"
done
python3 -B "$boost/apply_gow47.py"
python3 -B "$boost/apply_gow49.py"
cp "$boost"/{er16_tiling.h,er15.h,er15_poll.h,er11_release.h,test_er11_ir3.cpp,er11_sat.h,er11_address.h,er13_shader.h} src/freedreno/vulkan/
cp "$boost"/{er13_shader.h,er13_hints.h,er11_address.h} src/freedreno/ir3/
for patch in Turnip-TLOU2-SRT-R48.patch Turnip-TLOU2-SRT-R52-descriptor-safety.patch Turnip-TLOU2-SRT-R53-fs-prefetch.patch Turnip-TLOU2-SRT-R63-ubo-ranges.patch; do
    git apply --check "$patchdir/$patch"
    git apply "$patchdir/$patch"
done
git diff --check
echo "Reconstructed V41 + TLOU2 descriptor fixes; no binary built."
