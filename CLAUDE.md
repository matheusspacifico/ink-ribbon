# ink-ribbon

Static recompilation of Resident Evil 2 (N64, USA Rev 1) for the Nintendo 3DS.
Primary target is the **Old 3DS** (ARM11 268 MHz, 64-80 MB). Public repository.

Read before working: `docs/ARCHITECTURE.md` (stack and hardware limits),
`docs/RECOMP_DESIGN.md` (how overlays, RSP tasks and libultra map onto the
recompiler and runtime),
`docs/ROADMAP.md` (current phase and exit tests), `docs/LEGAL.md`.

## Hard rules

1. **Never commit copyrighted material**: the ROM, recompiler output
   (`generated/`), disassembly (`asm/`), extracted assets, or built
   `.3dsx`/`.cia`/`.elf` files. Never `git add -f` an ignored file. Never
   paste more than a few instructions of disassembly or any game asset into
   committed docs, commit messages, issues or PRs.
2. Before any commit, run `git status --short` and confirm nothing derived
   from the ROM is staged. Stage files by name, not `git add -A`.
3. Never send ROM contents to an external service.
4. The ROM in `rom/` is read-only input. Do not modify, rename or delete it.

## Commands

```sh
tools/check_env.sh     # which tools are installed / missing
tools/verify_rom.sh    # check the ROM hash
tools/build_split.sh   # expand ROM, splat split, reassemble, compare (Phase 1 test)
tools/build_split.sh --no-split   # reassemble the existing asm/ only
tools/build_host_tools.sh   # build N64Recomp + RSPRecomp into build/N64Recomp/
                            # (from a copy of the submodule with patches/N64Recomp/ applied)
tools/find_jtbl_funcs.py    # refresh config/symbol_addrs_jtbl.txt from build/re2.elf
tools/recompile.sh          # N64Recomp: build/re2.elf -> generated/funcs/ (ignored)
tools/recompile_rsp.sh      # RSPRecomp: config/rsp/*.toml -> generated/rsp/ (ignored)
tools/find_missed_funcs.py  # must report 0; lists functions the split merged
tools/find_spin_loops.py    # must report 0; busy-wait loops without a hook
tools/build_pc.sh           # desktop build -> build/pc/ink-ribbon-headless and build/pc/ink-ribbon
tools/build_pc.sh --headless-only   # skip RT64; needs no SDL2 or Vulkan
build/pc/ink-ribbon-headless rom/baserom.us.rev1.z64 --seconds 10 [--mem 8] [--verbose] [--trace-sched]
build/pc/ink-ribbon rom/baserom.us.rev1.z64 [--seconds N] [--mem 8] [--verbose]   # window (RT64 + SDL2)
RE2_LIST_CHECK=1 build/pc-3dsrt/ink-ribbon-headless ...   # the 3DS renderer's interpreter on
                            # every display list; must end with "[lists] ok" (src/main/list_tools.hpp)
tools/dl_replay.sh OUT.ppm LIST...   # draw a frame captured with RE2_CAPTURE
tools/build_3ds.sh          # 3DS build -> build/3ds/ink-ribbon.3dsx (patched runtime in build/3ds/src/)
tools/build_pc.sh --3ds-runtime   # headless PC build on the 3DS's patched runtime -> build/pc-3dsrt/
                            # its --stream reads the ROM from the file on demand, as the 3DS does
tools/build_pc.sh --3ds-preempt   # the same with preemption at every event -> build/pc-3dspre/
RE2_RSP_CHECK=1 build/pc/ink-ribbon-headless ...   # native RSP tasks against the microcode;
                            # must end with "[check] ok: 0 differences"
# both take --press "45:down,47:a,..." (scripted controller input; syntax in src/main/host.hpp)
tools/measure_arm_size.sh [O2-gpr64 ...]   # size of generated/ compiled for ARM
tools/console.py send       # send the build to the 3DS and start it (user: Homebrew Launcher, Y)
tools/console.py fetch      # logs -> logs/<build id>/; must end with "ok:" (user: ftpd open)
tools/console.py show | set | unset   # settings.ini, NULLGFX.TXT, RECOMPRSP.TXT on the card (ftpd)
tools/hello3ds/build.sh   # 3DS smoke test -> build/hello3ds/hello3ds.3dsx
```

