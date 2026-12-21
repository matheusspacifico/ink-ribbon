#!/usr/bin/env bash
# Report which development tools are present. Exit 1 if a required one is missing.
# Install commands for anything missing are in docs/TOOLCHAIN.md.
set -uo pipefail

missing_required=0

check() { # check <required|optional> <label> <command...>
    local level="$1" label="$2"; shift 2
    if "$@" >/dev/null 2>&1; then
        printf '  [ok]      %s\n' "$label"
    elif [[ "$level" == required ]]; then
        printf '  [MISSING] %s\n' "$label"; missing_required=1
    else
        printf '  [absent]  %s (optional)\n' "$label"
    fi
}
has() { command -v "$1"; }
dkp() { dkp-pacman -Q "$1"; }

echo "Host toolchain"
check required "git"                      has git
check required "cmake >= 3.20"            bash -c '[[ $(cmake --version | head -1 | grep -oE "[0-9]+\.[0-9]+" | head -1 | tr -d .) -ge 320 ]]'
check required "ninja"                    has ninja
check required "make"                     has make
check required "C++20 host compiler"      has g++
check required "clang with MIPS target"   bash -c 'clang --print-targets | grep -q mips'
check required "ld.lld"                   has ld.lld
check required "python3"                  has python3
check required "rsync"                    has rsync
check required "patch"                    has patch
check optional "ccache"                   has ccache

echo "3DS toolchain (devkitPro)"
check required "DEVKITPRO env var"        bash -c '[[ -d "${DEVKITPRO:-}" ]]'
check required "devkitARM"                bash -c '[[ -x "${DEVKITARM:-}/bin/arm-none-eabi-gcc" ]]'
check required "libctru"                  dkp libctru
check required "citro3d"                  dkp citro3d
check required "citro2d"                  dkp citro2d
check required "3ds-cmake"                dkp 3ds-cmake
check required "picasso (shader asm)"     has picasso
check required "tex3ds"                   has tex3ds
check required "3dsxtool"                 has 3dsxtool
check required "3dslink (wifi deploy)"    has 3dslink
check optional "makerom (CIA build)"      has makerom
check optional "bannertool (CIA banner)"  has bannertool

echo "Reverse-engineering tools"
check required "splat (ROM splitter)"     has splat
check required "mips binutils"            has mips-linux-gnu-as
check optional "llvm-objdump"             has llvm-objdump
check optional "N64Recomp (tools/build_host_tools.sh)" test -x build/N64Recomp/N64Recomp

echo "Testing"
check optional "Azahar 3DS emulator"      bash -c 'has azahar || has azahar.exe'

echo "ROM"
check required "rom/baserom.us.rev1.z64 verified" "$(dirname "$0")/verify_rom.sh"

if (( missing_required )); then
    echo; echo "Some required tools are missing - see docs/TOOLCHAIN.md"; exit 1
fi
echo; echo "Environment ready."
