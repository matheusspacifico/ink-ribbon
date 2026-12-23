# Roadmap

Each phase ends with something observable. Do not start a phase before the
previous one's exit test passes.

## Phase 0 - Project setup (done)

- [x] Repository structure, documentation, legal boundaries
- [x] Environment check script, ROM verification
- [x] Install missing tools (`tools/check_env.sh` passes)
- [x] License: GPL-3.0 (required by linking N64ModernRuntime)
- [x] Build and run a libctru hello-world on the real Old 3DS via `3dslink`
      (`tools/hello3ds/`, run on an Old 3DS XL, December 2026)

## Phase 1 - Understand the ROM (done)

Answer, with evidence, in `docs/ROM_NOTES.md`:

- Where is the code? Boot segment, main segment, any overlays. Is any code
  compressed or loaded and relocated at run time? Is the TLB used?
- Which libultra version? (splat can identify libultra functions.)
- Which RSP microcodes are present: graphics, audio (MusyX?), FMV tasks.
- How are files located on the cartridge (file table format)?

Exit test: a `config/splat.yaml` that splits the ROM, and a rebuilt ROM from
the split that matches the original SHA-1.

Status: all four questions are answered in `docs/ROM_NOTES.md`.
`tools/build_split.sh` passes: every code segment is disassembled from its
inflated form, reassembled and relinked byte-exactly, and the rebuilt
cartridge region has the original SHA-1. One caveat: the compressed code
blobs are carried through as binary, because current zlib does not reproduce
17 of the 35 bit for bit. Recompressing from the rebuilt code is not needed
for Phase 2.

## Phase 2 - Recompile on the PC (current)

Get the game running on desktop first, with stock N64ModernRuntime and RT64,
where debugging is easy. This separates "the recompilation is wrong" from
"the 3DS port is wrong".

- [x] Build an ELF with symbols from the split; write
      `config/re2.us.rev1.toml`. All of boot, main and the 62 overlay
      sections recompile (`tools/recompile.sh`).
- [x] Map the game's overlays onto recompiler sections
      (`docs/RECOMP_DESIGN.md`) and hook its loader.
- [x] Headless desktop executable on stock N64ModernRuntime
      (`tools/build_pc.sh`): boots, starts every thread, renders the
      opening screens' display lists into a null renderer at 60 frames per
      second and reaches the intro movie in overlay 2.
- [x] The RSP side: MusyX audio and the five custom tasks are recompiled
      with RSPRecomp (`tools/recompile_rsp.sh`) and run in place of the
      console's RSP. The headless build plays the intro movie to its end
      and continues.
- [x] RT64 + SDL2: a window, input and audio output
      (`build/pc/ink-ribbon`). The opening screens, the intro movie and the
      title screen are drawn correctly. Only tested on a software Vulkan
      device (llvmpipe) so far; sound has been checked by sample values,
      not by ear.
- [x] Stub and patch until the title screen and a new game work. From a
      cold start with scripted input (`--press`, see TOOLCHAIN) the PC
      build goes through the opening screens, the intro movie, the title
      menus, the prologue, Leon's intro movie and into the first room,
      where the game runs until the player dies and returns to the title.

Exit test: reach the title screen and start a new game on PC.

Status: passes, with three things still to be checked by a person at the
machine, because this was driven by script and judged from screenshots on
a software Vulkan device (llvmpipe): that it looks and runs right on a
real GPU, and that a controller works. Played by hand since (keyboard,
llvmpipe): past the first room, movies skippable, inventory and controls
fine, no picture faults beyond a thin line at the bottom of the title
screen and a seam at the left edge of the first room. The sound crackled
at first; with the audio interrupt sent at the console's rate it was
checked by ear again: clean, right pitch and speed, no added delay.
Gameplay is slower than the menus on llvmpipe; not yet measured, and not
yet seen on a real GPU.

## Phase 3 - First boot on 3DS

