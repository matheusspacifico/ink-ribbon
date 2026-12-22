# Recompilation design

How this game's code maps onto N64Recomp and N64ModernRuntime. Written
before the host code in `src/`; where an implementation differs, this file
is wrong and must be fixed. The facts about the ROM used here are in
`docs/ROM_NOTES.md`; the facts about the recompiler and runtime were read
from the source of the pinned submodules (files named in each section), not
from their READMEs.

## 1. What a "section" is for us

N64Recomp's unit is the ELF section. For each executable section it emits a
`SectionTableEntry { rom_addr, ram_addr, size, funcs[] }`
(`generated/funcs/recomp_overlays.inl`), and librecomp keeps a map from RAM
address to host function that is filled when a section is "loaded" and
emptied when it is "unloaded" (`librecomp/src/overlays.cpp`).

`build/re2.elf` already has the right shape: one section per segment of
`config/splat.yaml`, each linked at its real address, with text and data
together.

| Sections | Count | Address | Loaded |
| --- | --- | --- | --- |
| `.boot` | 1 | `0x80000480` | always (runtime start) |
| `.main` | 1 | `0x80018A80` | once, when the boot loader inflates it |
| `.ovl03` | 1 | `0x8015B030` | when the game inflates it; never replaced |
| `.ovl02/04/05/10` | 4 | `0x8017B410` (slot C) | one at a time |
| `.ovl07` | 1 | `0x8016E880` (slot B) | shares slot B with the copies below |
| `.ovl11`-`.ovl38` | 28 | `0x80161CF0` (slot A) | one at a time |
| `.ovl11_b`-`.ovl38_b` | 28 | `0x8016E880` (slot B) | one at a time |

`rom_addr` of a section is its offset in the **expanded image**
(`0x4000000` and up for everything except boot). The runtime only uses it
as a key to tell sections apart. The executable reads the user's original
64 MiB cartridge image at run time; the expanded image is a build-time
input for splat and N64Recomp and nothing at run time reads from it. So
nothing in this design needs the expanded layout to change.

No section is marked relocatable. All 63 are fixed-address sections, some of
which share an address range.

## 2. How calls resolve

From `resolve_jal` in `N64Recomp/src/recompilation.cpp`:

- A `jal` to an address inside the caller's own section is a direct C call.
- A `jal` to an address where exactly one non-relocatable function exists
  in another section is a direct C call. This covers every call into boot,
  main and overlay 3, which is most calls in the game.
- A `jal` to an address where several sections have a function (the slot
  addresses) becomes `LOOKUP_FUNC(addr)`: a run-time lookup in the loaded
  function map.
- `jalr` (function pointers) is always `LOOKUP_FUNC`.

So correctness of cross-overlay calls depends only on the function map
holding the functions of whatever is really in each slot. One caveat to
keep in mind: if only one overlay happens to have a function at a given
slot address, calls to it are direct and do not check that this overlay is
the one loaded. On the N64 such a call with a different overlay loaded
would land in the middle of unrelated code, so the game cannot be relying
on it.

## 3. Hooking the game's loader

The runtime's own mechanism (`load_overlays(rom, ram, size)` called from
its `osPiStartDma` path) does not fire here, because code never arrives by
a plain ROM copy: it is inflated.

Every inflation of code goes through one function in the boot segment,
`0x800045DC` (`inflate_from_rom` in `config/symbol_addrs.txt`), called as
`(ctx, source, destination, stored size)`. Its four callers (found by
listing every `jal` to it):

| Caller | Source | Purpose |
| --- | --- | --- |
| `0x8000064C` in `boot_load_main_segment` | a RAM buffer | main, entry 1. The loader has already read the compressed bytes to RAM with `osPiRawStartDma` |
| `0x8004CC30` in `overlay_inflate` | cartridge address | an overlay at its own start address |
| `0x80032838` in `overlay_inflate_to` | cartridge address | an overlay at the start address of a *second* entry: itself for slot A, or its patch-list entry (39-66) for slot B |
| `0x80004E8C` in `0x80004CFC` | cartridge address | zlib-packed data files; not code |

One hook at the start of `inflate_from_rom` therefore sees every code load.
It is a `[[patches.hook]]` in `config/re2.us.rev1.toml` that calls a host
function in `src/`, which:

