# ink-ribbon

A work-in-progress static recompilation of the Nintendo 64 version of
*Resident Evil 2* for the Nintendo 3DS family, with the original ("Old") 3DS
as the primary target.

**Status: ROM analysis (Phase 1). Nothing boots yet.** See [docs/ROADMAP.md](docs/ROADMAP.md).

## What this is

This is not an emulator. The game's MIPS code is translated ahead of time into
C with [N64: Recompiled](https://github.com/N64Recomp/N64Recomp), then compiled
natively for the 3DS's ARM11 CPU and linked against a runtime that replaces the
N64's operating system, graphics, audio and input hardware.

## What this is not

This repository contains **no game code, no game assets and no ROM**. You need
your own legally obtained dump of the game to build or run it. See
[docs/LEGAL.md](docs/LEGAL.md).

## Supported ROM

| Version | SHA-1 |
| --- | --- |
| Resident Evil 2 (USA, Rev 1) | `62ec19bead748c12d38f6c5a7ab0831edbd3d44b` |

## Getting started

```sh
git clone <this repo> && cd ink-ribbon
cp /path/to/your/dump.z64 rom/baserom.us.rev1.z64
tools/check_env.sh        # lists any missing tools
```

Tool installation is covered in [docs/TOOLCHAIN.md](docs/TOOLCHAIN.md).
There is no build yet.

## Documentation

- [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) - how the port is put together
- [docs/ROADMAP.md](docs/ROADMAP.md) - phases, and the risks that could stop it
- [docs/ROM_NOTES.md](docs/ROM_NOTES.md) - what has been learned about the ROM, with evidence
- [docs/TOOLCHAIN.md](docs/TOOLCHAIN.md) - required tools and how to install them
- [docs/LEGAL.md](docs/LEGAL.md) - what may and may not be committed
- [CLAUDE.md](CLAUDE.md) - instructions for AI coding agents working here

## Acknowledgements

Built on the work of the N64Recomp, N64ModernRuntime, rt64-3ds, devkitPro and
splat projects. Links are in [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

## License

The code in this repository is licensed under the [GNU GPL v3.0](LICENSE).
The license does not extend to the game, which you must supply yourself.

*Resident Evil* is a trademark of Capcom Co., Ltd. This project is not
affiliated with or endorsed by Capcom or Nintendo.