- [x] Measure the recompiled code for ARM: 6 MiB, not a constraint.
- [x] Add rt64-3ds; replicate Tooie3D's build for this game
      (`tools/build_3ds.sh`; the `cia` target is left for Phase 5).
- [ ] ROM streaming from `sdmc:/3ds/ink-ribbon/`, checked by hash. Built;
      works on the console through the opening and the attract movies.
- [x] First run on the console with the null renderer: the game's threads
      start, the ROM streams, the audio task and movie tasks run. Gives the
      cost of the recompiled MusyX and movie microcode on the ARM11.
      Runs through the opening, two movies and what is between them; the
      costs are in ARCHITECTURE.md, "Measured on the Old 3DS".
- [ ] Movies at full speed: with recompiled microcode they ran at about a
      quarter of it. Their tasks now have native versions and take 5.4 ms
      per frame instead of 236. The recompiled MusyX was far too slow as
      well (ARCHITECTURE.md, "Measured on the Old 3DS"); it now has a native
      version, which takes 2 to 4 ms. Preemption has to be on. Movies run at
      about 11 frames a second of 15, with clean sound since ROM reads are
      done in the background. What is left is the CPU time of the MPEG
      decoder on core 1 and its own waits for the card. Later: 32-bit
      registers (RECOMP_DESIGN section 4) or a native decoder.
- [ ] rt64-3ds patches for this game (ARCHITECTURE.md, "What differs for this
      game"), each tried on the console:
  - [x] gather the four display lists of a frame and follow `G_LOAD_UCODE`:
        logo, menus and the demo's 3D models on black, steady and with clean
        sound (build `1525963`);
  - [x] draw `G_BG_COPY`: the whole title screen (build `837debd`);
  - [x] draw `G_BG_1CYC` with its palette: text screens (build `e3536f6`; the
        scrolling text is not seen on the console yet);
  - [ ] follow `G_MODIFYVTX` on a vertex's screen position, which rt64-3ds
        ignores: the game-over screen, black until then;
  - [ ] show movies: they send no display lists;
  - [ ] rooms: read the lists faster (35 ms per frame, needs well under 33);
  - [ ] rooms: the depth image, so that scenery hides characters.

Exit test: title screen on the real Old 3DS. **Passed** with build `837debd`.

## Phase 4 - Playable

Backgrounds, models, menus, audio, saves, controls mapped to 3DS buttons.

Exit test: play from the start to the police station on hardware.

## Phase 5 - Performance and polish

Stable frame rate on Old 3DS, FMV, bottom-screen use (map, inventory),
optional stereoscopic 3D, CIA packaging.

## Risks, most serious first

1. **No decompilation exists.** N64Recomp needs accurate function boundaries
   and relocation data. Wrong boundaries produce crashes that are slow to
   diagnose. Mitigation: matching splat build first (Phase 1 exit test).
2. **Runtime-loaded or compressed code.** Confirmed in Phase 1: all code
   outside the boot segment is zlib-compressed, 34 overlays share three RAM
   slots, and 28 of them are also loaded at a second address through byte
   patches. The recompiler needs the inflated images (the expanded ROM), one
   section per overlay per address, and the game's own loader hooked so it
   maps a recompiled section instead of inflating code.
3. **Custom RSP microcode** for FMV and audio. Confirmed: MusyX audio and
   five FMV tasks (MPEG video), two of which have no known HLE. Each needs
   recompiling or an HLE implementation, and FMV decode may be too slow on a
   268 MHz ARM11.
   Fallback: skip FMVs, or pre-transcode them from the user's ROM at install
   time on the PC.
4. **Background decoding cost.** Each room's background is decompressed on
   the CPU; this could cause long room transitions on Old 3DS.
5. **Memory.** 64-80 MB must hold recompiled code, 4-8 MB RDRAM, textures and
   the runtime. Recompiled code size is unknown until Phase 2.
6. **Renderer gaps.** Framebuffer effects and a non-F3DEX microcode, if
   present, need work in rt64-3ds.