1. Finds the overlay table entry (table read from RDRAM at `0x80012150`,
   entries 1-38). A cartridge source (`0xBxxxxxxx`) is matched on the
   entry's address and stored size. A RAM source, which only the boot
   loader uses, is matched on destination and stored size. No match means a
   data file: do nothing. Two matches is a fatal error.
2. Chooses the section. If the destination is the entry's own start
   address, it is entry `N`'s section. Otherwise the destination must be
   the start of entry `N + 28`, and the section is `ovlN_b`. Anything else
   is a fatal error with the three values printed.
3. Unloads every section it previously loaded that overlaps the
   destination range, then loads the chosen one.

The hook runs before the bytes are inflated. That is fine: the function map
is only consulted when code in the slot is called, which cannot happen
until the load returns.

The game still inflates the image into RDRAM and applies the slot B byte
patches itself. That is required, not waste: the image carries the
overlay's data, and the patched pointers in that data are what
`LOOKUP_FUNC` receives.

**Identifying sections at run time.** Overlay table index 1-38 is the
native section; 39-66 is the `_b` copy of index minus 28.
`tools/recompile.sh` writes `generated/overlay_map.inl` from
`build/expanded_map.tsv` (index, expanded offset, address, size), and the
host code matches those offsets against the section table.

**Why not `load_overlays`/`unload_overlays`.** `unload_overlays(ram, size)`
treats a section as overlapping when `ram + size >= section start`
(inclusive) and aborts if the range does not cover that whole section. Our
slots are exactly adjacent, so unloading slot A would trip over whatever is
in slot B. librecomp also exports `load_overlay_by_id` and
`unload_overlay_by_id`, which act on one section-table index through a
table the game project registers; the host code builds that table itself
(overlay table index to section) and keeps its own record of what is loaded
where. No change to the submodule is needed.

## 4. The slot B copies: two sections now, one later if memory demands

Each of overlays 11-38 is recompiled twice, once per address. The second
copies add 544 KiB of N64 image to the 1.83 MiB of code and data that is
recompiled otherwise.

The alternative is one relocatable section per overlay, with relocation
entries derived from the game's own patch lists (each patched word is a
`jal`, a pointer, or a `lui`/`addiu` half; see ROM_NOTES). N64Recomp can
take relocations from a symbols file. That halves the host code for these
overlays at the cost of a lookup or an add on every relocated instruction,
and it needs the patch lists turned into typed relocations, which is real
work with its own ways to be wrong.

Decision for Phase 2: two fixed sections. It is the form the Phase 1
rebuild already proves byte-exact, and the PC has the memory. The
relocatable form is a Phase 5 option if recompiled code size is a problem
on the Old 3DS; measure first.

Measured for ARM (`tools/measure_arm_size.sh`, table in ARCHITECTURE.md):
the copies take 1.7 MiB of a 6.0 MiB total at `-O2`, or 1.3 of 4.6 MiB with
32-bit registers. Against 64 MiB that is not a problem, so **two fixed
sections stay** on the 3DS as well.

### 64-bit registers

Only 12 functions of the game contain an instruction that is unsafe with
32-bit registers by rt64-3ds's test (`rt64_3ds_check_gpr32`), found by
running its pattern over `generated/funcs/`: `0x800106C0` and `0x80010EC0`
(64-bit division helpers in boot), `bcopy`, and nine fixed-point vector and
matrix routines in main between `0x80041FE0` and `0x80042824`. Several of
the nine are only flagged for `daddu x, y, $zero`, a plain register copy;
the others use `dmult`. `RECOMP_GPR32` therefore needs a handful of native
replacements, not a rewrite. It is a speed option for after the first boot,
because a wrong replacement would look like any other porting bug.

## 5. RSP microcode

- **Never recompiled as CPU code.** The seven blobs are `textbin` in
  `config/splat.yaml`, named in `config/symbol_addrs.txt`, and listed under
  `ignored` in the recompiler config (two of the names are ignored by
  N64Recomp itself). `tools/recompile.sh` fails if any of them, or any
  function the recompiler had to guess, appears in the output.
