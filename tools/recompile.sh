#!/usr/bin/env bash
# Run N64Recomp over build/re2.elf (from tools/build_split.sh) and write the
# recompiled C to generated/funcs/. Everything written is derived from the
# ROM and is git-ignored.
set -euo pipefail

cd "$(dirname "$0")/.."
RECOMP=build/N64Recomp/N64Recomp
OUT=generated/funcs

[[ -x $RECOMP ]] || { echo "missing $RECOMP; run tools/build_host_tools.sh" >&2; exit 1; }
[[ -f build/re2.elf ]] || { echo "missing build/re2.elf; run tools/build_split.sh" >&2; exit 1; }

rm -rf "$OUT"
mkdir -p "$OUT"
# Paths in the config are relative to config/. "Tail call" lines are notes.
(cd config && "../$RECOMP" re2.us.rev1.toml) 2>&1 | grep -v '^\[Info\] Tail call' || true
[[ -f $OUT/recomp_overlays.inl ]] || { echo "N64Recomp failed" >&2; exit 1; }

# RSP microcode and inline tables live inside CPU text sections. None of
# them may come out as a recompiled function, and the recompiler must not
# have had to guess at any function ("static_*").
bad=$(grep -E ' (rsp_[a-z0-9_]*_text|[A-Za-z0-9_]*TextStart|musyx_asm_(table|inline)[a-zA-Z0-9_]*|static_[0-9]+_[0-9A-F]+)\('  "$OUT/funcs.h" || true)
if [[ -n $bad ]]; then
    echo "error: unexpected functions in the output:" >&2
    echo "$bad" >&2
    exit 1
fi
# Overlay table index -> expanded-image offset, address and size, for
# src/game/overlays.cpp. Slot B copies have the index of their patch entry.
[[ -f build/expanded_map.tsv ]] || { echo "missing build/expanded_map.tsv" >&2; exit 1; }
awk -F'\t' 'NR > 1 { printf "    { %d, %s, %s, %s },\n", $2, $3, $5, $4 }' \
    build/expanded_map.tsv > generated/overlay_map.inl

echo "ok: $(grep -c '^void' "$OUT/funcs.h") functions in $(ls "$OUT"/funcs_*.c | wc -l) files under $OUT"
