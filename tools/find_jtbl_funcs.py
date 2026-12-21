#!/usr/bin/env python3
"""Find functions whose switch statements splat split into pieces.

GCC places the case blocks of a switch after the function's first `jr $ra`.
splat ends a function at that return and turns each case block into its own
"function", so the jump table points outside the function that uses it and
N64Recomp cannot size the table. This tool reads build/re2.elf, finds every
jump-table dispatch (`lui`/`addiu` or `lui`/`lw` of a table address followed
by `jr` through a register), reads the table, and works out where the
function really ends. It writes the true sizes as splat symbol definitions:

    func_800701D8 = 0x800701D8; // type:func size:0x...

Output: config/symbol_addrs_jtbl.txt (addresses and sizes only; committed).
Re-run after changing the split, then run tools/build_split.sh again.
Entries already in the output file are kept (the ELF then shows those
functions whole), so running it twice gives the same file. To start from
nothing, delete the file, drop it from the split and rebuild first.

Usage: find_jtbl_funcs.py [ELF] [-o OUT] [-v]
"""
import argparse
import bisect
import re
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

SHF_EXECINSTR = 0x4
STT_NOTYPE = 0
STT_FUNC = 2
LOOKBACK = 16          # instructions searched before a `jr` for its setup
MAX_ENTRIES = 1024