- **Decided by the project owner:** MusyX and the three movie/image tasks
  that the game has been seen to run ("decode video frame", "fill double
  buffer" and "resize") are rewritten as native C++, because the recompiled
  microcode is far too slow on an Old 3DS (ARCHITECTURE.md, "Measured on the
  Old 3DS"). The two movie tasks never seen running (`0x80184060`,
  `0x801847E0`) stay recompiled with RSPRecomp. Movies are not skipped.
  Graphics (F3DEX2.Rej, S2DEX2) is the renderer's job. (Until the first
  console run the decision was to replace nothing, and until its sound was
  measured to leave MusyX recompiled.) See "Native versions" below.

### Recompiling (`tools/recompile_rsp.sh`)

One `config/rsp/<name>.toml` per microcode, output in `generated/rsp/`
(ignored). All six are loaded by the same stock `rspboot` (read from its
disassembly: it copies `ucode_data_size` bytes of data to DMEM 0, 0xF80
bytes of text to IMEM `0x1080`, and jumps there), so every config has
`text_address = 0x04001080` and the text's offset in the expanded image.
The format follows Zelda64Recomp's `aspMain` and Tooie3D's `n_aspMain`
configs; none of ours loads code into IMEM at run time, so there are no
overlay slots.

What each needed, found by reading RSPRecomp's output:

- Indirect jumps. The five movie/image tasks only ever `jr $ra` after a
  `jal`/`bgezal`, which RSPRecomp tracks. MusyX also jumps through copies
  of `$ra` (`$30`, `$8`) and sets `$ra` once with a literal (`0x10D8`),
  which is listed as an extra indirect target.
- Instructions RSPRecomp does not have: `bgezal` (all five movie/image
  tasks call their DMA routines with it) and `cfc2`/`ctc2` (the resize
  task reads and writes the vector compare flags). librecomp's RSP class
  already implements `CFC2`/`CTC2`; only the generator lacked the cases.
  They are added by `patches/N64Recomp/0001-*.patch`, which
  `tools/build_host_tools.sh` applies to a copy of the submodule in
  `build/N64Recomp-src/`. The same patch makes an unknown instruction a
  hard error: a release build of the stock tool prints a line and writes
  the function without it.

### Routing tasks at run time

ultramodern routes a task by its type alone
(`ultramodern/src/events.cpp`, `submit_rsp_task`): type 1 (`M_GFXTASK`) is
copied to the renderer's queue, and the renderer thread reports SP *and* DP
completion for it; any other type goes to the "SP task thread", which calls
`recomp::rsp::run_task` (loads DMEM, asks the game project's
`get_rsp_microcode` callback for a function, runs it) and then reports SP
completion only.

This game's movie/image tasks are type 1 with flags 4
(`OS_TASK_LOADABLE`, no `OS_TASK_DP_WAIT`), so stock routing would hand
them to the renderer as display lists. They are told apart by microcode
address:

| `task.ucode` | Goes to |
| --- | --- |
| `0x8001F7C0`, `0x8001B740` (type 1) | renderer, unchanged |
| `0x80184470`, `0x80184970`, `0x80031460` (type 1) | SP task thread, native version |
| `0x80184060`, `0x801847E0` (type 1) | SP task thread, recompiled microcode |
| `0x800B2700` (type 2) | SP task thread, native version (stock route) |
| anything else | unchanged: stock routing, and `get_rsp_microcode` fails loudly for an unknown non-graphics task |

The interception point is the game's `osSpTaskStartGo` (`0x8000D66C`), the
one function every task start goes through (the scheduler calls it from
three places). Like the thread functions in section 6 it is renamed
(`re2_osSpTaskStartGo`) and listed as `ignored`, so the game's calls reach
`src/game/rsp.cpp` instead of librecomp's version. For a movie/image task
the host function:

1. Copies the `OSTask` into a block obtained once from the runtime's own
   heap (`recomp_alloc`; the heap lies outside the game's RDRAM but inside
   the address space `TO_PTR` can reach) and sets the copy's type to 2.
   The game's task structure is not modified.
2. Calls `ultramodern::submit_rsp_task` with the copy. The stock SP task
   thread then runs it exactly like an audio task and posts
   `OS_EVENT_SP` when it returns. No `OS_EVENT_DP` is posted, as on the
   N64, where these tasks never touch the RDP.

