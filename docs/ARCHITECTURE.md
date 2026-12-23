# Architecture

Items marked **(verify)** are beliefs that have not yet been confirmed against
the ROM or the upstream source. Confirm them before building on them, then
remove the marker.

## Pipeline

```
rom/baserom.us.rev1.z64
   │  tools/decompress_rom.py              -> build/*.expanded.z64 (inflated code appended)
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
| splat | Split ROM into code/data segments, find function boundaries | <https://github.com/ethteck/splat> | MIT |
| N64Recomp | MIPS -> C static recompiler; also recompiles RSP microcode | <https://github.com/N64Recomp/N64Recomp> | MIT |
| N64ModernRuntime | libultra reimplementation, threads, memory, recomp glue | <https://github.com/N64Recomp/N64ModernRuntime> | GPL-3.0 |
| rt64-3ds | citro3d display-list renderer (F3DEX/F3DEX2), 3DS entry point, audio, input, ROM streaming, patch series for the two projects above | <https://github.com/oneup03/rt64-3ds> | MIT |
| libctru / citro3d | 3DS system and GPU libraries | devkitPro | zlib |
| OpenDSP | DSP firmware and library, so no firmware dump is needed; submodule of rt64-3ds | <https://github.com/Cellenseres/OpenDSP> | BSD-2-Clause |
| GamepadMotionHelpers | Motion sensor math; submodule of rt64-3ds | <https://github.com/JibbSmart/GamepadMotionHelpers> | MIT |

Reference port using this exact stack: Tooie3D
(<https://github.com/oneup03/tooie3d>), which reports 15-25 fps for
Banjo-Tooie on Old 3DS. Read its `BUILDING.md` and `platform/3ds` makefile
before designing ours.

## Target hardware: Old 3DS

- CPU: ARM11 MPCore, 268 MHz, ARMv6K, VFPv2, no NEON. 32-bit: N64Recomp's
  64-bit register context costs real time here.
- Memory: 64 MB for a `.3dsx` under the Homebrew Launcher; an installed CIA
  can request 80 MB (rt64-3ds's `cia/template.rsf` and porting guide: 80 is
  the most the HOME Menu can start a title in; at 96 it crashes). Measured
  with `tools/hello3ds` on an Old 3DS XL: the application region is
  65536 KiB, and libctru's default startup splits all of it into a 32616 KiB
  heap and a 32768 KiB linear heap (the linear heap is what GPU textures and
  command buffers need). That split is a libctru default the program can
  override. The ROM is 64 MiB, so **it can never be loaded whole**;
  cartridge reads must be served from a file on SD.
- Recompiled code size, measured with `tools/measure_arm_size.sh`
  (devkitARM 16.1, object code and read-only data before linking, KiB):

  | Build | Resident | Overlays | Slot B copies | RSP microcode | Total |
  | --- | --- | --- | --- | --- | --- |
  | `-O2` | 2299 | 2025 | 1736 | 79 | 6139 |
  | `-Os` | 2178 | 1925 | 1653 | 49 | 5805 |
  | `-O2`, 32-bit registers | 1722 | 1505 | 1290 | 79 | 4596 |
  | same, with preemption checks | 1777 | 1553 | 1332 | 79 | 4741 |

  The function table adds 42 KiB. So the whole game is about 6 MiB, under
  a tenth of the 64 MiB a `.3dsx` gets, and code size does not constrain
  the port. `-Os` saves 5%; keeping N64 registers in 32 bits (rt64-3ds's
  `RECOMP_GPR32`) saves 25% and is the option that matters, for speed as
  much as size. "Resident" is boot, main and overlay 3.
- GPU: PICA200. Vertex shaders (picasso), no fragment shaders; pixel work is
  a fixed chain of 6 TEV combiner stages. N64 combiner modes must be mapped
  onto that. Top screen 400x240.
- N64 RDRAM is 4 MB, or 8 MB with the Expansion Pak, which the game uses
  for a 640x480 mode (ROM_NOTES). The 3DS runs the 4 MB configuration.

New 3DS (804 MHz, more memory) should work as a side effect but every
performance and memory decision is judged on the Old 3DS.

## The 3DS port: what we take from Tooie3D and what differs

Read from the source of Tooie3D (`8c29617`) and rt64-3ds (`e4bd9a2`), both
December 2026. Most of Tooie3D's 3DS side is rt64-3ds: the game supplies a
filled-in `recomp3ds::GameDesc` and calls `recomp3ds::run`.

### Taken as it is

| Piece | How it works upstream | Here |
| --- | --- | --- |
| Entry point | `recomp3ds::run(GameDesc)` sets up heaps, log, audio, input, settings menu, ROM and threads, then calls `recomp::start` | `platform/3ds/main_3ds.cpp` fills a `GameDesc` |
| Build | `cmake/devkitARM-3ds.cmake`, `add_3dsx`, `add_cia` | the same files, from `lib/rt64-3ds` |
| Build stages | `nmr-patch`, `host-tools`, `codegen`, `3dsx`, `cia` make targets | `nmr-patch` becomes a step of `tools/build_3ds.sh`; the next two already exist as `build_host_tools.sh` and `recompile*.sh` |
| Log | `log.cpp` writes `<sd dir>/log.txt` from a thread of its own | same path as our logger: `sdmc:/3ds/ink-ribbon/log.txt` |
| Memory split | `__system_allocateHeaps` is replaced: 16 MiB of linear heap when the process has less than 96 MiB, the rest is ordinary heap | same |
| Threads | nmr 0006 routes every runtime thread through `HostThread`, and the platform gives each kind a stack, priority and core. On an Old 3DS the game runs on core 1 (up to 85% of it, asked of `pm:app`) and renderer and RSP tasks on core 0 | same to begin with; `two_cores_game_on_core0` swaps them and has to be measured |

**ROM streaming.** nmr 0014 adds `recomp::RomStream { open, read }`; with
one set, `do_rom_read` and `do_rom_pio` read through it and the ROM is
never loaded. `rom_stream.cpp` implements it as a cache of 128 KiB blocks
(2 MiB by default, least recently used replaced) over one unbuffered
`FILE*`, with a thread that reads one block ahead; its authors measured
about 10 ms per card read whatever the size. The stored ROM is hashed in
64 KiB pieces at start. For this game the default cache is right: from a
cold start into the first room (95 s, `--stream` on the PC, which simulates
the cache) the game reads 4.2 MiB in 6605 reads and would wait for the card
97 times, at most 30 times in one second, when the room loads. On
the Old 3DS XL a read costs more than that: 148 reads made the game wait
5.1 s in all, about 35 ms each and 170 ms at worst, so expect some 3 s for
the 97. 8 MiB of cache
would save 13 of the 97, and 32 KiB blocks would cost 50 more.
The runtime did each DMA inside `osPiStartDma`, on the game thread that
asked, so all game threads stood still while the card was read ("Measured on
the Old 3DS", below). Neither upstream nor Tooie3D has a solution (both
checked in December 2026). `patches/N64ModernRuntime-3ds/0003-*` gives the DMAs
a host thread, which posts the message when the data is in RDRAM. DMAs for one
message queue stay in order; among different queues the shortest goes first,
checked every 16 KiB, so MusyX's samples do not wait for a whole file. A DMA
of up to 16 KiB that is in the cache is still copied at once.
`patches/rt64-3ds/0002-*` lets the stream say whether it is, and puts the
thread on the core that does not run the game. The game's side of it is in
RECOMP_DESIGN section 6, "Cartridge reads".
`rom_find.cpp` first looks for the ROM under other
names and byte orders and, by hash, moves or converts it into place.

**Preemption.** The runtime switches game threads only inside message calls
or the idle thread. nmr 0025 raises a flag whenever a host thread queues an
event (retrace, task completion, timer); the recompiler's `trace_mode` puts
`TRACE_ENTRY()` at the start of every function, and on the 3DS that macro
tests the flag and calls `ultramodern_preempt`, which delivers the event
and switches if a higher-priority thread woke. nmr 0039 keeps a copy of the
flag 32 bytes below RDRAM so that the test is one load from a register the
function already has. nmr 0041 lets the platform hold the flag down: each
preemption costs about 0.4 ms on an Old 3DS, so by default it only allows
them while queued audio is short, and on an Old 3DS not at all.
nmr 0041 also keeps a thread that called `osSetIntMask(OS_IM_NONE)` from
being preempted, but `__osDisableInt` did nothing, and this game guards its
scheduler, threads and MusyX with it in 30 places. The first console run with
preemption on had no sound at all, and the PC build with preemption
(`tools/build_pc.sh --3ds-preempt`) neither played the intro nor made a
sound in 4 runs out of 4. `patches/N64ModernRuntime-3ds/0002-*` makes
`__osDisableInt` and `__osRestoreInt` mask preemption too: with it the intro
plays complete and with sound, 4 out of 4.

### The runtime patch series

rt64-3ds does not work with a stock N64ModernRuntime: its platform layer
calls functions that its own patches add. The series is 8 patches to
N64Recomp and 50 to N64ModernRuntime, the latter +2062/-213 lines on a
runtime of about 17,000. Roughly:

- needed to compile or run on the 3DS at all: 0001-0015, 0018, 0031, 0036,
  0040, 0045;
- runtime bugs and missing behaviour that also exist on the PC: 0021, 0022,
  0024, 0029, 0042-0044, 0046, 0048, 0050. 0042-0044 fix the same thread
  queue problems as our `re2_os*` functions;
- performance and measurement: 0023, 0025-0028, 0030, 0039, 0041, 0047,
  0049;
- mods, which we do not use but the later patches build on: 0016, 0017,
  0019, 0020, 0032-0035, 0037, 0038.

**Decided by the project owner:** the series is used as it is, straight from
the submodule. No fork, and the PC builds keep the stock runtime. We add three
patches on top (`patches/N64ModernRuntime-3ds/`): the series let a display
list's two completion events reach the game in the wrong order, which stops
this game (RECOMP_DESIGN section 7), preempted threads inside
`__osDisableInt`, and read the ROM on the game's threads (both above).

Tooie3D applies it with `git am` inside the submodule's checkout. We do not
touch submodules, so the build exports the pinned commit into
`build/3ds/src/` and applies the series there. On our pins (N64ModernRuntime
`e4342ae`, one commit past Tooie3D's) everything applies except N64Recomp 0008, a
change to `--dump-context` in the host tool, which the 3DS build does not
need. The whole executable is 7.9 MiB of code and read-only data. The
export must have LF line endings: on the reference machine
`core.autocrlf=true` gives the submodules' working copies CRLF.

### What differs for this game

1. **One frame is four display lists**: three that start in S2DEX2, then one
   in F3DEX2.Rej, which the buffer swap follows (ROM_NOTES, "Graphics").
   rt64-3ds treats each list as a whole frame: `send_dl` clears its record,
   draws and presents, and `update_screen` does nothing.
   `patches/rt64-3ds/0003-*` gathers the lists: the F3DEX2.Rej one draws and
   presents (`RenderDesc::ends_frame`), the others return at once. If the VI
   shows a buffer without it, `update_screen` presents what is there and logs
   it. The frame's size comes from the colour image, because the VI's width
   changes a frame or two late, and the picture is clipped to it: the wide
   screen's margins showed what the game parks beside its frame. It is shown
   at 4:3, so the title is 1:1.
2. **S2DEX2 is not implemented** in rt64-3ds, its forks or Tooie3D: the
   interpreter has no `G_BG_*` or `G_OBJ_*` command and ignored `G_LOAD_UCODE`,
   while this game switches microcode inside a list every frame. Three S2DEX2
   commands are enough for everything seen so far. Patch 0003 follows the
   microcode, by the name in its data segment. Patch 0004 draws `G_BG_COPY`:
   the copy waits for the `G_SETCIMG` that gives its real width and becomes one
   opaque rectangle over the frame, filtered when the frame is not shown 1:1.
   A copy into the depth buffer is left out, because the PICA200 cannot write
   depth from a texture. Patch 0005 draws `G_BG_1CYC` with the palette from
   `G_OBJ_LOADTXTR`, in the one form this game uses: 8-bit, not scaled.
3. **Pictures and depth made by the CPU.** Backgrounds, movie frames and a
   room's depth image are built in RDRAM and copied with `G_BG_COPY` every
   frame. The picture is a texture, 512x256 when padded, that is made again
   when it changes. The texture cache's own checks look at 16 words per frame
   and at an eighth of the rows every fourth frame, so a dark picture could
   stay stale for a second. For pictures patch 0004 compares every fourth row in
   every frame, all of them within four frames, and keeps only the newest.
   The depth image is harder: it has to be converted on the CPU and copied into
   the depth buffer. The title screen does not need it. In rooms it changes only
   with the picture, that is with the camera angle **(verify)**, so the
   conversion need not be per frame, but the copy into VRAM is.
4. **ROM.** 64 MiB, so always streamed (`RomPlace::Stream`), also on a New
   3DS for now. Tooie3D holds its 32 MiB in memory when it can.
5. **RDRAM model.** The game gets 4 MiB. Tooie3D models 12 MiB (8 for the
   game, then patches and heap). Ours needs 4 for the game plus the
   runtime's heap above it, which holds one task structure: 8 MiB
   (`RT64_3DS_MEM_SIZE_MB=8`, `RT64_3DS_HEAP_START=0x80400000`).
6. **Audio.** MusyX, not Nintendo's audio library, so neither the CPU
   interpreters (`audio_hle`) nor the DSP synthesizer apply; our native
   version of its microcode runs on the CPU (RECOMP_DESIGN section 5). The AI event stays paced
   by `src/game/audio.cpp`, with the platform's queue as the consumer and
   `audio_margin_frames = 0`. `audio_async` stays off: it reports tasks
   complete before they have run.
7. **Movie tasks must not look like audio.** On the PC our copies of the
   movie tasks have type 2. The 3DS platform replaces every type 2 task
   with nothing when the settings menu's Audio row is Off, which would
   silently drop movie frames. They become type 3 (`M_VIDTASK`), which the
   runtime routes the same way.
8. **Start-up order.** `recomp3ds::run` starts the game before the runtime,
   so the wait for two retraces that the PC host does
   (RECOMP_DESIGN section 6) moves into the game's `on_init_callback`.
9. **No recompiled patches**, so no `register_patches`, and no
   `RECOMP_GPR32` in the first build (RECOMP_DESIGN section 4).
10. **Preemption** is optional for us: the ten known busy-wait loops have
    hooks. The first build carries the checks, so that it can be switched
    on from the settings menu and measured.
11. **`3dslink`.** Started that way, the platform leaves its output to
    3dslink's network console, creates an empty `log.txt`, and then turns
    the wireless off. `main_3ds.cpp` clears `__3dslink_host` first, so the
    log always goes to the card.

### Measured on the Old 3DS

One run of 320 s on an Old 3DS XL, null renderer, build `a8dddc1`; the game
on core 1, RSP tasks on core 0. Times are by the clock.

| | Average | Longest |
| --- | --- | --- |
| MusyX task (30 a second needed) | 5.7 ms | 18.7 ms |
| "decode video frame" (one per movie frame) | 121.5 ms | 126.9 ms |
| "fill double buffer" (one per movie frame) | 114.9 ms | 115.5 ms |
| "resize" (six per picture) | 120.6 ms | 125.5 ms |

- A movie frame has 4 retraces, 67 ms. Its two tasks take 236 ms, so the
  intro lasts about 90 s instead of 21.
- The RSP tasks share one thread, so during a movie MusyX gets 9 or 10 runs
  a second instead of 30 and the sound has gaps.
- The game's own part of a movie, MPEG decoding included, is not the
  problem: the main thread uses about 18% of its core at that speed, some
  60 ms per frame, and the core is idle 74% of the time.
- "Decode video frame" handles 240x120 pixels: about 1100 CPU cycles per
  pixel, nearly all of it emulating the RSP's vector unit one lane at a
  time.
- Hashing the ROM takes about 45 s of the 47 s before the game starts.

With native versions of the three image tasks (RECOMP_DESIGN section 5;
same console and renderer, build `a0e3945`):

| | Average | Longest |
| --- | --- | --- |
| "decode video frame" | 3.3 ms | 3.5 ms |
| "fill double buffer" | 2.1 ms | 2.3 ms |
| "resize" | 7.4 to 11 ms | 15.1 ms |
| MusyX, nothing playing | 5.3 ms | 8.4 ms |
| MusyX, during the intro's sound | 133 ms | 266 ms |

- The hashes of the tasks' output in the log are the PC's.
- The intro now takes 44 s instead of 90 (18 on the PC, from the fourth
  decode to the 256th). Before its sound starts it runs at 75% of full
  speed, after that at a third.
- **MusyX is the limit now.** The 5 ms measured first were silence. Its time
  grows with the voices playing: counted on the PC, the intro has 10 to 20
  and the first room about 25. That is about 2.3 ms per voice and block of
  192 samples, or 3250 cycles per sample, so the intro needs four times and
  the first room some seven times what core 0 has. No scheduling change can
  help; the microcode has to become native code as well.
- **Preemption is the likely reason for the rest (verify).** In the part of
  the intro without sound MusyX takes 5 ms and core 1 is idle 40% of the
  time, but the audio output still runs dry about 8 times a second and
  frames take 88 ms instead of 67. The main thread decodes MPEG for some 50
  ms without entering the runtime, and preemption is off, so neither the
  audio thread nor the scheduler, which steps the movie, can run meanwhile.
  Tried with build `1e1c99e`, below.

With preemption on (`audio_mode=2`, `dbg_preempt_audio_ms=1000`; same console
and renderer, build `1e1c99e`, 384 s without input: three movies and, before
the third, some 25 s with a room overlay; `4c419c8` ran 205 s with the same
results):

- There is sound, crackling during the intro. `73b307a`, without the
  `__osDisableInt` patch, was silent with these settings.
- The game created threads 4 and 5 again ten times and the number of host
  threads stayed at 28 of 32. Without the fix it would have needed 38.
- HOME and X return to the Homebrew Launcher without a crash (seen with
  `4c419c8`).
- In the part of the intro without sound the audio output now hardly ever
  runs dry. The main thread takes 65 to 90% of core 1 there.
- With sound, MusyX takes 104 to 178 ms per task and gets 5 to 8 runs a
  second instead of 30; the movie shows 4 to 7 frames a second instead of 15.
  Outside the movies it takes 3 to 17 ms and keeps its 30 runs, 12 to 17 of
  them with the room overlay. The first room of a new game is not measured.

With MusyX native as well (build `a1c7abf`, same console and settings, 420 s
without input: four movies, the last one cut short, and the room overlay):

| | `1e1c99e` | `a1c7abf` |
| --- | --- | --- |
| MusyX task, movies with sound | 104 to 178 ms | 2 to 4 ms, longest 9.8 |
| MusyX task, room overlay | 12 to 17 ms | about 2 ms |
| MusyX tasks a second in movies (30 needed) | 5 to 8 | 28 to 29 |
| Intro, frames 64 to 256 (with sound) | 5.1 a second | 10.9 a second |
| Intro, frames 4 to 64 (without) | 9.5 a second | 10.3 a second |
| Underruns, frames 64 to 256 | 42 | 34 |

- MusyX takes under 10% of core 0 in a movie. None of its runs was left to the
  microcode. Of 252 logged blocks with voices, 66 have an input the PC
  reference also has; all 66 have the same output.
- By ear (project owner): the zombies and gunshots of the room overlay are
  clean, movies crackle a little. Leaving with HOME and X works.
- Underruns are not a measure of the improvement: the game hands over a
  buffer on every audio interrupt, mixed or not, so a late MusyX repeats old
  sound instead of running dry.
- **The crackling that is left comes from reading the ROM**, not from a lack
  of CPU time. In the 134 seconds with a busy main thread, the 65 in which
  no read made the game wait 40 ms or more had no underrun at all; of the 52 with
  a wait of 60 ms or more, 51 had some. `do_dma` in the runtime reads the
  card inside the game thread that asked, and only one game thread runs at a
  time, so the MusyX thread stands still too, for up to 136 ms, with about
  50 ms of sound queued. On the N64 a cartridge DMA runs beside the CPU.
  Loading a scene has the same problem (13 underruns a second).
- **Another part was our own report.** Two seconds just before a movie had 8
  and 10 underruns without any ROM read. In both the game creates threads 4 and
  5 again, and for each new thread `status_3ds.cpp` opened, wrote and closed
  `status.txt` on the game's thread: 0.19 to 0.26 s by the file's own times.
  All nine seconds with such a thread miss that kind of time, and seven of them
  have underruns (4 to 10). These lines are now written by the reporting
  thread.
- **Movies are now limited by core 1**: 10.8 frames a second instead of 15.
  The main thread, which decodes the MPEG, takes 66% of it, thread 3 10%, and
  9% is idle; waiting for the card takes 100 to 140 ms of most seconds.

With ROM reads in the background and `status.txt` written by its own thread
(build `cf59fc4`, same console and settings, 434 s without input, null
renderer):

| | `a1c7abf` | `cf59fc4` |
| --- | --- | --- |
| Underruns in the whole run | 414, in 79 seconds | 3, all in the first second |
| Busy seconds with a card wait of 60 ms or more | 47, 46 with underruns | 51, none with underruns |
| Seconds that create thread 4 or 5 again | 9, with 51 underruns | 9, none |
| MusyX tasks a second in movies (30 needed) | 28.4 | 29.5 |
| Events dropped because a game queue was full | 941 | 3 |
| Longest card wait | 136 ms | 184 ms |
| Movie frames a second, all movies | 10.7 | 10.6 |
| Intro, frames 64 to 256 | 10.9 a second | 11.2 a second |
| Main thread / idle, share of core 1 in movies | 68% / 9% | 65% / 13% |

- **The sound is right.** By ear (project owner) nothing crackles any more: not
  the movies, nor the zombies and gunshots of the room overlay. Leaving
  with HOME and X works. The first room of a new game is still not measured.
- The card is no faster, it is only no longer waited for by everyone.
- All logged image tasks have the PC's hashes, and so do the 62 of 254 logged
  voice blocks whose input the PC reference has too.
- 29 of 32 host threads are in use.
- Movies are as slow as before: the main thread still waits for its own data
  and still needs most of core 1 to decode it.

**The first run with the real renderer** (build `1525963`, same settings, 207 s
with Down and Up pressed once on the title). S2DEX2's pictures are not drawn
yet, so the background is black:

| | Title | Demo, with 3D models |
| --- | --- | --- |
| Draws, vertices per frame | 23, 138 | 25 to 27, up to 1848 |
| Reading, per list (four a frame) | 0.3 to 0.4 ms | up to 2.7 ms |
| Replay for the GPU, per list | 0.5 ms | up to 1.2 ms |
| GPU | 7.5 ms | 7.3 to 7.8 ms |
| Frames a second | 60 | 30, the game's own rate |

- A screenshot of the title taken on the console is the PC's reference picture:
  no channel differs by more than 26 of 255, and 333 of 96000 pixels by more
  than 8. By eye (project owner) it is steady, reacts to the buttons at once,
  and Leon walks about in the demo.
- MusyX keeps its 30 runs a second and by ear nothing crackles. The audio ran
  dry 9 times in the first two seconds and 4 times when the second movie
  started, against 3 in all before. Nobody heard it; look at it again if that
  number grows.
- Core 0 has room to spare, so there is no reason yet to swap the cores
  (`two_cores_game_on_core0`). Rooms with everything drawn will tell.
- Left once the renderer is up: 8668 KiB of linear heap, and 3.6 MiB of VRAM on
  the title. No textures were refused.
- During movies the screen keeps the last frame: they send no display lists.

**With the background pictures** (build `837debd`, same settings, 212 s: title,
demo, second movie, title):

- The title screen is complete. A screenshot from the console against the PC's
  reference picture: no channel differs by more than 40 of 255, and 410 of
  96000 pixels by more than 8.
- Making a picture's texture the generic way took 30 to 31 ms, 8 times in the
  run, each time right after 430 ms or more without a frame. Comparing every
  fourth row took 0.85 ms per frame. Both now read RDRAM directly; the new times are
  below.
- The GPU needs 7.6 to 7.9 ms per frame and the title still has 60 frames a
  second. 8668 KiB of linear heap and 2.9 MiB of VRAM are left; no textures were
  refused.
- One frame in 4900 was presented before its overlay list had come, which would
  show it without its logo. An unfinished frame now has to be on the VI for six
  refreshes.
- The audio ran dry 4 times, all in the first second of sound.

**The first room of a new game** (build `e3536f6`, same settings, 226 s: title,
Claire's game, prologue still, first movie skipped, then played for about 50 s):

| Per frame, four lists | Title | First room |
| --- | --- | --- |
| Draws, vertices | 24, 144 | 106 to 181, 3300 to 4300 |
| Reading the lists | 2 ms | 21 to 35 ms |
| Replay for the GPU | 2 ms | 5 to 9 ms |
| GPU | 7.7 ms | 7.6 to 8.4 ms |
| Core 1 idle | 73% | 29 to 38% |
| Frames a second | 60 | mostly 15; the game's own rate is 30 |

- The log's "interp" and "replay" are averages per list, not per frame. The table
  has them times four.
- **Rooms are slow because of the CPU, not the GPU.** Reading the lists alone takes
  about the 33 ms that a frame at 30 a second has. The game's threads need
  some 40 ms of core 1 per frame as well (threads 3 and 4: 30% and 20%), and a
  third of core 1 is idle, most likely waiting for the renderer **(verify)**.
  Which part of the reading costs that much is not known yet; `dbg_profile=1`
  in `settings.ini` splits it.
- By eye and ear (project owner): playable but slow, the inventory is smoother;
  walking, camera changes, shooting and the inventory work, no flicker, no late
  backgrounds, clean sound. Characters stand in front of all scenery, as
  expected without the depth image.
- A picture's texture takes 5.4 to 6.6 ms instead of 30, and looking for changes
  0.36 to 0.72 ms per frame.
- Movies still show nothing, or the last frame, and Claire's first one runs too
  slowly to watch.

## What is known about the game

- Header: `NREE`, Rev 1, entry point `0x80000480`, 64 MiB cartridge.
- No public decompilation was found (searched December 2026). All symbol
  information has to be produced by this project.
- Port by Angel Studios. Pre-rendered backgrounds with low-polygon 3D
  characters, which should make the 3D load light compared with Banjo-Tooie.
- Audio uses Factor 5's MusyX with its own RSP audio microcode (confirmed,
  see `docs/ROM_NOTES.md`). mupen64plus-rsp-hle has a MusyX HLE (`musyx.c`)
  to study.
- FMV is MPEG video decoded with five custom RSP tasks (confirmed).
  mupen64plus-rsp-hle's `re2.c` implements three of them.
- Graphics microcode: F3DEX2.Rej and S2DEX2, both fifo 2.06. rt64-3ds does
  not implement S2DEX2 (see above).
- Code layout: a small uncompressed boot segment (libultra 2.0I, zlib), a
  zlib-compressed main segment and 34 zlib-compressed overlays located by a
  table in the boot segment. 28 overlays can be relocated to a second
  address with byte patches. The TLB is not used.
- Game files (7978 of them) are found through one offset/size table at
  ROM 0xC8624; backgrounds appear to be JPEG **(verify)**.

Details and evidence for all of the above are in `docs/ROM_NOTES.md`.

## Repository layout

```
config/     recompiler and splat configuration, symbol lists (facts, committed)
docs/       project documentation
rom/        user-supplied ROM (ignored)
tools/      helper scripts
src/        our host code: entry points, game-specific hooks
patches/    patch files for submodules, applied to build-time copies
platform/   3DS entry point and build files
lib/        git submodules: N64Recomp, N64ModernRuntime, rt64, rt64-3ds
generated/  (ignored) recompiler output
asm/        (ignored) disassembly
build/      (ignored) build products
```

