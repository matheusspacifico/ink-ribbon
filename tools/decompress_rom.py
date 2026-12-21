#!/usr/bin/env python3
"""Build the "expanded" ROM that splat and N64Recomp work on.

The game keeps almost all of its code zlib-compressed and locates it through
the overlay table in the boot segment (see docs/ROM_NOTES.md). splat cannot
disassemble compressed code, so this tool writes a new image:

    [0, 64 MiB)      the original ROM, byte for byte
    [64 MiB, ...)    every overlay-table entry inflated, each aligned to 16,
                     followed by the relocated ("slot B") copies of the
                     overlays that have a byte-patch list

Nothing in the first 64 MiB moves, so every ROM offset used by the game stays
valid. The output is derived from the ROM: it is written under build/ and
must never be committed.

Usage: decompress_rom.py [ROM] [OUT] [--map MAP.tsv]
"""
import argparse
import struct
import sys
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

ROM_SIZE = 0x4000000
TABLE_MAGIC = b"OVERLAYTABLENUMC"
TABLE_ROM = 0x12CD0          # ROM offset of the magic; entries follow it
END_MARK = 0xCDCDCDCD        # size field of the terminating entry
ALIGN = 0x10
# Entries appended first, in this order. Entry 3 is referenced directly by
# the main segment (it is resident, not swapped), and splat needs all
# non-exclusive code to be contiguous in ROM order, ahead of the overlays.
APPEND_FIRST = (1, 3)


def read_table(rom: bytes):
    """Return [(index, rom_start, stored_size, vram_start, vram_end)].

    Index 0 is the magic string itself, so real entries start at 1, which is
    also how the game numbers them."""
    if rom[TABLE_ROM:TABLE_ROM + 16] != TABLE_MAGIC:
        sys.exit("error: overlay table magic not found; wrong ROM?")
    entries = []
    index = 1
    while True:
        off = TABLE_ROM + index * 16
        addr, size, vstart, vend = struct.unpack(">4I", rom[off:off + 16])
        if size == END_MARK:
            break
        if addr >> 24 != 0xB0:
            sys.exit(f"error: entry {index} has unexpected address {addr:08X}")
        entries.append((index, addr & 0x0FFFFFFF, size, vstart, vend))
        index += 1
    return entries


def is_zlib(blob: bytes) -> bool:
    return len(blob) >= 2 and blob[0] & 0x0F == 8 and (blob[0] << 8 | blob[1]) % 31 == 0


def apply_patches(image: bytearray, patches: bytes) -> None:
    """Patch list: records of (u16 offset delta, u8 new byte, u8 zero)."""
    pos = 0
    for i in range(0, len(patches), 4):
        delta, value, pad = struct.unpack(">HBB", patches[i:i + 4])
        if pad != 0:
            sys.exit("error: unexpected patch record padding")
        pos += delta
        image[pos] = value


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("rom", nargs="?", default=ROOT / "rom/baserom.us.rev1.z64")
    ap.add_argument("out", nargs="?", default=ROOT / "build/baserom.us.rev1.expanded.z64")
    ap.add_argument("--map", help="write a TSV describing the appended segments")
    args = ap.parse_args()

    rom = Path(args.rom).read_bytes()
    if len(rom) != ROM_SIZE:
        sys.exit("error: ROM is not 64 MiB")

    entries = read_table(rom)
    code = {}      # index -> inflated bytes
    patch = {}     # index -> raw patch list
    for index, start, size, vstart, vend in entries:
        blob = rom[start:start + size]
        if size == 0:
            continue
        if is_zlib(blob):
            data = zlib.decompress(blob)
            if len(data) != vend - vstart:
                sys.exit(f"error: entry {index} inflated size mismatch")
            code[index] = data
        else:
            patch[index] = blob

    # A patch list belongs to the code entry with the same memory size, in
    # the same order. Verified here rather than assumed.
    vsize = {i: ve - vs for i, _, _, vs, ve in entries}
    vram = {i: vs for i, _, _, vs, _ in entries}
    patch_ids = sorted(patch)
    first_patch = patch_ids[0] if patch_ids else None
    pairs = {}
    if patch_ids:
        base = first_patch - len(patch_ids)
        for n, pid in enumerate(patch_ids):
            cid = base + n
            if cid not in code or vsize[cid] != vsize[pid]:
                sys.exit(f"error: cannot pair patch entry {pid}")
            pairs[pid] = cid

    out = bytearray(rom)
    rows = []

    def append(name: str, index: int, vstart: int, data: bytes) -> None:
        while len(out) % ALIGN:
            out.append(0)
        rows.append((name, index, len(out), len(data), vstart, vstart + len(data)))
        out.extend(data)

    order = [i for i in APPEND_FIRST if i in code]
    order += [i for i in sorted(code) if i not in APPEND_FIRST]
    for index in order:
        append("code", index, vram[index], code[index])
    for pid in patch_ids:
        image = bytearray(code[pairs[pid]])
        apply_patches(image, patch[pid])
        append(f"reloc_of_{pairs[pid]}", pid, vram[pid], bytes(image))
    while len(out) % ALIGN:
        out.append(0)

    out_path = Path(args.out)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_bytes(out)

    lines = ["kind\tindex\trom_start\tsize\tvram_start\tvram_end"]
    lines += [f"{k}\t{i}\t0x{r:X}\t0x{s:X}\t0x{a:08X}\t0x{b:08X}" for k, i, r, s, a, b in rows]
    if args.map:
        Path(args.map).write_text("\n".join(lines) + "\n")
    print(f"wrote {out_path} ({len(out):#x} bytes, {len(rows)} appended segments)")


if __name__ == "__main__":
    main()