One copy is enough: the SP runs one task at a time, the game's scheduler
does not start another non-graphics task until it has the SP message, and
that message is posted after the task thread has finished with the copy.

`get_rsp_microcode` picks the recompiled function by `task.ucode` and
returns a wrapper that makes two corrections around it:

- The task header that `run_task` copied to DMEM `0xFC0` gets its type set
  back to 1, so the microcode sees what the game wrote.
- **DMEM outside the data block persists between tasks.** `run_task`
  always loads 0xF80 bytes from `ucode_data`; `rspboot` loads only
  `ucode_data_size` (0x80 for the movie/image tasks, 0x800 for MusyX) and
  leaves the rest of DMEM as the previous task left it. The wrapper keeps a
  copy of DMEM from the end of the previous task and restores everything
  from `ucode_data_size` up to `0xFC0` before running. The four tasks seen
  running do not rely on it: with noise there instead they write the same
  bytes (`RE2_RSP_CHECK`, below). The other two are not known.

**SP DMA.** librecomp's `DO_DMA_READ`/`DO_DMA_WRITE` copy "register value
+ 1" bytes. The movie microcode writes two picture rows per DMA using the
row count and skip fields of the length register, which that reading turns
into a 100 MB copy. `src/include/re2_rsp.h` is force-included into
`generated/rsp/*.cpp` and replaces the two macros with a transfer that
decodes length, count and skip, aligns both addresses to 8 bytes and
leaves them advanced, as the console does.

**Packed byte loads.** librecomp's `LUV`, `LHV` and `LFV` shift a byte
read as *signed*, so every byte from 0x80 up loads as a negative number.
The "decode video frame" microcode loads its luma and chroma with them, and
chroma sits around 0x80: the movie came out blocky and green while the
planes going into the task were a clean picture (compared by dumping
both). `patches/N64ModernRuntime/0001-*.patch` changes the four reads to
unsigned. The header is compiled into each microcode, so the build patches
a copy of it and gives the microcode library that copy first in its
include path; the submodule and everything else built from it are
untouched. Both this and the DMA fix are runtime bugs, not game quirks,
and could go upstream.

### Native versions (`src/game/rsp_native.cpp`, `src/game/musyx_native.cpp`)

What each task computes is in ROM_NOTES, "FMV" and "The MusyX task". The native versions were
written from the microcode, not from mupen64plus-rsp-hle, and write the
same bytes to RDRAM as it does, side effects included. They keep the
microcode's interface: arguments from the start of DMEM. If the arguments
are outside what a version reproduces it returns false before writing
anything and the wrapper runs the recompiled microcode, with a message in
the log. DMEM is not written; nothing reads what these tasks leave there.

The recompiled versions stay in every build: `RE2_RSP=recompiled` on the PC
and a file `RECOMPRSP.TXT` on the SD card select them.

**The check.** With `RE2_RSP_CHECK=1` the PC executables run every RSP task
several times on copies of the game's memory first (`src/game/rsp_check.cpp`)
and compare all 16 MiB that a task can address:

- microcode against native version on the game's data;
- the same on made-up data, for what the game's data does not reach: noise
  as the picture, and random dither thresholds for "resize", whose dither
  the game has only been seen to switch off;
  For MusyX, whose data is full of addresses and counts, only samples,
  predictors, volumes, pitch, delays and gains change, and some voices become
  plain samples (one task in 4, or the game gets too slow);
- for every task the microcode against itself with noise in
  the DMEM that was not loaded for it.

The report ends with `[check] ok: 0 differences` or `FAILED`. Result, on both
runtimes and with preemption: 0 differences and 0 runs declined in the intro
movie, the attract movie and all resize tasks of a 115 s run with no input
(522 decodes, 520 fills, 54 resizes, 3443 MusyX tasks) and in a new game of
135 s, into the first room and with the aim and fire buttons used there (4043
MusyX tasks). To test the check itself, 20 different mistakes were put into the
native MusyX one at a time; it found every one. Look at the counts and not only at
the last line: with six checks running at once the game was too slow to get to
the attract movie or the room.

