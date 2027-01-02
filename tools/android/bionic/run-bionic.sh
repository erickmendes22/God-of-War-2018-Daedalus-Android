#!/system/bin/sh
# Experimental Android/Bionic runtime. No Debian, X server or Linux loader.
set -eu
files=${FXD_FILES:?FXD_FILES must identify the app private files directory}
action=${1:-game}
case "$action" in game|vulkan) ;; *) echo "Invalid Bionic action: $action" >&2; exit 2 ;; esac
base="$files/gow3port"
runtime="$base/arm64"
python="$runtime/python/bin/python3.13"
export HOME="$files/home/gow3port" TMPDIR="$base/tmp" XDG_RUNTIME_DIR="$base/tmp"
export PATH=/system/bin
export LD_LIBRARY_PATH="$runtime/lib:$runtime/python/lib"
export PYTHONHOME="$runtime/python" PYTHONPATH="$base/scripts" PYTHONUTF8=1
export FEX_APP_CONFIG_LOCATION="$HOME/.fex-emu/" FEX_APP_DATA_LOCATION="$HOME/.fex-emu/" FEX_APP_CACHE_LOCATION="$HOME/.cache/fex-emu/"
export GOW3_BIONIC_RUNNER="$base/run-bionic.sh"
export GOW3_CONFIG="$base/gow3.ini"
mkdir -p "$TMPDIR" "$HOME/.fex-emu" "$HOME/.cache/fex-emu" "$base/user" "$base/logs"
[ -f "$GOW3_CONFIG" ] || cp "$base/gow3.default.ini" "$GOW3_CONFIG"
setting() { sed -n "s/^$1=//p" "$GOW3_CONFIG" | tail -n 1; }
chip=$("$runtime/bin/kgsl-chip-id" 2>/dev/null || true)
export TLOU2_TEXTURE_POOL="${TLOU2_TEXTURE_POOL:-768}"
export GOW3_ANDROID_PORT=1 DAEDALUS_TLOU2_GPU=1 DAEDALUS_TLOU2_LIGHTS=1
export TLOU2_GPU_FENCES="${TLOU2_GPU_FENCES:-1}"
export GOW2018_LABELS=0
turnip=${GOW3_BIONIC_DRIVER:-auto}
# A KGSL chip id identifies Adreno. Mali and Xclipse have no KGSL device.
# gen8 remains the on-disk name to preserve driver and pipeline cache identity.
case "$turnip" in
 auto|gen8|adreno7xx)
    case "$chip" in
        0x0|0x00000000|*[!0-9a-fA-Fx]*) turnip=system ;;
        0x?*) turnip=gen8 ;;
        *) turnip=system ;;
    esac ;;
 system|custom) ;;
 *) echo "Invalid Bionic driver selection: $turnip" >&2; exit 2 ;;
esac
unset VK_DRIVER_FILES VK_ICD_FILENAMES VK_LAYER_PATH GOW3_LSFG LSFG_CONFIG GOW3_LSFG_STATE_FILE GOW3_LSFG_LIB
if [ "$turnip" = gen8 ]; then
 export GOW3_VULKAN_DRIVER="$runtime/drivers/$turnip/libvulkan_freedreno.so"
 [ -f "$GOW3_VULKAN_DRIVER" ] || { echo "Bundled $turnip driver is missing" >&2; exit 2; }
