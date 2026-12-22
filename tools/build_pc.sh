#!/usr/bin/env bash
# Build the desktop executables into build/pc/:
#   ink-ribbon-headless   no window, no GPU; prints what the game does
#   ink-ribbon            RT64 + SDL2 window, input and audio
# Needs generated/ from tools/recompile.sh and tools/recompile_rsp.sh.
# Nothing built here may be committed or distributed: it contains
# recompiled game code.
#
#   tools/build_pc.sh [--headless-only | --3ds-runtime | --3ds-preempt] [extra cmake arguments]
#
# --headless-only skips RT64 (a long first build) and needs neither SDL2
# nor Vulkan.
# --3ds-runtime builds the headless one on the patched runtime of the 3DS
# build (tools/build_3ds.sh must have run) into build/pc-3dsrt/, to separate
# problems in that runtime from problems on the console.
# --3ds-preempt is the same with preemption at every event, which the console
# has off unless settings.ini asks for it, into build/pc-3dspre/.
set -euo pipefail

cd "$(dirname "$0")/.."
[[ -f generated/funcs/recomp_overlays.inl ]] || { echo "run tools/recompile.sh first" >&2; exit 1; }
ls generated/rsp/*.cpp >/dev/null 2>&1 || { echo "run tools/recompile_rsp.sh first" >&2; exit 1; }

windowed=ON
out=build/pc
runtime=()
if [[ ${1:-} == --headless-only ]]; then
    windowed=OFF
    shift
elif [[ ${1:-} == --3ds-runtime || ${1:-} == --3ds-preempt ]]; then
    windowed=OFF
    out=build/pc-3dsrt
    if [[ $1 == --3ds-preempt ]]; then
        out=build/pc-3dspre
        runtime+=(-DRE2_PREEMPT=ON)
    fi
    [[ -d build/3ds/src/N64ModernRuntime ]] || { echo "run tools/build_3ds.sh first" >&2; exit 1; }
    runtime+=(-DRE2_NMR_DIR="$PWD/build/3ds/src/N64ModernRuntime" -DRE2_NMR_IS_PATCHED=ON -DRECOMP_NO_MODS=ON)
    shift
fi
if command -v ccache >/dev/null; then
    runtime+=(-DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache)
fi

cmake -S . -B "$out" -G Ninja -DCMAKE_BUILD_TYPE="${BUILD_TYPE:-RelWithDebInfo}" \
    -DCMAKE_C_COMPILER="${CC:-clang}" -DCMAKE_CXX_COMPILER="${CXX:-clang++}" \
    -DRE2_WINDOWED=$windowed "${runtime[@]}" "$@"
if [[ $windowed == ON ]]; then
    cmake --build "$out" --target ink-ribbon-headless ink-ribbon
    echo "ok: build/pc/ink-ribbon-headless and build/pc/ink-ribbon"
else
    cmake --build "$out" --target ink-ribbon-headless
    echo "ok: $out/ink-ribbon-headless"
fi
