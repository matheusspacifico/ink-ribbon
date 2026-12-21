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
`docs/ARCHITECTURE.md`. N64ModernRuntime is believed to be GPL-3.0 (verify
when it is added); if so, binaries linking it are GPL-3.0 and this project's
license must be compatible. The mupen64plus RSP HLE sources are GPL-2.0+ and
may be studied, but copy code from them only if the project license allows it.

## Before every push

Run `git status` and `git diff --cached --stat`. If a file is large, binary,
or came out of a tool that read the ROM, it does not belong in the commit.
