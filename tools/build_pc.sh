#!/usr/bin/env bash
# Build the desktop executables into build/pc/:
#   ink-ribbon-headless   no window, no GPU; prints what the game does
#   ink-ribbon            RT64 + SDL2 window, input and audio
# Needs generated/ from tools/recompile.sh and tools/recompile_rsp.sh.
# Nothing built here may be committed or distributed: it contains
# recompiled game code.
#
#   tools/build_pc.sh [--headless-only] [extra cmake arguments]
#
# --headless-only skips RT64 (a long first build) and needs neither SDL2
# nor Vulkan.
set -euo pipefail

cd "$(dirname "$0")/.."
[[ -f generated/funcs/recomp_overlays.inl ]] || { echo "run tools/recompile.sh first" >&2; exit 1; }
ls generated/rsp/*.cpp >/dev/null 2>&1 || { echo "run tools/recompile_rsp.sh first" >&2; exit 1; }

windowed=ON
if [[ ${1:-} == --headless-only ]]; then
    windowed=OFF
    shift
fi

cmake -S . -B build/pc -G Ninja -DCMAKE_BUILD_TYPE="${BUILD_TYPE:-RelWithDebInfo}" \
    -DCMAKE_C_COMPILER="${CC:-clang}" -DCMAKE_CXX_COMPILER="${CXX:-clang++}" \
    -DRE2_WINDOWED=$windowed "$@"
if [[ $windowed == ON ]]; then
    cmake --build build/pc --target ink-ribbon-headless ink-ribbon
    echo "ok: build/pc/ink-ribbon-headless and build/pc/ink-ribbon"
else
    cmake --build build/pc --target ink-ribbon-headless
    echo "ok: build/pc/ink-ribbon-headless"
fi