def read_elf(path):
    """Return (sections, funcs). sections: list of dicts; funcs: per section
    index a sorted list of (addr, size, name)."""
    d = Path(path).read_bytes()
    if d[:6] != b"\x7fELF\x01\x02":
        sys.exit("error: expected a 32-bit big-endian ELF")
    shoff, = struct.unpack_from(">I", d, 0x20)
    shentsize, shnum, shstrndx = struct.unpack_from(">3H", d, 0x2E)
    raw = [struct.unpack_from(">10I", d, shoff + i * shentsize) for i in range(shnum)]
    strtab = raw[shstrndx]

    def cstr(base, off):
        end = d.index(b"\0", base + off)
        return d[base + off:end].decode()

    sections = []
    symtab = None
    for name, typ, flags, addr, off, size, link, info, align, entsize in raw:
        sections.append(dict(name=cstr(strtab[4], name), type=typ, flags=flags,
                             addr=addr, off=off, size=size,
                             data=d[off:off + size] if typ == 1 else b""))
        if typ == 2:
            symtab = (off, size, link)
    funcs = {}
    soff, ssize, slink = symtab
    stroff = raw[slink][4]
    for i in range(ssize // 16):
        name, value, size, info, other, shndx = struct.unpack_from(">IIIBBH", d, soff + i * 16)
        # splat types the case blocks it split off as sized NOTYPE labels.
        if info & 0xF in (STT_FUNC, STT_NOTYPE) and shndx < len(sections) and size:
            sym = cstr(stroff, name)
            if not sym.endswith(".NON_MATCHING"):
                funcs.setdefault(shndx, []).append((value, size, sym))
    for lst in funcs.values():
        lst.sort()
    return sections, funcs


def sext16(x):
    return x - 0x10000 if x & 0x8000 else x


def analyze_section(sec, frags, verbose, keep):
    """Yield (name, start, size) for fragments that must grow, and for the
    functions in `keep` (start addresses listed by an earlier run, which the
    current split therefore already shows at full size)."""
    base = sec["addr"]
    data = sec["data"]
    starts = [f[0] for f in frags]
    text_lo = frags[0][0]
    text_hi = frags[-1][0] + frags[-1][1]

    def word(addr):
        return struct.unpack_from(">I", data, addr - base)[0]

    def frag_index(addr):
        i = bisect.bisect_right(starts, addr) - 1
        if i < 0 or addr >= frags[i][0] + frags[i][1]:
            return None
        return i

    # Every `jal` target in this section is a real function start; a jump
    # table never points at one.
    jal_targets = set()
    for start, size, _ in frags:
        for a in range(start, start + size, 4):
            w = word(a)
            if w >> 26 == 3:
                jal_targets.add((a & 0xF0000000) | ((w & 0x3FFFFFF) << 2))

    # Pass 1: find dispatches and their table addresses.
    dispatches = []     # (jr address, table address, bound or None)
    for start, size, _ in frags:
        for a in range(start, start + size, 4):
            w = word(a)
            if w & 0xFC1FFFFF != 0x00000008 or (w >> 21) & 31 == 31:
                continue        # not `jr reg`, or `jr $ra`
            table = None
            bound = None
            lui = {}
            for b in range(max(text_lo, a - LOOKBACK * 4), a, 4):
                x = word(b)
                op, rs, rt, imm = x >> 26, (x >> 21) & 31, (x >> 16) & 31, x & 0xFFFF
                if op == 0x0F:                       # lui
                    lui[rt] = imm << 16
                elif op == 0x09 and rs in lui and rs == rt:   # addiu r, r, lo
                    table = (lui[rs] + sext16(imm)) & 0xFFFFFFFF
                elif op == 0x23 and rs in lui:       # lw x, lo(r)
                    cand = (lui[rs] + sext16(imm)) & 0xFFFFFFFF
                    if base <= cand < base + len(data) and cand % 4 == 0:
                        table = cand
                elif op == 0x0B:                     # sltiu: case count
                    bound = imm
            if table is None or not (base <= table < base + len(data)) or table % 4:
                continue
            if not (text_lo <= word(table) < text_hi):
                continue
            dispatches.append((a, table, bound))
    table_starts = sorted({t for _, t, _ in dispatches})

    # Pass 2: read each table and grow the function that owns it.
    grow = {}           # fragment index -> end address
    for jr, table, bound in dispatches:
        owner = frag_index(jr)
        fstart = frags[owner][0]
        nxt = bisect.bisect_right(table_starts, table)
        limit = table_starts[nxt] if nxt < len(table_starts) else base + len(data)
        targets = []
        t = table
        while t < limit and len(targets) < (bound or MAX_ENTRIES):
            e = word(t)
            if not (fstart <= e < text_hi) or e % 4 or e in jal_targets:
                break
            targets.append(e)
            t += 4
        if bound and len(targets) != bound:
            print(f"warning: {sec['name']}: table {table:08X} (jr at {jr:08X}) "
                  f"has {len(targets)} usable entries, sltiu bound {bound}",
                  file=sys.stderr)
        if not targets:
            continue
        end = max(grow.get(owner, 0), frags[owner][0] + frags[owner][1])
        pending = list(targets)
        scanned = fstart
        while True:
            for e in pending:
                i = frag_index(e)
                if i is not None:
                    end = max(end, frags[i][0] + frags[i][1])
            pending = []
            # Branches inside the grown body may reach further still.
            for a in range(scanned, end, 4):
                x = word(a)
                op, rt = x >> 26, (x >> 16) & 31
                is_branch = op in (4, 5, 6, 7, 20, 21, 22, 23) or \
                    (op == 1 and rt in (0, 1, 2, 3, 16, 17, 18, 19)) or \
                    (op in (17,) and (x >> 21) & 31 == 8)
                if is_branch:
                    tgt = a + 4 + sext16(x & 0xFFFF) * 4
                    if end <= tgt < text_hi and tgt not in jal_targets:
                        pending.append(tgt)
                elif op == 2:                        # j within the function
                    tgt = (a & 0xF0000000) | ((x & 0x3FFFFFF) << 2)
                    if end <= tgt < text_hi and tgt not in jal_targets \
                            and tgt - end < 0x2000:
                        pending.append(tgt)
            scanned = end
            if not pending:
                break
        if end > frags[owner][0] + frags[owner][1] or fstart in keep:
            grow[owner] = max(grow.get(owner, 0), end)
        if verbose:
            print(f"{sec['name']}: jr {jr:08X} table {table:08X} x{len(targets)} "
                  f"-> {frags[owner][2]} ends {end:08X}", file=sys.stderr)

    # A grown function may swallow a fragment that itself owns a table.
    for i in sorted(grow):
        end = grow[i]
        changed = True
        while changed:
            changed = False
            for j, e in grow.items():
                if j != i and frags[i][0] < frags[j][0] < end and e > end:
                    end = e
                    changed = True
        grow[i] = end
    for i in sorted(grow):
        if any(j != i and frags[j][0] < frags[i][0] < grow[j] for j in grow):
            continue            # swallowed by an earlier function
        yield frags[i][2], frags[i][0], grow[i] - frags[i][0]


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("elf", nargs="?", default=ROOT / "build/re2.elf")
    ap.add_argument("-o", "--out", default=ROOT / "config/symbol_addrs_jtbl.txt")
    ap.add_argument("-v", "--verbose", action="store_true")
    args = ap.parse_args()

    # Functions named by hand carry their own size in symbol_addrs.txt
    # (hand-written assembly such as libultra's exception handler breaks
    # the assumptions made here).
    named = set()
    for line in (ROOT / "config/symbol_addrs.txt").read_text().splitlines():
        m = re.match(r"\s*\w+\s*=\s*(0x[0-9A-Fa-f]+)\s*;", line)
        if m:
            named.add(int(m.group(1), 16))

    # An earlier run's entries are already applied in the ELF being read, so
    # those functions no longer look split. Keep them, with sizes recomputed.
    previous = {}
    out = Path(args.out)
    if out.exists():
        for line in out.read_text().splitlines():
            m = re.match(r"\s*\w+\s*=\s*(0x[0-9A-Fa-f]+)\s*;.*?(?:segment:(\w+))?\s*$", line)
            if m:
                previous.setdefault(m.group(2) or "", set()).add(int(m.group(1), 16))

    sections, funcs = read_elf(args.elf)
    lines = []
    for idx, sec in enumerate(sections):
        if not sec["flags"] & SHF_EXECINSTR or idx not in funcs:
            continue
        seg = sec["name"].lstrip(".")
        keep = previous.get("" if seg in ("boot", "main") else seg, set())
        for name, start, size in analyze_section(sec, funcs[idx], args.verbose, keep):
            if seg in ("boot", "main") and start in named:
                continue
            attr = f"type:func size:0x{size:X}"
            if seg not in ("boot", "main"):
                attr += f" segment:{seg}"
            lines.append(f"{name} = 0x{start:08X}; // {attr}")
    header = (
        "// Written by tools/find_jtbl_funcs.py; do not edit by hand.\n"
        "// True sizes of functions that contain a switch: their case blocks\n"
        "// follow the first return, where splat would otherwise end them.\n"
    )
    Path(args.out).write_text(header + "\n".join(lines) + "\n")
    print(f"wrote {args.out}: {len(lines)} functions")


if __name__ == "__main__":
    main()
