#!/usr/bin/env bash
# Build the 3DS executable: build/3ds/ink-ribbon.3dsx
#
#   tools/build_3ds.sh [extra cmake arguments]
#
# Needs devkitPro (docs/TOOLCHAIN.md), the submodules and generated/ from
# tools/recompile.sh and tools/recompile_rsp.sh. The result contains
# recompiled game code: never commit or distribute it.
#
# The runtime needs rt64-3ds's patch series for the 3DS. No submodule is
# edited: the pinned commits of lib/N64ModernRuntime and lib/rt64-3ds are
# exported to build/3ds/src/ and patched there, with
#   lib/rt64-3ds/nmr-patches/     upstream's series for the runtime
#   patches/N64ModernRuntime/     ours for the runtime, PC build included
#   patches/N64ModernRuntime-3ds/ ours on top of upstream's series
#   patches/rt64-3ds/             ours for rt64-3ds, if there are any
# The PC build keeps using the stock runtime. See docs/ARCHITECTURE.md.
set -euo pipefail

cd "$(dirname "$0")/.."
: "${DEVKITPRO:?DEVKITPRO is not set (docs/TOOLCHAIN.md)}"
export DEVKITARM="${DEVKITARM:-$DEVKITPRO/devkitARM}"
[[ -f generated/funcs/recomp_overlays.inl ]] || { echo "run tools/recompile.sh first" >&2; exit 1; }
ls generated/rsp/*.cpp >/dev/null 2>&1 || { echo "run tools/recompile_rsp.sh first" >&2; exit 1; }

NMR=lib/N64ModernRuntime
RT=lib/rt64-3ds
# What is exported, as <submodule path>:<place under build/3ds/src>.
TREES=(
    "$NMR:N64ModernRuntime"
    "$NMR/N64Recomp:N64ModernRuntime/N64Recomp"
    "$NMR/thirdparty/miniz:N64ModernRuntime/thirdparty/miniz"
    "$NMR/thirdparty/o1heap:N64ModernRuntime/thirdparty/o1heap"
    "$NMR/thirdparty/xxHash:N64ModernRuntime/thirdparty/xxHash"
    "$RT:rt64-3ds"
    "$RT/third_party/OpenDSP:rt64-3ds/third_party/OpenDSP"
    "$RT/third_party/GamepadMotionHelpers:rt64-3ds/third_party/GamepadMotionHelpers"
)
OUT=build/3ds
SRC=$OUT/src

apply() { # apply <patch file> <directory>
    # The exported files have LF line endings; some patches were made
    # against CRLF working copies.
    if ! tr -d '\r' < "$1" | patch -d "$2" -p1 --quiet --no-backup-if-mismatch; then
        echo "$1 does not apply" >&2
        exit 1
    fi
}

export_sources() {
    local new=$OUT/src.new entry from to p
    rm -rf "$new"
    for entry in "${TREES[@]}"; do
        from=${entry%%:*} to=$new/${entry#*:}
        mkdir -p "$to"
        # Whatever core.autocrlf says, export what is in the repository.
        git -c core.autocrlf=false -C "$from" archive HEAD | tar x -C "$to"
    done
    for p in "$RT"/nmr-patches/n64recomp/*.patch; do
        # 0008 changes N64Recomp's --dump-context, a host tool this build
        # does not use, and does not apply to our newer N64Recomp.
        [[ $(basename "$p") == 0008-* ]] || apply "$p" "$new/N64ModernRuntime/N64Recomp"
    done
    for p in "$RT"/nmr-patches/nmr/*.patch patches/N64ModernRuntime/*.patch \
             patches/N64ModernRuntime-3ds/*.patch; do
        apply "$p" "$new/N64ModernRuntime"
    done
    for p in patches/rt64-3ds/*.patch; do
        [[ -e $p ]] || continue
        apply "$p" "$new/rt64-3ds"
    done
    # By checksum and without copying times (no -a): only files whose content
    # changed are touched, so only what depends on them is rebuilt.
    mkdir -p "$SRC"
    rsync -rlp --checksum --delete "$new/" "$SRC/"
    rm -rf "$new"
}

# Export again only when a pinned commit, a patch or this script changed.
key=$({
    for entry in "${TREES[@]}"; do
        [[ -e ${entry%%:*}/.git ]] || { echo "${entry%%:*} is missing; run: git submodule update --init --recursive" >&2; exit 1; }
        git -C "${entry%%:*}" rev-parse HEAD
    done
    cat "$0" patches/N64ModernRuntime/*.patch patches/N64ModernRuntime-3ds/*.patch
    cat patches/rt64-3ds/*.patch 2>/dev/null || true
} | sha256sum)
if [[ ! -d $SRC || $(cat "$OUT/src.key" 2>/dev/null) != "$key" ]]; then
    echo "exporting and patching the runtime and rt64-3ds into $SRC"
    export_sources
    echo "$key" > "$OUT/src.key"
fi

launcher=()
if command -v ccache >/dev/null; then
    launcher=(-DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache)
fi
cmake -S platform/3ds -B "$OUT/cmake" -G Ninja -DCMAKE_BUILD_TYPE=Release --log-level=WARNING \
    -DCMAKE_TOOLCHAIN_FILE="$PWD/$SRC/rt64-3ds/cmake/devkitARM-3ds.cmake" "${launcher[@]}" "$@"
cmake --build "$OUT/cmake"
cp "$OUT/cmake/ink-ribbon.3dsx" "$OUT/ink-ribbon.3dsx"
# With symbols, to decode addresses in a crash dump of this build.
cp "$OUT/cmake/ink-ribbon" "$OUT/ink-ribbon.elf"
"$DEVKITARM/bin/arm-none-eabi-size" "$OUT/cmake/ink-ribbon" | tail -1 |
    awk '{ printf "code %d KiB, data %d KiB, bss %d KiB\n", $1/1024, $2/1024, $3/1024 }'
echo "ok: $OUT/ink-ribbon.3dsx"
