# Legal boundaries

This is a public project. The rule is simple: **the repository holds only
original work and facts about the ROM, never the ROM's contents.**

## Never commit

- ROM images in any format, patched or not.
- Recompiler output (`generated/`, `RecompiledFuncs/`). It is a mechanical
  translation of the game's code and is as copyrighted as the ROM.
- Disassembly (`asm/`) or decompiled game functions.
- Extracted assets: textures, backgrounds, models, audio, video, text, fonts.
- Built `.3dsx` / `.cia` / `.elf` files. They contain recompiled game code.
  For the same reason, **do not attach builds to GitHub releases** unless the
  build is a loader that takes the user's ROM at install or run time and
  contains no game code. Decide this before the first release.
- Screenshots or video are fine in moderation for documenting progress, but
  do not commit bulk captures of game content.

`.gitignore` enforces most of this. Do not use `git add -f` to get around it.

## Fine to commit

- Our own runtime, renderer, platform and tooling code.
- Recompiler configuration: function addresses, sizes, names we assign,
  section layouts, stub and patch lists. These are facts about the binary.
- Hashes and header fields identifying the supported ROM.
- Small patches expressed as our own source code that is compiled and applied
  over the recompiled output at build time.
- Documentation of file formats and engine behavior written in our own words.

## Third-party code

Record the license of anything vendored or submoduled in
`docs/ARCHITECTURE.md`. This project is GPL-3.0 because it links
N64ModernRuntime, which is GPL-3.0; the other dependencies (N64Recomp,
rt64-3ds, splat) are MIT and compatible. The mupen64plus RSP HLE sources are
GPL-2.0-or-later, which is also compatible, but note the origin of anything
adapted from them.

The GPL covers this project's own code only. It grants no rights to the game.

## Before every push

Run `git status` and `git diff --cached --stat`. If a file is large, binary,
or came out of a tool that read the ROM, it does not belong in the commit.
