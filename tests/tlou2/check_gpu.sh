#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../../gpu"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
python3 ../tests/tlou2/srt_emit_fixture.py >"$tmp/srt_fixture.inc"
"${CXX:-c++}" -std=c++23 -O2 -I"$tmp" -ffunction-sections -fdata-sections -DBOOST_ASIO_STANDALONE \
    -I. -Ishim -Ishadps4 -Ithird_party/gcn/include -Ithird_party/half/include \
    -Ithird_party/magic_enum/include -Ithird_party/imgui -Ithird_party/miniz "$@" -UNDEBUG \
    ../tests/tlou2/gpu_ir.cpp shadps4/shader_recompiler/frontend/fetch_shader.cpp \
    shadps4/shader_recompiler/ir/{ir_emitter,basic_block,microinstruction,value,type,opcodes}.cpp \
    shim/common/{assert,logging/log}.cpp "${FMT_SOURCE:--lfmt}" -Wl,--gc-sections -o "$tmp/test"
DAEDALUS_TLOU2_GPU=0 "$tmp/test"
DAEDALUS_TLOU2_GPU=1 "$tmp/test" active
"${CXX:-c++}" -std=c++23 -O2 -I"$tmp" -ffunction-sections -fdata-sections -DBOOST_ASIO_STANDALONE \
    -I. -Ishim -Ishadps4 -Ithird_party/gcn/include -Ithird_party/half/include \
    -Ithird_party/magic_enum/include -Ithird_party/imgui -Ithird_party/miniz "$@" -UNDEBUG \
    ../tests/tlou2/dynamic_vsharp.cpp \
    shadps4/shader_recompiler/ir/{ir_emitter,basic_block,microinstruction,value,type,opcodes}.cpp \
    shim/common/{assert,logging/log}.cpp "${FMT_SOURCE:--lfmt}" -Wl,--gc-sections -o "$tmp/dynamic-vsharp"
"$tmp/dynamic-vsharp"
"${CXX:-c++}" -std=c++23 -O2 -Ishadps4 "$@" -UNDEBUG ../tests/tlou2/htile.cpp -o "$tmp/htile"
"$tmp/htile"
echo "HTile ownership OK"
"${CXX:-c++}" -std=c++23 -O2 -I. -Ishim -Ishadps4 -Ithird_party/gcn/include \
    -Ithird_party/half/include -Ithird_party/magic_enum/include -Ithird_party/imgui \
    -Ithird_party/miniz "$@" -UNDEBUG ../tests/tlou2/hdr_cache.cpp -o "$tmp/hdr_cache"
DAEDALUS_TLOU2_GPU=0 "$tmp/hdr_cache"
DAEDALUS_TLOU2_GPU=1 "$tmp/hdr_cache" active
echo "HDR cache separation and resolve geometry OK"

"${CXX:-c++}" -std=c++23 -O2 -Ishadps4 "$@" -UNDEBUG ../tests/tlou2/partial_fill.cpp -o "$tmp/partial_fill"
"$tmp/partial_fill"
echo "Layered light partial clear ranges OK"
