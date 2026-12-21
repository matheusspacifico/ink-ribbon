#!/usr/bin/env python3
"""List busy-wait loops: code that polls memory until another thread
changes it, with no call inside the loop.

On the N64 such a loop is interrupted and a higher-priority thread makes the
change. The recompiled program's threads only switch inside runtime calls,
so the loop never ends unless a hook gives other threads a turn
(`re2_spin_wait` in config/re2.us.rev1.toml).

A loop is reported when a backward branch spans at most 8 instructions that
contain a load but no call or store, and every load goes through a register
the loop does not change (otherwise it is a list walk or an array scan). Loops inside
libultra and loops that already have a hook are not reported.

Usage: find_spin_loops.py [ELF]      exit status 1 if any loop is unhooked
"""
import re
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from find_jtbl_funcs import ROOT, SHF_EXECINSTR, read_elf  # noqa: E402

BRANCHES = {4, 5, 6, 7, 20, 21, 22, 23}
LOADS = {0x20, 0x21, 0x23, 0x24, 0x25}
STORES = {0x28, 0x29, 0x2A, 0x2B, 0x2E, 0x38, 0x39, 0x3D, 0x3F}
# Functions that are data, and libultra (replaced by the runtime).
SKIP = re.compile(r"^(rsp_|gsp|musyx_asm_(table|inline)|os[A-Z]|__os|.*TextStart)")


def main():
    elf = sys.argv[1] if len(sys.argv) > 1 else ROOT / "build/re2.elf"
    toml = (ROOT / "config/re2.us.rev1.toml").read_text()
    hooked = {int(m, 16) for m in re.findall(r"before_vram\s*=\s*(0x[0-9A-Fa-f]+)", toml)}
    sections, funcs = read_elf(elf)
    missing = 0
    for idx, sec in enumerate(sections):
        name = sec["name"].lstrip(".")
        if idx not in funcs or not sec["flags"] & SHF_EXECINSTR or name.endswith("_b"):
            continue
        base, data = sec["addr"], sec["data"]

        def word(addr):
            return struct.unpack_from(">I", data, addr - base)[0]

        for start, size, fname in funcs[idx]:
            if SKIP.match(fname):
                continue
            for a in range(start, start + size, 4):
                x = word(a)
                op = x >> 26
                if op not in BRANCHES and not (op == 1 and (x >> 16) & 31 < 4):
                    continue
                off = x & 0xFFFF
                if off < 0x8000:
                    continue
                target = a + 4 + (off - 0x10000) * 4
                if target < start or (a - target) // 4 > 8:
                    continue
                body = [word(b) for b in range(target, a + 8, 4)]
                # Registers the loop changes (a `lui` reloads a constant).
                changed = set()
                for b in body:
                    bop, rt = b >> 26, (b >> 16) & 31
                    if bop in LOADS or bop in (8, 9, 10, 11, 12, 13, 14):
                        changed.add(rt)
                    elif bop == 0 and b != 0:
                        changed.add((b >> 11) & 31)
                spin = False
                ok = True
                for b in body:
                    bop, rs, fn = b >> 26, (b >> 21) & 31, b & 63
                    if bop == 3 or bop in STORES or (bop == 0 and fn in (8, 9, 12, 13)):
                        ok = False          # call, store, jump, syscall, break
                    elif bop in LOADS:
                        if rs in changed:
                            ok = False      # a list walk or an array scan
                        spin = True
                    elif bop in (0x31, 0x35):
                        ok = False          # floating-point load: a table scan
                if not ok or not spin:
                    continue
                state = "hooked" if target in hooked else "NOT HOOKED"
                if target not in hooked:
                    missing += 1
                print(f"{name}: {fname} polls memory at 0x{target:08X}-0x{a:08X}: {state}")
    print(f"{missing} busy-wait loop(s) without a hook")
    return 1 if missing else 0


if __name__ == "__main__":
    sys.exit(main())