elif [ "$turnip" = custom ]; then
 custom=${GOW3_CUSTOM_VULKAN_DRIVER:-}
 case "$custom" in "$files"/gpu-drivers/*/*.so) ;; *) echo 'Invalid custom driver path' >&2; exit 2 ;; esac
 [ -f "$custom" ] || { echo 'Selected custom driver is missing; select a driver in Settings' >&2; exit 2; }
 export GOW3_VULKAN_DRIVER="$custom"
 # Companion libraries supplied in the package resolve beside the selected driver.
 export LD_LIBRARY_PATH="$LD_LIBRARY_PATH:${custom%/*}"
else unset GOW3_VULKAN_DRIVER; fi

# Keep each driver's shaders separate. The bundled driver is pinned in driver.json.
if [ "$turnip" = system ]; then
    identity=$(getprop ro.build.fingerprint 2>/dev/null || echo system)
    key=$(printf "%s" "$identity" | sha256sum)
else
    key=$(sha256sum "$GOW3_VULKAN_DRIVER")
    if [ "$turnip" = gen8 ]; then
        manifest="$runtime/drivers/$turnip/PINNED-DRIVER.json"
        expected=$(sed -n 's/^[[:space:]]*"library_sha256":[[:space:]]*"\([0-9a-f]*\)".*/\1/p' "$manifest")
        if [ "${#expected}" -ne 64 ] || [ "${key%% *}" != "$expected" ]; then
            echo 'TLOU2: bundled driver failed verification' >&2
            exit 2
        fi
    fi
fi
out="$base/out-tlou2"
cache="$out/r63/$turnip-${key%% *}"
export GOW3_GPU_USER_DIR="$cache/runtime" MESA_SHADER_CACHE_DIR="$cache/mesa"
mkdir -p "$GOW3_GPU_USER_DIR" "$MESA_SHADER_CACHE_DIR"
export GOW3_ANDROID_INPUT=1 GOW3_PAD_FILE="$base/android-pad.state" GOW3_PAD_QUIET=1
export GOW3_IME_FILE="$base/ime.request" GOW3_AUDIO_FIFO="$base/audio.fifo"
export GOW3_PRESENT_SOCKET="$base/present.sock" GOW3_PRESENT_THREAD=1
export GOW3_PIPELINE_CACHE=1 GOW3_DRIVER_CACHE=1 GOW3_ASYNC_SHADERS=0
export GOW2018_REQUIRE_PIPELINES=1 GOW60_DISABLE_PORTABLE=1 GOW61_DISABLE_SEARCH=1 GOW62_DISABLE_WORK=1
export GOW2018_LIGHT_MASK=0 GOW2018_HDR_PIPELINE=0 GOW2018_FILTER_ALPHA=0 GOW2018_FILTER_ADD=0
export GOW2018_FILTER_GEOMETRY=0 GOW2018_SHADER_TABLES=1 GOW2018_IMPORT_LOG=1
export GOW3_DIRECT_MEMORY_ACCESS=0 GOW3_FRAMES_AHEAD=2 GOW3_STALE_READBACK=0
# TLOU2 uses precise buffer readbacks. A CPU fault waits for the GPU copy.
export GOW3_READBACK_LINEAR=0 GOW3_READBACKS=2 GOW3_DEFERRED_READBACK=1
# Keep the base renderer. GpuComm owns draw state, VkRecorder records and the timeline retires labels.
export GOW3_COPY_GPU_BUFFERS=1 GOW3_DRAW_PIPE=0 GOW3_VK_RECORD_THREAD=1 GOW3_FRAME_STATS=1
# Keep the recorder, title threads and driver on Android's normal cpuset.
case "$(getprop ro.product.model 2>/dev/null || true)" in
    NX809J) export TLOU2_FAST_COMMAND="${TLOU2_FAST_COMMAND:-1}" ;;
esac
export GOW3_GPU_PROFILE=0
if [ "$(setting tlou2_gpu_timing)" = 1 ]; then export GOW3_GPU_PROFILE=1; fi
export GOW2018_CAPTURE_DIR="${GOW2018_CAPTURE_DIR:-$files/diagnostics/logs/gpu-capture}"
rm -f "$GOW2018_CAPTURE_DIR/request"
export GOW3_UPSCALER=none GOW3_VBLANK_HZ=60 GOW3_ENGINE_FPS=30 GOW3_FPS_LIMIT=30
export DAEDALUS_RETAIL_MEMORY="${DAEDALUS_RETAIL_MEMORY:-pro}"
# Keep the base renderer from $runtime/lib for direct recording.
probe="$runtime/bin/gow3-probe"
case "$action" in vulkan) exec "$probe" --vulkan-only ;; esac
# GOW3_GAME_DIR: the game's folder (eboot.bin, sce_module, sce_sys). Default: gow3port/game.
game=${GOW3_GAME_DIR:-$base/game}
[ -f "$game/eboot.bin" ] || { echo "Game missing: $game (no eboot.bin)" >&2; exit 2; }

