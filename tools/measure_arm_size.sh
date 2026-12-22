#!/usr/bin/env bash
# Measure how big the recompiled game is when compiled for the Old 3DS.
#
#   tools/measure_arm_size.sh [CONFIG...]
#
# CONFIG is <optimisation>-<registers>[-preempt]:
#   O2, Os    compiler optimisation level
#   gpr64     N64 registers held in 64 bits (N64Recomp's normal output)
#   gpr32     held in 32 bits (rt64-3ds's RECOMP_GPR32). About a dozen
#             functions of this game use 64-bit registers and would need
#             replacing; here they are compiled anyway, for their size only.
#   preempt   with a preemption check at every function entry, as Tooie3D
# Default: O2-gpr64 Os-gpr64. Each takes about 30 s on 12 cores the first
# time and seconds after that (ccache).
#
# Compiles generated/funcs and generated/rsp with devkitARM and the 3DS
# architecture flags and adds up the object code by group: code that is
# always resident, overlays at their native address, and the second "slot B"
# copies (docs/RECOMP_DESIGN.md section 4). Nothing is linked. Objects go to
# build/arm-size/.
#
# The stock recomp.h does not compile for a 32-bit target. A copy of it is
# patched with rt64-3ds's patches, taken from $RT64_3DS (a checkout of
# https://github.com/oneup03/rt64-3ds; default lib/rt64-3ds).
set -euo pipefail

cd "$(dirname "$0")/.."
[[ -f generated/funcs/recomp_overlays.inl ]] || { echo "run tools/recompile.sh first" >&2; exit 1; }
ls generated/rsp/*.cpp >/dev/null 2>&1 || { echo "run tools/recompile_rsp.sh first" >&2; exit 1; }
rt64_3ds=${RT64_3DS:-lib/rt64-3ds}
patches=$rt64_3ds/nmr-patches/n64recomp
[[ -d $patches ]] || { echo "no $patches; set RT64_3DS to an rt64-3ds checkout" >&2; exit 1; }
: "${DEVKITPRO:=/opt/devkitpro}"
: "${DEVKITARM:=$DEVKITPRO/devkitARM}"

out=build/arm-size
mkdir -p "$out/include"
# The submodule's working copy may have CRLF line endings; the patches do not.
tr -d '\r' < lib/N64ModernRuntime/N64Recomp/include/recomp.h > "$out/include/recomp.h"
for p in "$patches"/000[124]-*.patch; do
    patch -d "$out" -p1 --quiet < "$p"
done

exec python3 tools/measure_arm_size.py "$DEVKITARM/bin/arm-none-eabi-" "$out" "$@"
