#!/usr/bin/env bash
# Draw a captured frame on the PC with the 3DS renderer's interpreter:
#
#   RE2_CAPTURE="DIR,38" build/pc-3dsrt/ink-ribbon-headless ROM --seconds 40
#   tools/dl_replay.sh OUT.ppm DIR/t038.0_0[0-3].bin
#
# Uses the patched rt64-3ds in build/3ds/src (tools/build_3ds.sh). Lists and
# pictures are game data: never commit them.
set -euo pipefail

root=$(cd "$(dirname "$0")/.." && pwd)
src=$root/build/3ds/src
rt=$src/rt64-3ds
bin=$root/build/dl_replay
[[ -d $rt ]] || { echo "run tools/build_3ds.sh first" >&2; exit 1; }
sources=("$root/src/main/dl_replay.cpp" "$rt/tools/dl_test/refrender.cpp"
         "$rt/src/renderer/rt64_3ds_dl.cpp" "$rt/src/renderer/rt64_3ds_interp.cpp")
if [[ ! -x $bin || -n $(find "$root"/src/main/{list_frame.hpp,dl_replay.cpp} "$root/src/include/re2_render.hpp" \
        "$rt/src/renderer" "$rt/tools/dl_test" -newer "$bin" -print -quit) ]]; then
    "${CXX:-g++}" -std=c++20 -O1 -g -w -fsanitize=address,undefined \
        -I"$src/N64ModernRuntime/ultramodern/include" -I"$rt/src/renderer" -I"$rt/tools/dl_test" -I"$root/src/include" \
        "${sources[@]}" -o "$bin"
fi
# rt64-3ds never frees its interpreter: not a leak worth reporting.
ASAN_OPTIONS=detect_leaks=0 exec "$bin" "$@"
