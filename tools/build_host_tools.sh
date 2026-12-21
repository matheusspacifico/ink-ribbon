#!/usr/bin/env bash
# Build the host tools from lib/N64Recomp: N64Recomp (MIPS -> C) and
# RSPRecomp (RSP microcode -> C++). Output: build/N64Recomp/.
set -euo pipefail

cd "$(dirname "$0")/.."

if [[ ! -f lib/N64Recomp/CMakeLists.txt || ! -f lib/N64Recomp/lib/fmt/CMakeLists.txt ]]; then
    echo "lib/N64Recomp is missing; run: git submodule update --init --recursive" >&2
    exit 1
fi

cmake -S lib/N64Recomp -B build/N64Recomp -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/N64Recomp --target N64Recomp RSPRecomp
echo "ok: build/N64Recomp/N64Recomp and build/N64Recomp/RSPRecomp"
