# Architecture

Items marked **(verify)** are beliefs that have not yet been confirmed against
the ROM or the upstream source. Confirm them before building on them, then
remove the marker.

## Pipeline

```
rom/baserom.us.rev1.z64
   │  splat (config/splat.yaml)            -> asm/        disassembly, ignored
   │  mips binutils + linker script        -> build/re2.elf   symbols for recomp
   │  N64Recomp (config/re2.us.rev1.toml)  -> generated/  C, ignored
   ▼
generated/*.c  +  src/ (our host code and patches)
   │  devkitARM (arm-none-eabi-gcc)
   ▼
N64ModernRuntime (librecomp + ultramodern, with 3DS patches)
rt64-3ds (rt64_3ds renderer on citro3d, recomp_3ds platform layer)
   ▼
ink-ribbon.3dsx / ink-ribbon.cia      ROM data streamed from SD at run time
```

## Components

| Component | Role | Source | License |
| --- | --- | --- | --- |
| splat | Split ROM into code/data segments, find function boundaries | <https://github.com/ethteck/splat> | MIT (verify) |
| N64Recomp | MIPS -> C static recompiler; also recompiles RSP microcode | <https://github.com/N64Recomp/N64Recomp> | verify |
| N64ModernRuntime | libultra reimplementation, threads, memory, recomp glue | <https://github.com/N64Recomp/N64ModernRuntime> | GPL-3.0 (verify) |
| rt64-3ds | citro3d display-list renderer (F3DEX/F3DEX2), 3DS entry point, audio, input, ROM streaming, patch series for the two projects above | <https://github.com/oneup03/rt64-3ds> | MIT |
| libctru / citro3d | 3DS system and GPU libraries | devkitPro | zlib |

Reference port using this exact stack: Tooie3D
(<https://github.com/oneup03/tooie3d>), which reports 15-25 fps for
Banjo-Tooie on Old 3DS. Read its `BUILDING.md` and `platform/3ds` makefile
before designing ours.

## Target hardware: Old 3DS

- CPU: ARM11 MPCore, 268 MHz, ARMv6K, VFPv2, no NEON. 32-bit: N64Recomp's
  64-bit register context costs real time here.
- Memory: 64 MB for a `.3dsx` under the Homebrew Launcher; an installed CIA
  can request about 80 MB. The ROM is 64 MiB, so **it can never be loaded
  whole**; cartridge reads must be served from a file on SD.
- GPU: PICA200. Vertex shaders (picasso), no fragment shaders; pixel work is
  a fixed chain of 6 TEV combiner stages. N64 combiner modes must be mapped
  onto that. Top screen 400x240.
- N64 RDRAM is 4 MB, or 8 MB with the Expansion Pak, which the game uses
  optionally **(verify)**. Start with 4 MB behavior if it saves memory.

New 3DS (804 MHz, more memory) should work as a side effect but every
performance and memory decision is judged on the Old 3DS.

## What is known about the game

- Header: `NREE`, Rev 1, entry point `0x80000480`, 64 MiB cartridge.
- No public decompilation was found (searched December 2026). All symbol
  information has to be produced by this project.
- Port by Angel Studios. Pre-rendered backgrounds with low-polygon 3D
  characters, which should make the 3D load light compared with Banjo-Tooie.
- Audio uses Factor 5's MusyX with its own RSP audio microcode **(verify)**.
  mupen64plus-rsp-hle has a MusyX HLE (`musyx.c`) to study.
- FMV uses a custom codec decoded partly by custom RSP tasks **(verify)**.
  mupen64plus-rsp-hle has `re2.c` for these tasks.
- Graphics microcode: unknown. rt64-3ds handles F3DEX/F3DEX2; anything else
  means renderer work.
- Whether code is compressed, uses overlays, or relies on TLB mapping:
  unknown. This is the first thing Phase 1 must answer.

## Repository layout

```
config/     recompiler and splat configuration, symbol lists (facts, committed)
docs/       project documentation
rom/        user-supplied ROM (ignored)
tools/      helper scripts
src/        (planned) our host code: entry point, game-specific hooks, patches
platform/   (planned) 3DS build files, icon, banner, .rsf
lib/        (planned) git submodules: N64Recomp, N64ModernRuntime, rt64-3ds
generated/  (ignored) recompiler output
asm/        (ignored) disassembly
build/      (ignored) build products
```

Planned directories are created when their first real file is.
