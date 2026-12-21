# config/

Configuration that describes the ROM to the tools. These files are facts
about the binary (addresses, sizes, names we chose) and are committed.

Planned:

- `splat.yaml` - segment layout for splitting the ROM (Phase 1)
- `symbol_addrs.txt` - function and data names we assign (Phase 1)
- `re2.us.rev1.toml` - N64Recomp configuration: stubs, skips, patches (Phase 2)
