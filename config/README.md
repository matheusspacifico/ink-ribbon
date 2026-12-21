# config/

Configuration that describes the ROM to the tools. These files are facts
about the binary (addresses, sizes, names we chose) and are committed.

- `splat.yaml` - segment layout. It describes the expanded image written by
  `tools/decompress_rom.py`, not the cartridge. Run it through
  `tools/build_split.sh`, which also checks the result.
- `symbol_addrs.txt` - function and data names we assign

Planned:

- `re2.us.rev1.toml` - N64Recomp configuration: stubs, skips, patches (Phase 2)
