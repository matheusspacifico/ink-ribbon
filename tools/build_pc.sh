#!/usr/bin/env bash
# Build the desktop executables into build/pc/. Needs generated/ from
# tools/recompile.sh. Nothing built here may be committed or distributed:
# it contains recompiled game code.
set -euo pipefail

cd "$(dirname "$0")/.."
[[ -f generated/funcs/recomp_overlays.inl ]] || { echo "run tools/recompile.sh first" >&2; exit 1; }
ls generated/rsp/*.cpp >/dev/null 2>&1 || { echo "run tools/recompile_rsp.sh first" >&2; exit 1; }

cmake -S . -B build/pc -G Ninja -DCMAKE_BUILD_TYPE="${BUILD_TYPE:-RelWithDebInfo}" \
    -DCMAKE_C_COMPILER="${CC:-clang}" -DCMAKE_CXX_COMPILER="${CXX:-clang++}" "$@"
cmake --build build/pc
echo "ok: build/pc/ink-ribbon-headless"