The check compares x86 code. ARM code can be run on the PC too: `qemu-arm
-cpu arm11mpcore` (Ubuntu's `qemu-user-static`) runs a program built with
devkitARM if it brings its own startup code and Linux system calls. The native
MusyX was tested like that on recorded tasks, with the console's compiler
flags: it writes the same as the microcode does, compiled for ARM or for x86.
That says nothing about speed. On the console, each logged run of a native
task also prints a hash of its output, which must be the same in the console's
`log.txt` and in a `--verbose` run on the PC.

**MusyX.** Where the recompiled microcode spends its time, in ARM
instructions for one task of the intro (4 blocks, 84 voices in all, 14.9
million): voices' resampling and mixing 74%, ADPCM 20%, SP DMA 4%, echo
1.5%, everything else under 1%. The native version needs 1.03 million for the
same task. What makes the difference, besides not emulating lanes one by one:

- resampling and mixing are separate loops, so that each fits the ARM11's 14
  registers;
- the ARMv6 16-bit multiplies (`SMLABB`, `SMLAD`), `SSAT`, `QADD16` for left
  and right at once, `PKHTB`;
- a voice whose volumes are all 0 is decoded but not resampled, and a silent
  bus is skipped.

The whole task is checked before anything is written (`check_task`): sizes,
addresses, that no position leaves the sample buffers and no volume leaves 32
bits. The samples lie in an array laid out like the microcode's DMEM, because
the filter may read past what was loaded for a voice.

Its output cannot be compared by run number, because timing decides which
blocks are in which task. So it logs two hashes per block, of everything the
sound depends on and of the output: at `--verbose`, for one task in 64.
`RE2_MUSYX_HASHES=1` logs all of them on the PC, to look up the ones in the
console's log. Only blocks with the same input hash say anything. The input
hash leaves out addresses, the position in the echo's delay line and fields
that hold leftovers (such as the loop position of a voice that does not reach
its end): with them in it, no block with a voice was the same in two runs;
without them about 1650 of the intro's are.

Not modelled: `SP_STATUS`. Each task ends by setting a signal bit and
executing `break`; RSPRecomp drops the status write and the runtime's
`osSpTaskYielded` always answers "not yielded".

Tasks with an overlay 2 microcode address are only meaningful while
overlay 2 is in slot C. The host does not check which overlay is loaded;
it matches on the address alone.

## 6. libultra

The boot segment's libultra is replaced function by function, by name:
N64Recomp does not recompile any function whose name is in its built-in
list (`N64Recomp/src/symbol_lists.cpp`) and calls `<name>_recomp` instead,
which librecomp implements for the common ones. Three cases follow from
that, and each named function falls into one:

1. Implemented by librecomp (`osRecvMesg`, `osViSwapBuffer`, ...): nothing
   to do.
2. Ignored by N64Recomp, called by game code, and either missing from
   librecomp or present only as a stub that aborts (`osPiRawStartDma`,
   which the boot loader uses to read main). librecomp owns the
   `<name>_recomp` symbol in the second case, so these are handled at the
   call site: the `jal` is patched out and a hook in `src/` does the work.
3. Only ever called by other libultra functions that are themselves
   replaced (`__osEnqueueThread`, `__osSiRawStartDma`, ...): never
   referenced, nothing to do.

libultra functions that are plain computation and not on N64Recomp's list
(`bcopy`, `bzero`, `sprintf`, the matrix helpers) are recompiled like game
code.

The list for case 2 is whatever the linker reports as undefined plus
whatever aborts at run time; each one is recorded next to its hook in
`config/re2.us.rev1.toml` or its implementation in `src/game/os.cpp`
(`osPfsInit`, `osDpGetCounters`).

There is a fourth case, found when the game first ran:

4. Implemented by librecomp/ultramodern, but not for what this game does.
   `osYieldThread` is an assert. `osStartThread` queues the thread
   unconditionally, and this game calls it on threads that are already
   running or blocked, which corrupts the run queue. `osSetThreadPri` on
   another thread relies on a queue removal that only works for the head of
   a queue, and this game reprioritises other threads to switch between
   its main loops. `osStopThread` on another thread is an assert.
   `osCreateThread` on a structure that already has a thread, which this
   game does with threads 4 and 5 at changes of scene, leaves the old host
   thread parked for ever. An Old 3DS allows 32 threads: the second long run
   there ended in `abort()` when a new one could not be made. Our version
   ends the old thread first, with the runtime's own mechanism, a C++
   exception that unwinds the thread's stack; the 3DS build compiles the
   recompiled C code with `-funwind-tables` for it (41 KiB).

   The runtime owns those `_recomp` symbols, so the game's five functions
   are named `re2_osCreateThread`, `re2_osYieldThread`, `re2_osStartThread`, `re2_osStopThread`
   and `re2_osSetThreadPri` in `config/symbol_addrs.txt`, listed as
   `ignored` in the recompiler config, and implemented in
   `src/game/os.cpp` on top of ultramodern's public queue functions,
   following libultra's logic. These are shortcomings of the runtime rather
   than quirks of the game and could be offered upstream; until then no
   submodule is modified.

One more shortcoming is handled by ordering instead of replacement: the
game calls `osViSetSpecialFeatures` before `osViSetMode`. libultra's VI
manager starts with a default mode, so that is legal; the runtime's
version dereferences a mode pointer that is null until `osViSetMode`, or
until its own VI thread has installed the dummy mode it uses while no game
is running. `host::start_game_when_ready` (`src/main/host.cpp`) therefore
waits for two retraces before starting the game. Without it the windowed
build, whose renderer takes longer to come up, crashed in the game's first
VI call, and the headless build only worked by timing.

**The audio interrupt.** The runtime posts `OS_EVENT_AI` once per retrace,
which works for games that ask `osAiGetLength` how much to produce. This
game's MusyX driver produces one fixed 192-frame buffer per event and
nothing else (ROM_NOTES, "Audio"), so at 60 events a second it delivered
about half of what a 22050 Hz output plays. `osSetEventMesg` is therefore
ours too (`re2_osSetEventMesg`, `src/game/audio.cpp`): the AI registration
is kept on the host and not passed to the runtime, and a host thread posts
the event whenever less than about 50 ms of audio is waiting to be played,
with at most two events unanswered. That reproduces the console's rate
from the consumer's side, whatever the consumer is: SDL's queue in the
windowed build, a clock in the headless one, the 3DS's audio channel
later.

**Cartridge reads.** Everything that loads a file calls `rom_read`, which
calls a blocking read (`0x80088764`); MusyX reads its samples with lists of
DMAs. Completions of both go through one queue and one relay thread, which
cannot tell them apart (ROM_NOTES, "Cartridge reads"). That was harmless as
long as the runtime finished a DMA before `osPiStartDma` returned. With reads
that take tens of milliseconds in the background, a completed file read would
make MusyX's list advance or end one DMA early, and of two waiting readers the
one with the higher priority would get the other's message. So the blocking read
is ours (`re2_rom_read_blocking`, `src/game/rom_read.cpp`), in all builds: each
read waits on a message queue of its own, and the relay only sees MusyX's
lists. Those queues are in the runtime's heap and outlive the thread: the game
re-creates threads 4 and 5, and the message for a read that one of them had
started still arrives afterwards.

The remaining direct reads do not matter: the runtime's copy of the first
1 MiB and the boot hook happen once, before any other thread exists. The
overlay hook reads nothing. With `RE2_ROM_DELAY=35:130`
(TOOLCHAIN, "Desktop build") on the preempting PC build, before and after:

| | Before | After |
| --- | --- | --- |
| 110 s without input: audio ran dry | 25 times, 1.2 s | 0 |
| MusyX tasks in it (3297 without the delay) | 3233 | 3283 |
| New game, 95 s: audio ran dry | 35 times, 1.2 s | at most once, 1 ms |

Two more replacements are not libultra at all: `idle_loop` (the idle
thread's endless loop) becomes ultramodern's `pause_self`, and the `break`
after `boot_main` in the entry code becomes a return.

## 7. Preemption

The N64 preempts; the runtime's game threads switch only inside runtime
calls. Two places where that matters for this game, both handled with
hooks rather than a general mechanism:

- The idle thread (`idle_loop`), replaced by `pause_self`.
- Ten busy-wait loops that poll memory (ROM_NOTES, "Busy-wait loops").
  Each has a `[[patches.hook]]` calling `re2_spin_wait`, which waits up to
  1 ms for a host event, delivers it and lets higher-priority threads run.
  `tools/find_spin_loops.py` lists such loops and fails when one has no
  hook; run it after any change to the split.

One of the ten cannot be helped by letting other threads run:
`0x8009F66C`, in the movie's state machine, spins on the scheduler thread
for something only that thread does. A hook at the start of the state
machine (`re2_movie_task_pending`, `src/game/rsp.cpp`) returns while a
movie task is queued or running, so the same state is tried again on the
next retrace. Checking in every state and not only in the one with the
loop matters, because a late "fill" otherwise makes the game lose the next
decode (ROM_NOTES, "How a movie is driven"). A late task thus slows the
movie down by whole retraces and drops nothing: with 8, 20 and 40 ms added
to each task all 261 frames of the intro are decoded, with the same content
as without (compared by hash at 0, 8 and 20 ms). A frame takes 4 retraces
on time and 6 if both tasks take between one and two. The sound keeps its
own pace, so a slowed movie drifts from it.

A loop that polls through a call or is longer than the tool's window will
not be found this way; the per-thread stack dump of the headless build
shows such a thread as running, not blocked. The tenth loop (the end of a
movie, `0x8018184C`) was found like that.

One unexplained observation: a single headless run stopped after 12
display lists with the main game thread blocked on the scheduler's client
queue `0x80139F30` and every other thread idle. It has not happened again
in about 60 runs since, including 30 in a row, and adding any logging made
no difference either way. Treat an early stop with that signature as a
real intermittent ordering problem between the runtime's task-completion
events and the game's scheduler, not as noise, if it shows up again.

It did, on the runtime as patched for the 3DS, in the PC build that uses it
(`tools/build_pc.sh --3ds-runtime`): 7 runs out of 7 stopped with that
signature before or in the first room. The cause is the queue through which
host threads hand events to the game (`external_messages` in ultramodern's
`mesgqueue.cpp`): a moodycamel `ConcurrentQueue`, which keeps the order of
items enqueued by one thread, but not between threads. The stock runtime
sends "RSP done" and "RDP done" for a display list from the same thread;
rt64-3ds's series sends the first from the game thread. `--trace-sched`
logs showed 32 to 43 lists per run whose "DP done" was delivered before
"SP done", and each run ended right after one, with two of the frame's four
lists sent. Enqueueing them in the right order was not enough (23 to 28
inversions, still stopping); `patches/N64ModernRuntime-3ds/0001-*.patch`
also makes all threads enqueue as one producer.

The stock runtime has the same queue, and there the completions of an
*audio* task and of a display list do come from different threads. That may
be the one stop seen on it **(verify)**; the PC build keeps the stock code.

Tooie3D solves the same problem on the 3DS with a preemption check at the
entry of every recompiled function. Our 3DS build has those checks too
(`src/include/trace.h`); whether they switch threads is the platform's
decision, see ARCHITECTURE.md, "Preemption".

## 8. Order of bring-up

1. Headless executable: runtime, recompiled code, hooks, a renderer and
   audio back end that do nothing. **Done.** It proves boot, main load,
   overlay mapping (entries 1, 3, 2, 10 and the slot B copy 39 so far)
   and threading.
2. RSP microcode (section 5). **Done.** The headless build plays the
   intro movie through and carries on into what follows it.
3. RT64 and SDL2 for video, input and audio output. **Done**
   (`build/pc/ink-ribbon`): `src/pc/rt64_context.cpp` is Zelda64Recomp's
   render context reduced to what this runtime version's interface needs,
   and `src/main/main_window.cpp` owns the SDL window, events, an audio
   stream that resamples the game's 22050 Hz output to the device, and
   the button map. RT64 identifies both of the game's graphics microcodes
   from its own database. Seen so far, on a software Vulkan device: the
   opening screens, the intro movie and the title screen.
4. The 3DS (`tools/build_3ds.sh`, `platform/3ds/`): the same game code and
   hooks on the patched runtime with rt64-3ds's platform layer and
   renderer. **Running**: first with the null renderer (`NULLGFX.TXT`), which
   proved the CPU side, the ROM stream and the threads on the console, now with
   the real one. It draws everything but S2DEX2's pictures so far.