`build_split.sh` must end with two `ok:` lines after any change to
`config/splat.yaml`, `config/symbol_addrs*.txt` or `tools/decompress_rom.py`;
then rerun `tools/recompile.sh` and `tools/recompile_rsp.sh`, which must
each end with one `ok:` line.
splat reads the *expanded* image (`build/*.expanded.z64`: cartridge plus
inflated code at ROM 0x4000000+), not the cartridge; see `docs/ROM_NOTES.md`.
The headless executable has no video, audio or input: it runs the
recompiled game on the stock runtime and prints what the game does. The
windowed one adds RT64 and SDL2 (keys are listed at the top of
`src/main/main_window.cpp`). When either
stops (crash or `--seconds` limit) it prints the most recent recompiled
functions and the host stack of every game thread: a thread shown inside
`osRecvMesg` is blocked, one shown inside recompiled code is spinning. It defaults
to reporting 4 MiB of RDRAM, the configuration the Old 3DS will use.

## How to work in this repo

- **Follow the phases.** Do not write 3DS code for something that has not been
  proven on the desktop runtime first (see ROADMAP Phase 2).
- **Evidence over memory.** Knowledge of this game's internals is thin and
  unreliable. Claims about the ROM must come from inspecting it (splat output,
  hexdumps, disassembly). In docs, mark anything unconfirmed with
  **(verify)** and remove the marker once checked.
- **Check upstream before inventing.** N64Recomp, N64ModernRuntime and
  rt64-3ds move fast and their READMEs lag. Read the actual source and the
  Tooie3D port for how something is done before designing our own.
- **Record findings** about the ROM in `docs/ROM_NOTES.md`: addresses, formats
  and behavior in our own words, with how each was determined.
- **Old 3DS is the judge.** Emulator results do not count for performance or
  GPU correctness. Ask the user to test on hardware and say exactly what to
  look for. Avoid heap allocation and 64-bit math in per-frame paths; no NEON.
- **Console runs** go through `tools/console.py` (docs/TOOLCHAIN.md, "Sending
  builds and fetching logs"). Start it in the background with `--wait`, then
  tell the user which buttons to press. The 3DS's address is in `.3ds.local`
  (ignored): never commit it. Never write to the ROM or saves on the card.
- Game-specific fixes go in our patch/hook code, not as edits to generated
  output or to submodules. Submodule changes are kept as patch files.
- Addresses are written as `0x80XXXXXX` (virtual) or `ROM 0xXXXXXX`; always
  say which.

## Layout

`config/` recomp and splat configuration (`config/rsp/` one RSPRecomp
config per microcode) · `patches/` patch files for submodules, applied to
build-time copies · `docs/` documentation ·
`rom/` user ROM (ignored) · `tools/` scripts · `platform/3ds/` 3DS entry
point and CMake file (`log.c` there is only used by `tools/hello3ds`) · `logs/` console logs, one directory
per build id (ignored; filled by `tools/console.py fetch`) ·
`lib/` submodules (N64Recomp, N64ModernRuntime, rt64, rt64-3ds; never edited in place) ·
`src/` host code: `main/` entry points (`host.cpp` is shared by both),
`pc/` RT64 renderer glue, `game/` hooks and libultra
replacements, `include/` headers (`re2_host.h` and `trace.h` are compiled
into the generated code, `re2_rsp.h` into the generated microcode). Ignored outputs: `generated/`, `asm/`, `assets/`, `build/`.

## Conventions

- C11 / C++20 for host code, 4-space indent. Bash scripts use
  `set -euo pipefail`. Python 3.12, standard library where possible.
- Commit messages: imperative subject, under 72 characters, with a body
  explaining why when it is not obvious.
