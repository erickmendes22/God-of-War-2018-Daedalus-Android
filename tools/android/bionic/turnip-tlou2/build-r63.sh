#!/usr/bin/env bash
# Rebuild pinned Android source in a dedicated build directory.
set -euo pipefail
root=$(cd "$(dirname "$0")/../../../.." && pwd)
patchdir="$root/tools/android/bionic/turnip-tlou2"
ndk=${GOW3_NDK:?GOW3_NDK must point to NDK r29}
bin="$ndk/toolchains/llvm/prebuilt/linux-x86_64/bin"
work=$(realpath -m "${1:-$root/out/tlou2-turnip-r63}")
mkdir -p "$work"/{pc,output}
mesa="$work/mesa"
base=da3f9ea9b11fc3cf1967a4893a6a78d284652d52
if [[ ! -d "$mesa/.git" ]]; then git init -q "$mesa"; fi
git -C "$mesa" fetch --depth=1 https://github.com/chaotic-cx/mesa-mirror.git "$base"
git -C "$mesa" checkout --detach --force FETCH_HEAD
git -C "$mesa" clean -fd
test "$(git -C "$mesa" rev-parse HEAD)" = "$base"
for p in Turnip-V41-reconstructed-source.patch Turnip-TLOU2-SRT-R53-fs-prefetch.patch Turnip-TLOU2-SRT-R63-ubo-ranges.patch; do
    git -C "$mesa" apply --check "$patchdir/$p"
    git -C "$mesa" apply "$patchdir/$p"
done
python3 "$patchdir/check-ubo-ranges.py" "$mesa"
cat >"$work/pc/zlib.pc" <<'PC'
Name: zlib
Description: Android NDK zlib
Version: 1.2.13
Libs: -lz
PC
cat >"$work/cross.ini" <<CROSS
[binaries]
c = '$bin/aarch64-linux-android30-clang'
cpp = '$bin/aarch64-linux-android30-clang++'
ar = '$bin/llvm-ar'
strip = '$bin/llvm-strip'
pkg-config = 'pkg-config'
[host_machine]
system = 'android'
cpu_family = 'aarch64'
cpu = 'aarch64'
endian = 'little'
[properties]
needs_exe_wrapper = true
pkg_config_libdir = '$work/pc'
CROSS
if [[ -f "$work/build/meson-private/coredata.dat" ]]; then wipe=(--wipe); else wipe=(); fi
meson setup "$work/build" "$mesa" --cross-file "$work/cross.ini" "${wipe[@]}" \
    -Dplatforms=android -Dplatform-sdk-version=30 -Dandroid-stub=true -Dandroid-strict=false \
    -Dandroid-libbacktrace=disabled -Dandroid-libperfetto=disabled -Dvulkan-drivers=freedreno \
    -Dfreedreno-kmds=kgsl -Dgallium-drivers=[] -Dllvm=disabled -Dshared-llvm=disabled \
    -Dglx=disabled -Degl=disabled -Dgbm=disabled -Dgles1=disabled -Dgles2=disabled -Dopengl=false \
    -Dbuild-tests=false -Dvalgrind=disabled -Dzstd=disabled -Dexpat=disabled \
    -Dcpp_link_args=-static-libstdc++ -Dbuildtype=release --wrap-mode=nodownload
ninja -C "$work/build" -j "${GOW3_JOBS:-4}" src/freedreno/vulkan/libvulkan_freedreno.so src/freedreno/vulkan/freedreno_icd.aarch64.json
meson install -C "$work/build" --no-rebuild --destdir "$work/install"
so=$(find "$work/install" -name libvulkan_freedreno.so -type f -print -quit)
test -n "$so"
"$bin/llvm-strip" --strip-unneeded "$so"
python3 "$patchdir/package-r63.py" "$so" "$work/output"
python3 "$root/tools/android/bionic/stage_driver.py" --manifest "$work/output/driver.json" \
  --archive "$work/output/Turnip-TLOU2-R63.zip" --output "$work/staged"
