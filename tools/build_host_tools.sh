#!/usr/bin/env bash
# Build the host tools from lib/N64Recomp: N64Recomp (MIPS -> C) and
# RSPRecomp (RSP microcode -> C++). Output: build/N64Recomp/.
#
# The submodule is never edited. Its tree is copied to build/N64Recomp-src/,
# the patches in patches/N64Recomp/ are applied to the copy, and the tools
# are built from the copy.
set -euo pipefail

cd "$(dirname "$0")/.."

if [[ ! -f lib/N64Recomp/CMakeLists.txt || ! -f lib/N64Recomp/lib/fmt/CMakeLists.txt ]]; then
    echo "lib/N64Recomp is missing; run: git submodule update --init --recursive" >&2
    exit 1
fi

SRC=build/N64Recomp-src
mkdir -p "$SRC"
# --checksum: leave files whose content is unchanged alone, so that only
# what a patch touches is rebuilt.
rsync -a --checksum --delete --exclude .git lib/N64Recomp/ "$SRC/"
for p in patches/N64Recomp/*.patch; do
    patch -d "$SRC" -p1 --binary --forward --quiet < "$p"
    echo "applied $p"
done

# A build directory configured from the submodule itself cannot be reused.
if [[ -f build/N64Recomp/CMakeCache.txt ]] &&
   ! grep -q "^CMAKE_HOME_DIRECTORY:INTERNAL=$PWD/$SRC\$" build/N64Recomp/CMakeCache.txt; then
    rm -rf build/N64Recomp
fi

cmake -S "$SRC" -B build/N64Recomp -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/N64Recomp --target N64Recomp RSPRecomp
echo "ok: build/N64Recomp/N64Recomp and build/N64Recomp/RSPRecomp"