# GOW3_PATCH_DIR: an update folder (eboot.bin, sce_sys) laid over the game at start. The merged
# read-only view (scripts/game_update.py) is what prepare/patches/probe use; both dumps stay intact.
update_view=
if [ -n "${GOW3_PATCH_DIR:-}" ]; then
    [ -f "$GOW3_PATCH_DIR/eboot.bin" ] || { echo "Update missing: $GOW3_PATCH_DIR (no eboot.bin)" >&2; exit 2; }
    if ! update_view=$("$python" "$base/scripts/game_update.py" view "$game" "$GOW3_PATCH_DIR" "$out"); then
        echo "Game update: cannot combine the game and its update (see above)" >&2
        exit 2
    fi
    game=$update_view
    echo "Game and update combined from $GOW3_PATCH_DIR" >&2
    trap 'if [ -n "${update_view:-}" ]; then "$python" "$base/scripts/game_update.py" remove "$update_view" 2>/dev/null || true; fi' EXIT
fi


# Detect the merged title before any game-specific version check or WAD tooling.
title_profile=$("$python" "$base/scripts/tlou2.py" "$game")
case "$title_profile" in
    mobile|workers|native) ;;
    *) echo "TLOU2: unsupported title or missing sce_sys/param.sfo" >&2; exit 2 ;;
esac
resolution=$(setting render_resolution)
case "${TLOU2_RESOLUTION:-$resolution}" in native) resolution=native ;; *) resolution=720p ;; esac
"$probe" --vulkan-only || exit 4
"$runtime/bin/gow3-prepare" "$game" "$out"
mode=$("$python" "$base/scripts/tlou2.py" "$game" "$out" "$resolution")
unset TLOU2_BASE_VIDEO
if [ "$mode" = 720p ]; then
    if [ "$title_profile" = mobile ]; then export TLOU2_BASE_VIDEO=1; fi
    export GOW3_SCREEN_W=1280 GOW3_SCREEN_H=720 GOW3_OUTPUT_RES=1280x720
else
    export GOW3_SCREEN_W=1920 GOW3_SCREEN_H=1080 GOW3_OUTPUT_RES=1920x1080
fi
echo "TLOU2 R63 profile=$title_profile mode=$mode fps=30 driver=$turnip memory=$DAEDALUS_RETAIL_MEMORY tables=1 lights=1 readbacks=$GOW3_READBACKS fences=$TLOU2_GPU_FENCES srt=range turnipSrt=source63 renderer=base drawPipe=$GOW3_DRAW_PIPE vkRecorder=$GOW3_VK_RECORD_THREAD"
cd "$base"
# Only retry an incompatible virtual address layout before starting guest code.
attempt=1
while :; do
    status=0
    # Direct PIE execution can put the executable inside the PRT span.
    # After an incompatible layout let Bionic map it as a shared object.
    # Only exit 86 (before CPU init) is retryable.
    set -- "$probe"
    if [ "$attempt" -gt 1 ] && [ -x /system/bin/linker64 ]; then
        set -- /system/bin/linker64 "$probe"
    fi
    "$@" "$out/boot-linked.bin" --content-profile "$out/content.bin" --patches "$out/patches.bin" \
 --app0 "$game" --user "$base/user" --timeout "${GOW3_TIMEOUT:-0}" || status=$?
    if [ "$status" -ne 86 ]; then exit "$status"; fi
    if [ "$attempt" -ge 96 ]; then
        echo 'TLOU2: PRT guard unavailable after 96 layouts' >&2
        exit 86
    fi
    attempt=$((attempt+1))
    echo "TLOU2: PRT guard retry $attempt/96"
done
