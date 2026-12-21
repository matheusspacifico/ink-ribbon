#!/usr/bin/env python3
"""List functions that splat merged into the function before them.

A function that never returns (a thread's main loop ending in `j`) has no
`jr $ra` to mark its end. If the next function is only ever reached through
a pointer stored in data, nothing tells splat a new function starts there,
and the recompiled program stops with "Failed to find function at ...".

This prints every word in a code segment's image that
  - points into that segment's text, not at a known function start,
  - at an instruction of the form `addiu $sp, $sp, -N`,
  - preceded (two instructions back) by an unconditional jump or return.

Each hit should be added to config/symbol_addrs.txt as a function. Functions
without a stack frame cannot be found this way. Exit status 1 if any hit.

Usage: find_missed_funcs.py [ELF]
"""
import bisect
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from find_jtbl_funcs import ROOT, SHF_EXECINSTR, read_elf  # noqa: E402


def main():
    elf = sys.argv[1] if len(sys.argv) > 1 else ROOT / "build/re2.elf"
    sections, funcs = read_elf(elf)
    hits = 0
    for idx, sec in enumerate(sections):
        if idx not in funcs or not sec["flags"] & SHF_EXECINSTR:
            continue
        frags = funcs[idx]
        starts = sorted(f[0] for f in frags)
        known = set(starts)
        lo, hi = frags[0][0], frags[-1][0] + frags[-1][1]
        base, data = sec["addr"], sec["data"]

        def word(addr):
            return struct.unpack_from(">I", data, addr - base)[0]

        found = {}
        for off in range(0, len(data) - 3, 4):
            v = word(base + off)
            if not (lo < v < hi) or v % 4 or v in known:
                continue
            first = word(v)
            if first >> 16 != 0x27BD or not first & 0x8000:
                continue                    # not addiu $sp, $sp, -N
            prev = word(v - 8)
            op = prev >> 26
            unconditional = (op == 2 or prev & 0xFC1FFFFF == 0x00000008
                             or (op == 4 and (prev >> 16) & 0x3FF == 0) or prev == 0)
            if unconditional:
                found.setdefault(v, []).append(base + off)
        for v, refs in sorted(found.items()):
            owner = starts[bisect.bisect_right(starts, v) - 1]
            seg = sec["name"].lstrip(".")
            print(f"{seg}: 0x{v:08X} is a function start inside 0x{owner:08X} "
                  f"(pointer at 0x{refs[0]:08X})")
            hits += 1
    print(f"{hits} missed function(s)")
    return 1 if hits else 0


if __name__ == "__main__":
    sys.exit(main())
