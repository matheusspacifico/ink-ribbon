#!/usr/bin/env bash
# Run RSPRecomp over the RSP microcode that is not graphics: MusyX audio
# and the five movie/image tasks (config/rsp/*.toml). Input is the expanded
# image from tools/build_split.sh; output is generated/rsp/*.cpp, which is
# derived from the ROM and git-ignored.
set -euo pipefail

cd "$(dirname "$0")/.."
RSPRECOMP=build/N64Recomp/RSPRecomp
ROM=build/baserom.us.rev1.expanded.z64
OUT=generated/rsp

[[ -x $RSPRECOMP ]] || { echo "missing $RSPRECOMP; run tools/build_host_tools.sh" >&2; exit 1; }
[[ -f $ROM ]] || { echo "missing $ROM; run tools/build_split.sh" >&2; exit 1; }

rm -rf "$OUT"
mkdir -p "$OUT"
count=0
for cfg in config/rsp/*.toml; do
    name=$(basename "$cfg" .toml)
    # RSPRecomp built without patches/N64Recomp/ reports an instruction it
    # does not know on stderr and carries on; treat any output as failure.
    if ! log=$("$RSPRECOMP" "$cfg" 2>&1) || [[ -n $log ]]; then
        echo "error: RSPRecomp failed on $cfg:" >&2
        echo "$log" >&2
        exit 1
    fi
    # Each of these microcodes ends in exactly one `break`; a text range
    # that is wrong shows up as none or several.
    breaks=$(grep -c '^ *// break ' "$OUT/$name.cpp" || true)
    if [[ $breaks -ne 1 ]]; then
        echo "error: $name has $breaks break instructions, expected 1" >&2
        exit 1
    fi
    count=$((count + 1))
done
echo "ok: $count microcodes under $OUT"
