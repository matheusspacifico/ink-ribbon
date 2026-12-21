#!/usr/bin/env bash
# Phase 1 exit test: reassemble the splat output and compare with the ROM.
#
#   tools/build_split.sh           expand, split, assemble, link, compare
#   tools/build_split.sh --no-split  reuse the existing asm/ and assets/
#
# Everything this writes (build/, asm/, assets/) is derived from the ROM and
# is git-ignored. Result: build/re2.elf (symbols for N64Recomp) and
# build/re2.z64, whose first 64 MiB must equal the cartridge image.
set -euo pipefail

cd "$(dirname "$0")/.."
ROM=rom/baserom.us.rev1.z64
EXPANDED=build/baserom.us.rev1.expanded.z64
CROSS=${CROSS:-mips-linux-gnu-}
JOBS=${JOBS:-$(nproc)}

tools/verify_rom.sh "$ROM"

if [[ "${1:-}" != "--no-split" ]]; then
    python3 tools/decompress_rom.py "$ROM" "$EXPANDED" --map build/expanded_map.tsv
    rm -rf asm assets
    (cd config && splat split splat.yaml) > build/splat.log 2>&1 \
        || { tail -n 40 build/splat.log >&2; exit 1; }
fi

ASFLAGS=(-W -EB -mips3 -mabi=32 -march=vr4300 -mtune=vr4300 -G 0 -no-pad-sections
         -I build/include -I config -I .)

export CROSS
assemble() {  # $1 = source .s
    local out="build/${1%.s}.o"
    mkdir -p "$(dirname "$out")"
    "${CROSS}as" "${@:2}" -o "$out" "$1"
}
binobj() {    # $1 = .bin
    local out="build/${1%.bin}.o"
    mkdir -p "$(dirname "$out")"
    "${CROSS}ld" -r -b binary -o "$out" "$1"
}
export -f assemble binobj

find asm -name '*.s' -print0 | sort -z |
    xargs -0 -P "$JOBS" -I{} bash -c 'assemble "$@"' _ {} "${ASFLAGS[@]}"
find assets -name '*.bin' -print0 | sort -z |
    xargs -0 -P "$JOBS" -I{} bash -c 'binobj "$@"' _ {}

"${CROSS}ld" -EB -T build/undefined_funcs_auto.txt -T build/undefined_syms_auto.txt \
    -T build/re2.ld -Map build/re2.map --no-check-sections -o build/re2.elf
"${CROSS}objcopy" -O binary --gap-fill 0x00 build/re2.elf build/re2.z64

fail=0
if cmp -s build/re2.z64 "$EXPANDED"; then
    echo "ok: expanded image matches (all inflated code reassembles identically)"
else
    echo "MISMATCH: build/re2.z64 differs from $EXPANDED" >&2
    cmp build/re2.z64 "$EXPANDED" | head -n 1 >&2 || true
    fail=1
fi

expected=$(sha1sum "$ROM" | cut -d' ' -f1)
actual=$(head -c $((0x4000000)) build/re2.z64 | sha1sum | cut -d' ' -f1)
if [[ "$actual" == "$expected" ]]; then
    echo "ok: first 64 MiB of the rebuilt image has the cartridge SHA-1 $expected"
else
    echo "MISMATCH: cartridge region SHA-1 is $actual, expected $expected" >&2
    fail=1
fi
exit $fail
