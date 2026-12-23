# ROM notes

Findings about `rom/baserom.us.rev1.z64` (Resident Evil 2, USA Rev 1, SHA-1
`62ec19bead748c12d38f6c5a7ab0831edbd3d44b`), in our own words, each with how
it was determined. Addresses are `0x80XXXXXX` (virtual) or `ROM 0xXXXXXX`
(offset in the cartridge image). Anything not checked against the ROM is
marked **(verify)**.

"Expanded image" means the output of `tools/decompress_rom.py`: the cartridge
followed by all inflated code at ROM 0x4000000 and up. Those offsets do not
exist on the cartridge.

## Summary: answers to the Phase 1 questions

| Question | Answer |
| --- | --- |
| Where is the code? | A 78 KiB uncompressed boot segment (libultra, zlib, loaders) at ROM 0x1000. Everything else is in a 66-entry overlay table: one 1.1 MiB main segment and 34 overlays. |
| Compressed? | Yes. All code outside the boot segment is zlib-compressed. |
| Relocated at run time? | Yes, in one case: 28 overlays can be loaded at a second address. The game does this with precomputed byte-patch lists, not ELF-style relocations. Everything else is linked at fixed addresses. |
| TLB? | Not used by the game. All code and data addresses are KSEG0. The only TLB write is libultra's debug-port mapping. |
| libultra version | 2.0I, GCC build (libgultra), final-ROM variant. |
| Graphics microcode | F3DEX2.Rej fifo 2.06 and S2DEX2 fifo 2.06 are the two the code points at. Five more are linked but not referenced by address. |
| Audio microcode | Factor 5 MusyX (v1 layout), text embedded in the main segment. |
| FMV | MPEG-1 video streams decoded with five custom RSP tasks. |
| Files | One table at ROM 0xC8624: 8091 slots of (offset, size); each file is followed by an 8-byte trailer giving its storage method and unpacked size. |

## Header and boot

- Header: entry point `0x80000480`, game code `NREE`, revision 1. Read from
  ROM 0x00-0x3F.
- IPL3 (ROM 0x40-0xFFF) has MD5 `e24dd796b2fa16511521139d28c8356b`. This is
  believed to be the CIC-6102 boot code **(verify)**; consistent with that,
  ROM 0x1000 is loaded to the header entry point without an offset: the
  first instructions at ROM 0x1000 set up the stack and clear a BSS range,
  which only makes sense if they run at `0x80000480`.
- Build identifiers: the string `RE.093099.1542` at ROM 0x12150 and
  `Tue Sep 28 02:31:44 1999` in the file table header.

## Memory map of code

Determined from the overlay table (below), the BSS-clear loops in the boot
code, and a byte-exact rebuild of every segment at these addresses.

| Range | Contents |
| --- | --- |
| `0x80000480`-`0x800138A0` | boot segment (ROM 0x1000-0x14420): text to `0x800115C0`, then rodata/data |
| `0x800138A0`-`0x80018A80` | boot BSS (cleared by the entry code) |
| `0x80018A80`-`0x80136D90` | main segment (table entry 1) |
| `0x80136D90`-`0x8015B030` | main BSS (cleared by the boot loader before jumping to main) |
| `0x8015B030`-`0x80161CF0` | overlay 3, resident: main refers to its symbols directly |
| `0x80161CF0`-`0x8016E880` | slot A: one of overlays 11-38 |
| `0x8016E880`-`0x8017B410` | slot B: overlay 7, or a relocated copy of one of overlays 11-38 |
| `0x8017B410`-`0x801899F0` | slot C: one of overlays 2, 4, 5, 10 |

The initial stack pointer is `0x803FFFF0` (first instruction of the entry
code), so the boot code assumes 4 MB of RDRAM.

### Expansion Pak

The game's first thread (`first_thread_entry`, `0x8004D190`) compares
`osMemSize` (`0x80000318`) with `0x400000` and sets up one of two
configurations (read from its disassembly):

| | 4 MiB | more than 4 MiB |
| --- | --- | --- |
| Size stored at `0x801137F0` / `0x801137F4` | 320 x 240 | 640 x 480 |
| Pointers stored at `0x8010B6E0`, `0x8010B6F8`, `0x8010B6E4` | `0x803DA800`, `0x803B5000`, `0x8038F800` | `0x8076A000`, `0x806D4000`, `0x8063E000` |

So the Expansion Pak selects a 640x480 mode with its buffers above 4 MiB,
and without it the game runs at 320x240 entirely below 4 MiB. The three
pointers are 0x25800 bytes apart in the first case (320 x 240 x 2), which
fits two 16-bit frame buffers and one more buffer of that size:
`0x803DA800` and `0x8038F800` are the frame buffers and `0x803B5000` holds
the stored depth image (see "Graphics"). Confirmed at run time on the PC build: with 4 MiB
reported, thread 0's stack is at `0x8033FC00`; with 8 MiB it is at
`0x805EE400`. The Old 3DS port wants the 4 MiB configuration.

### Boot sequence

Read from the disassembly of the boot segment, and confirmed by running the
recompiled code on the PC.

1. Entry code at `0x80000480` clears boot BSS and calls `0x80000520`.
2. `0x80000520` calls `osInitialize` (`0x800070C0`) and then the loader at
   `0x80000598`.
3. The loader looks up overlay table entry 1, reads its compressed bytes
   from the cartridge with `osPiRawStartDma` (polling the PI status, no PI
   manager yet) into RAM just above main's BSS (`0x8015B030`, rounded up to
   8), inflates them to the entry's start address, clears main BSS and
   calls `main_start` (`0x8004D344`).
4. `main_start` creates thread 7 at priority 0 with entry `0x8004D190` and
   starts it. That call never returns on the N64; the entry code has a
   `break` after it.
5. Thread 7 picks the memory configuration (see Expansion Pak), calls three
   set-up functions that create the other threads, and then calls
   `idle_loop` (`0x80000518`, a branch to itself): it is the idle thread.

### Threads

Logged from the PC build (thread id, initial priority, entry):

| Id | Priority | Entry | Notes |
| --- | --- | --- | --- |
| 7 | 0 | `0x8004D190` | first thread, then idle |
| 9 | 60 | `0x80088668` | created by thread 7; a loop that never returns |
| 1 | 40 | `0x8006C0D4` | created by thread 7; creates 2, 3, 4, 5 and 8 and changes their priorities |
| 8 | 50 | `0x800880D0` | |
| 2 | 30 | `0x800282E8` | main game loop; re-creates thread 4 with entry `0x80026610`; runs the movie player in overlay 2 |
| 3 | 20 | `0x8006BAF4` | loop around `osRecvMesg` |
| 4, 5 | 31 | `0x8006BEB4` at first | |
| 0 | 122 | `0x800A2560` | created by thread 4 after the audio rate is set to 22050 Hz; MusyX |

Threads 1 and 3 call `osStartThread(3)` followed by
`osSetThreadPri(3, 30)`, `osSetThreadPri(2, 20)`, `osSetThreadPri(4, 21)`,
`osSetThreadPri(5, 21)` (function `0x8006B8A0`): the game switches between
its loops by swapping thread priorities, and it calls `osStartThread` on
threads that are already started, including the caller. Both are legal in
libultra and matter to any runtime that replaces it.

### The scheduler (thread 1)

Read from `0x8006C0D4`-`0x8006CB94` and `0x8006CB94` (set-up), and checked
against a log of the message traffic on the PC build.

- One queue, `0x80139F10`, receives everything. Registered on it:
  `OS_EVENT_SP` as message 1, `OS_EVENT_DP` as 2, `OS_EVENT_AI` as 10,
  `OS_EVENT_PRENMI` as 8, the VI retrace (`osViSetEvent`, every retrace) as
  3, and a timer (`osSetTimer`) as 15. Thread 8 posts 4 and thread 1 itself
  posts 0. The loop at `0x8006C3DC` dispatches messages 0-15 through a jump
  table at `0x800B94C8`; 7 and 9-14 are ignored, so the AI event does
  nothing here. MusyX later registers `OS_EVENT_AI` on its own queue
  (`0x80143E60`), replacing the first registration.
- `0x8006B6B4` starts RSP tasks (`osSpTaskLoad` + `osSpTaskStartGo`) from
  three places, inside an `__osDisableInt` / `__osRestoreInt` pair, and
  updates its state bytes at `0x80112968` *after* starting the task. It
  handles task yielding with `osSpTaskYielded`.
- Clients ask for a task with `0x8006C044(task, flag)` and wait either on a
  per-client queue (`0x80139F30`, `0x80139F50`, `0x80139F70`, `0x80139F90`,
  `0x80139FB0`, `0x8013A100`) or by polling a flag.

### Busy-wait loops

Ten loops poll a memory location, waiting for a higher-priority thread to
change it. Nine have no call inside (found with
`tools/find_spin_loops.py`, which looks for short backward branches around
a load from a fixed address); the tenth calls a function on every turn and
was found when the PC build stopped in it:

| Loop | Where | Waits for |
| --- | --- | --- |
| `0x8009F29C`, `0x8009F66C` | main, `0x8009EF50` and `0x8009F60C` | flag at `0x801344F4`, set to 2 before queueing the "resize" RSP task |
| `0x800A51AC`, `0x800A5244`, `0x800A5384`, `0x800A541C` | main, MusyX | flags at `...3FA2` and `...3F4C` |
| `0x80181714`, `0x801817F4`, `0x80181824` | overlay 2 | word at `...44C4` |
| `0x8018184C` | overlay 2, `0x8018152C` | same word: calls `0x801806F4` (starts the movie's sounds when the frame counter reaches their frame) for as long as the word is 3 |

The first was found because the PC build stopped there with one thread
spinning; without preemption such a loop never ends.

The two loops on `0x801344F4` are not alike. `0x8009F29C` runs in
`0x80031298`'s thread, not the scheduler's, so it may wait as long as it
likes (tried with 60 ms per task). `0x8009F66C` runs on the scheduler
thread, which is the one that clears the flag: see "How a movie is driven".

The boot segment stays resident: main and the overlays call its libultra and
zlib functions directly (for example `jal 0x80001180` from main).

## Overlay table

- Location: ROM 0x12CD0 (`0x80012150`), inside the boot segment's data. It
  starts with the 16-byte magic `OVERLAYTABLENUMC`.
- Entries are 16 bytes, big-endian: cartridge address (`0xB0000000` + ROM
  offset), stored size, start address, end address. The function at
  `0x80001180` returns `table + index * 16`, so the magic is "entry 0" and
  real entries start at index 1.
- Entries 1-66 are data. Entry 67 is a terminator whose size field is
  `0xCDCDCDCD`; its address field, ROM 0xC8624, is the file table (below).
- Stored blobs are packed back to back from ROM 0x14420 to ROM 0xC8624, each
  starting on an even offset.

| Entries | Stored as | Meaning |
| --- | --- | --- |
| 1 | zlib | main segment, `0x80018A80` |
| 2, 4, 5, 10 | zlib | slot C overlays |
| 3 | zlib | resident overlay at `0x8015B030` |
| 7 | zlib | overlay linked for slot B |
| 6, 8, 9 | size 0 | empty |
| 11-38 | zlib | slot A overlays (28) |
| 39-66 | patch list | relocation of overlays 11-38 to slot B (28) |

How determined: every zlib entry inflates with no trailing bytes to exactly
`end - start` bytes (`tools/decompress_rom.py` checks this on every run).
Overlay sizes range from 0x1D0 to 0xE5E0 bytes. Which overlay is which game
module has not been worked out.

### Compression

- Standard zlib streams (header bytes `68 DE`: deflate, 16 KiB window,
  "maximum compression" level flag).
- The decompressor is zlib itself, linked into the boot segment: its error
  strings ("invalid stored block lengths", "incorrect header check", ...) are
  at ROM 0x12160 onward. The wrapper used for overlays is at `0x8004CBF4` in
  main; it calls the boot segment's inflate functions with the entry's
  address, size and destination.
- Recompressing the inflated data with current zlib (1.3, level 9, window 14)
  reproduces 18 of the 35 blobs byte for byte; the other 17, including main,
  differ. The original was presumably made with a zlib 1.0.x-era deflate
  **(verify)**.

### Run-time relocation (slot B copies)

Overlays 11-38 are linked at `0x80161CF0`. Two of them can be in memory at
once; the second goes to `0x8016E880` (exactly `0xCB90` higher, the size of
the largest one, overlay 11).

- Entry `n + 28` (39-66) belongs to overlay `n` (11-38): same memory size,
  start address `0x8016E880`. Its stored data is a list of 4-byte records:
  `u16` offset delta, `u8` new byte, `u8` zero.
- The code that applies it is in main around `0x80032A68`-`0x80032AE4`: it
  inflates the overlay to the slot B address, reads the patch list from the
  cartridge with the ROM read function `0x800888EC`, then walks the records
  doing `position += delta; image[position] = byte`.
- Checked by applying the patches ourselves: every changed 32-bit word is a
  jump target, a 32-bit pointer, or a `lui`/`addiu`-style half, moved by
  `0xCB90`. The patched images disassemble and reassemble byte-exactly when
  linked at `0x8016E880` (segments `ovlNN_b` in `config/splat.yaml`).

For recompilation each of these overlays is therefore two fixed-address
sections, and the bytes that differ between the pair mark every relocation
site in them.

### The loaders

Read from the disassembly; names are ours (`config/symbol_addrs.txt`).

- `inflate_from_rom` (`0x800045DC`, boot): arguments are a context, a
  cartridge address, a destination and the stored size. Every inflation in
  the game goes through it. It has four callers (every `jal` to it was
  listed): the boot loader for main, `overlay_inflate`, `overlay_inflate_to`
  and the data-file loader at `0x80004CFC`.
- `overlay_inflate` (`0x8004CBF4`, main): takes a pointer to an overlay
  table entry and inflates it to the entry's own start address. Returns 0
  without doing anything if the stored size is 0.
- `overlay_inflate_to` (`0x800327EC`, main): takes two entries and inflates
  the first one's data to the *second* one's start address. If the first
  entry's stored size equals its memory size it reads it uncompressed
  instead (no entry is like that in this ROM).
- `slot_overlay_load` (`0x8003287C`, main): takes a module number (16 and
  up), maps it to an overlay table index through a byte table, picks slot A
  or slot B from two in-use flags, and calls `overlay_inflate_to` with the
  overlay's own entry (slot A) or with its patch-list entry (slot B), then
  applies the patch list as described above.
- Three small loaders index an 8-byte descriptor table at `0x8010B2E0`
  (first byte: overlay table index; second word: an entry function), call
  `overlay_inflate`, and then either call the entry function
  (`0x8004CC5C`), store it in a task slot (`0x8004CCA8`) or pass it to
  `0x8004CE40` (`0x8004CD08`). The table has nine records, for overlay
  table indices 2, 3, 4, 10, 5, 8, 7, 6, 9 in that order (read from the
  inflated main at `0x8010B2E0`). So this is how the slot C overlays,
  overlay 3 and overlay 7 are loaded. Indices 6, 8 and 9 are the empty
  table entries: nothing is inflated and their entry functions
  (`0x800995FC`, `0x8009C370`, `0x8008B794`) are in main, i.e. those three
  modules were linked into main in this build.

## TLB

Searched all disassembled code (boot, main, every overlay) for TLB
instructions. There are three, all in the boot segment's libultra:

- `0x80007F28` `tlbwi`, in the function at `0x80007EF0`, called once from
  `osInitialize`. It writes one entry (index 31) mapping `0xC0000000`; this
  is libultra's `osMapTLBRdb` debug-port mapping.
- `0x8000E884` `tlbp` and `0x8000E8A4` `tlbr`, in a probe routine used for
  virtual-to-physical conversion.

No overlay or main address is outside KSEG0, so recompiled code needs no TLB
emulation.

## libultra

Version **2.0I**, GCC-built (libgultra), compiled with `_FINALROM`.

How determined, by comparing the function at `0x800070C0` with the
version-conditional source of `osInitialize` in the ultralib project
(<https://github.com/decompals/ultralib>, `src/os/initialize.c`):

- It follows the pre-2.0J path: it calls `osMapTLBRdb`, then reads the clock
  rate from the ROM header with a raw PI read at offset 4, and it has neither
  the PI speed-parameter setup nor the AI register writes that 2.0J added.
- The exception handler indexes a hardware interrupt table with one word per
  entry (`0x80000A1C`-`0x80000A30`), the pre-2.0J layout.
- It stores 1 to a global first thing (`__osFinalrom`), which only the
  `_FINALROM` build does.
- The code is GCC output (64-bit arithmetic through libgcc helpers, `addu`
  register moves), and libgultra first shipped with 2.0I.

libultra lives entirely in the boot segment (`0x80000480`-`0x800115C0`, 242
functions as split) together with zlib. Assert file names such as
`epirawread.c`, `sirawdma.c` and `sprawdma.c` are present in its rodata.

### libultra function map

The ultralib 2.0I library could not be built here for an automatic match, so
functions were identified by hand from the boot segment's disassembly, in
three ways. The names are in `config/symbol_addrs.txt`.

- **By the hardware they touch.** Each of these is the only candidate for its
  register use: `__osDisableInt`/`__osRestoreInt` (`0x800072E0`,
  `0x80007300`: read-modify-write of CP0 Status), `__osGetSR`, `__osSetSR`,
  `osGetCount` (`0x80007000`), `__osSetCompare`, `__osSetFpcCsr`,
  `osMapTLBRdb`, `__osProbeTLB`, the four cache routines (`0x80007320`,
  `0x800073D0`, `0x8000EFA0`, `0x8000F020`), and the raw device functions,
  told apart by which register block they address: PI `0xA460xxxx`
  (`osPiGetStatus`, `osPiRawStartDma`, `osPiRawReadIo`, `__osEPiRaw*`), SI
  `0xA480xxxx`, SP `0xA404xxxx`, DP `0xA410xxxx`, VI `0xA440xxxx`, AI
  `0xA450xxxx`, and the 64DD `0xA500xxxx` (`__osLeo*`, `osLeoDiskInit`).
- **By call graph.** The scheduler core was fixed first from the exception
  code (`__osException` at `0x800006D0`, `__osEnqueueAndYield`,
  `__osEnqueueThread`, `__osPopThread`, `__osDispatchThread`); everything
  else follows from which of those and of the functions above it calls.
  For example `osRecvMesg` (`0x8000C9E0`) and `osSendMesg` (`0x8000CB60`)
  are the two most-called functions that disable interrupts, yield and
  start a thread; `osCreatePiManager` and `osCreateViManager` are the two
  that create a queue, set an event, read and raise the thread priority and
  create and start a thread.
- **By reading the code against the ultralib source** where the first two
  left a choice:
  - `osEPiStartDma` is `0x80006F60` (stores its first argument at offset
    0x14 of the message and uses message types 15/16) and `osPiStartDma` is
    `0x8000BD80` (types 11/12, takes three arguments from the stack).
  - The VI setters were matched by the state bit and field each writes:
    `osViBlack` (bit 0x20), `osViSetEvent`, `osViSetMode` (state = 1),
    `osViSetSpecialFeatures`, `osViSetXScale` (bit 2), `osViSetYScale`
    (bit 4), `osViSwapBuffer` (bit 0x10).
  - `__osSetGlobalIntMask` (`0x8000CD00`) ORs into the global mask;
    `__osResetGlobalIntMask` (`0x8000CB10`) clears bits but keeps 0x401.
  - `osDpGetCounters` (`0x80006F00`) copies four DP registers to a buffer.

The Controller Pak and Rumble Pak code (`0x80007F50`-`0x8000BD80`) was
matched against `src/io/motor.c`, `contpfs.c` and the `pfs*.c` files:

- By argument count and the checks at the top of each function:
  `osPfsAllocateFile` (`0x80009640`, seven arguments), `osPfsFileState`
  (`0x8000A6C0`), `osPfsFreeBlocks` (`0x8000A900`), `osPfsInit`
  (`0x8000AC00`: gets SI access, queries pak status, then selects bank 0;
  this is the older `osPfsInit`, not `osPfsInitPak`, because it checks the
  ID area inline instead of calling `__osGetId`), `osPfsReadWriteFile`
  (`0x8000B7C0`, rejects sizes and offsets that are not multiples of 32),
  `osPfsFindFile` (`0x8000BBF0`).
- Their helpers by what they call: `__osPfsSelectBank`, `__osCheckId`,
  `__osGetId`, `__osCheckPackId`, `__osRepairPackId` (the only one that
  calls `osGetCount`), `__osPfsRWInode`, `osPfsChecker` with `corrupted`
  and `corrupted_init`, `__osContRamRead`/`Write`, the two CRC routines.
- `osMotorStop` (`0x80007F50`), `osMotorStart` (`0x80008110`) and
  `osMotorInit` (`0x800082D0`) have that order in the pre-2.0J branch of
  `motor.c`; Stop and Start have identical call lists, so their order in
  the source is the only evidence for which is which **(verify)**.

Main calls `osPfsInit`, `osPfsAllocateFile`, `osPfsFileState`,
`osPfsReadWriteFile` and `osPfsFindFile` directly, so the game can use a
Controller Pak. `osCartRomInit` (`0x8000BFF0`) and `osPfsIsPlug`
(`0x8000B4E0`) are not called by any `jal` **(verify)**.

Not libultra, also in boot: zlib inflate (`0x80001698`-`0x80004370`
region), `sprintf` and its helpers from `0x8000D3D0`, matrix helpers, and
the game's own loaders and file-table code (`0x80004550`-`0x80006100`).

The game does not link `osAiGetLength` (only three functions touch the AI
registers), `osViGetCurrentFramebuffer` (every small VI function is
accounted for above) or `osSpTaskYield` (`__osSpSetStatus` has two callers,
`osSpTaskLoad` and `osSpTaskStartGo`). Whether any EEPROM function is among
the unnamed SI users has not been checked; saves may instead go through
`osEPiStartDma` with a handle of the game's own (SRAM) **(verify)**.

### Things in the code that are not plain compiler output

- **Switch statements whose cases follow the return.** `0x800701D8` in main
  is a function whose jump table (44 entries at `0x800B96C8`) targets small
  blocks placed after its first `jr $ra`. splat split each block off as a
  function. `tools/find_jtbl_funcs.py` scans every jump-table dispatch in
  the ELF (387 found) for this and writes the real size to
  `config/symbol_addrs_jtbl.txt`; this is the only one that needed it.
- **PC-relative tables in the MusyX assembly.** The hand-written code at
  `0x800B62C0`-`0x800B68C0` reaches its constant tables with
  `bltzal $zero, <table>` followed by `addiu rX, $ra, <offset>`: the branch
  is never taken but still writes the return address. Six sites:
  `0x800B62D0`, `0x800B63DC`, `0x800B6694`, `0x800B66B8`, `0x800B66DC`,
  `0x800B6700`. The tables are at `0x800B63AC`, `0x800B6468`, `0x800B682C`,
  `0x800B6844`, `0x800B6854` and `0x800B686C` (checked: each `$ra` + offset
  lands on one). The same code calls its local subroutines with `bal`.
- **A routine in main's data.** `0x80135CB0` (7 instructions) is called by
  `jal` from MusyX code but lies in the data part of main. It loops over a
  range issuing `cache 0xD` (create dirty exclusive), nothing else.
- **Leftovers beside the entry code:** `0x800004F0` clears the CP0
  watchpoint registers (called from `boot_main`); `0x80000500` and
  `0x8000050C` read and write CP0 Count and are not called; `0x80000518`
  is the endless loop the idle thread ends in.
- **Functions hidden behind a function that never returns.** Five
  functions directly follow a loop with no `jr $ra` and are referenced only
  by a pointer in data, so splat had merged them into the loop:
  `0x80088724`, `0x8008BB10`, `0x8009C594` in main, `0x8015B0C8` in overlay
  3 and `0x8017B558` in overlay 5. The first showed up at run time as an
  indirect call to an unknown address; `tools/find_missed_funcs.py` found
  the rest by scanning data for pointers to stack-frame set-up
  instructions that follow an unconditional jump.

## RSP microcode

### Where it is

| Address | Size | What |
| --- | --- | --- |
| `0x80018A80` | 0xD0 | rspboot. Every task uses it as its boot microcode with size 0xD0. It is the stock one (read from its disassembly, made with RSPRecomp): `ucode_data_size` bytes of data to DMEM 0, 0xF80 bytes of text to IMEM `0x1080`, jump to `0x1080` |
| `0x80018B50`-`0x8001B740` | 0x2BF0 | graphics text, not referenced by address |
| `0x8001B740`-`0x8001F7C0` | 0x4080 | graphics text; S2DEX2 fifo starts here |
| `0x8001F7C0`-`0x800241E0` | 0x4A20 | graphics text; F3DEX2.Rej fifo starts here |
| `0x80031460`-`0x80031A20` | 0x5C0 | FMV task "resize", embedded between C functions in main |
| `0x800B2700`-`0x800B3640` | 0xF40 | audio microcode, embedded between C functions in main |
| `0x80184060`-`0x80184AC0` | 0xA60 | four FMV tasks at the end of overlay 2's text |

Main's first 0xB760 bytes are RSP text, not CPU code; C code starts at
`0x800241E0`. The embedded blobs were found because they contain RSP-only
instructions (vector unit and coprocessor 2 loads) and are pointed at by
task structures. They are declared as binary blobs in `config/splat.yaml`
so that nothing downstream tries to recompile them as CPU code.

### Graphics

Identification strings in main's data (expanded image, main offset in
brackets):

- `RSP SW Version: 2.0H, 02-12-97` [0xA22B0]
- `S2DEX 1.06` [0xA2979], `F3DEX 1.23` [0xA3240]
- `S2DEX fifo 2.06` [0xA2D38], `F3DEX fifo 2.06` [0xA38C8],
  `F3DEX.Rej fifo 2.06` [0xA3CE8], `F3DEX.Rej xbus 2.06` [0xA40F8],
  `S2DEX xbus 2.06` [0xA4508] (the 2.xx `F3DEX`/`S2DEX` strings are what
  Nintendo's F3DEX2/S2DEX2 report)

Only two text/data pairs are referenced by code:

- text `0x8001B740` + data `0x800BB680`: the S2DEX2 fifo string sits 0x138
  into that data block. Set at `0x80024D78` and `0x800255AC`.
- text `0x8001F7C0` + data `0x800BC630`: the F3DEX2.Rej fifo string sits
  0x138 into that data block. Set at `0x80025140`.

So the game renders with **F3DEX2.Rej** (3D) and **S2DEX2** (2D,
backgrounds, movies and text screens), both 2.06 fifo. Confirmed at run
time: during the opening screens the PC build receives four display lists
per frame at 60 frames per second, one with microcode `0x8001F7C0` and
three with `0x8001B740`, and no other graphics microcode. Whether the other
five are reachable some other way (for example the xbus variants through a
debug option; the strings `XBUS` and `FIFO` exist in main's rodata) is not
known **(verify)**. For the renderer this means F3DEX2-family display lists
plus S2DEX2 object/background commands; check rt64-3ds for both. Desktop
RT64 handles both: the opening screens and the title screen are drawn
correctly by the windowed PC build.

What the lists contain, counted by walking every display list in a
temporarily instrumented headless build, from a cold start to the first
room (150 s, about 6270 frames):

- A frame is four tasks, all with flags 6, in this order:

  | List | Starts in | |
  | --- | --- | --- |
  | `0x800C6378` | S2DEX2 | the depth image |
  | `0x800C69B8` | S2DEX2 | the picture, or a fill |
  | `0x800C56F8` | S2DEX2 | the scene: `G_LOAD_UCODE` with text `0x8001F7C0`, then F3DEX2.Rej |
  | `0x800C6058` | F3DEX2.Rej | the overlay: logo, menus, HUD, fades |

  **The F3DEX2.Rej task is the last of its frame, not the first.** It has no
  `G_SETCIMG` and draws into the buffer the three before it chose, and the
  buffer swap follows it. Counted in 11541 frames of two PC runs (220 s without
  input; a new game into the first room): every frame has this shape, except
  that each run begins with one overlay list alone. Rooms run at 30 frames a
  second, so there are two lists per retrace there, still four per frame.
- Opcodes 0x01-0x0B mean different things in the two microcodes, so an
  interpreter has to follow the switch.
- S2DEX2 drawing commands seen, all with whole-screen images: `G_BG_COPY`,
  `G_BG_1CYC`, and `G_OBJ_LOADTXTR` (only to load the 256-colour palette
  for the next `G_BG_1CYC`). No sprites or object rectangles, in the first
  room either (counted with the microcode switch followed).
- `G_BG_1CYC` draws 320x240 8-bit paletted pictures: text screens and
  the prologue's stills. They fade with the primitive colour's alpha. The
  prologue scrolls by moving the image pointer one line every 16 frames.
- `G_BG_COPY` is used as a memory copy, with source and destination both
  described as 512 pixels wide whatever the real width:

  | Source | Destination | What it is |
  | --- | --- | --- |
  | `0x801AF200` | the frame buffer, `0x8038F800` or `0x803DA800` | the background picture or movie frame |
  | `0x803B5000` | `0x80189A00`, which `G_SETZIMG` names as the depth buffer | a stored depth image |

  The real width comes with the `G_SETCIMG` after the picture's copy. Both
  copies are also made on the title screen, where the depth image is leftover
  data and nothing uses it: no draw of the title, its menus or the opening
  screens tests depth. In rooms the scene and the HUD do. So
  **rooms have a pre-rendered depth image** as well as a picture, and that
  is how characters pass behind scenery.
- The colour image is 356, 320 or 328 pixels wide depending on the screen;
  rooms use 328. The copies are 512x138 in rooms and 512x150 elsewhere.
- The picture changed 27 times in those 220 s. In rooms the depth image changes
  together with it.
- The game-over screen is an overlay of 256 textured quads over a black fill,
  placed with `G_MODIFYVTX` on the vertices' screen position (field 0x18). Found
  in a capture at 110 s of a new game without further input.
- The title's overlay has pieces of the logo and of a text beside the frame, at
  x = 320 and more. The scissor hides them.

### Audio

MusyX, first-generation task layout.

- The audio task is built at `0x800A2E40`: type 2, text `0x800B2700`, data
  `0x80136B50` (size 0x800).
- The data block has `0x00000001` at offset 0x10, which is the test
  mupen64plus-rsp-hle uses to select its MusyX v1 implementation
  (`hle.c`, `try_audio_task_detection`; that source lists this game).
- A string `N64 RSP mixer V1.1` is at `0x800BA688`.
- One task mixes 3 or 4 blocks of 192 samples, sometimes 5 or 6 (the task's
  `data_size` is their number). Each block's description at `data_ptr` starts with the
  number of voices as a halfword; descriptions are 0xA10 bytes apart (0x10
  plus 32 voices of 0x50). Counted on the PC: no voices in the opening
  screens, 10 to 20 in the intro movie, 24 to 28 in the first room.
- The driver thread (thread 0, entry `0x800A2560`, priority 122) is driven
  purely by the AI interrupt: it calls `osAiSetNextBuffer` with a fixed
  0x300 bytes (192 stereo frames), waits on queue `0x80143E60` for the
  `OS_EVENT_AI` message, and repeats. Nothing in the game calls
  `osAiGetLength` (no `jal` to it exists). Output rate is 22050 Hz
  (`osAiSetFrequency`), so the console delivers about 115 interrupts and
  buffers per second. The RSP mixing task runs about 30 times a second
  regardless. Counted on the PC build: 114.6 buffers per second once the
  event is sent at the console's rate; exactly 60 when it was sent once
  per retrace, and the sound crackled.
- What the microcode does is described below ("The MusyX task").
- Hand-written MIPS assembly for sample processing sits at the end of main's
  text (around `0x800B62C0`-`0x800B68C0`). It finds addresses near itself
  with `bltzal $zero` (never taken, but `$ra` is written) followed by an
  `addiu` from `$ra`. Read from the disassembly:
  - two of those addresses are data, read with `lb`: 8 bytes at
    `0x800B63AC` and 8 bytes at `0x800B6468`;
  - four are code: `0x800B682C`, `0x800B6844`, `0x800B6854` and
    `0x800B686C` are small subroutines (the first three end by branching
    into the fourth, which returns). `0x800B6788` receives one of the four
    in `$t3` and calls it eight times with `jalr`. They are first reached
    when a new game starts; treating them as data made the PC build stop
    there with "Failed to find function at 0x800B682C".

#### The MusyX task

Read from the disassembly of the microcode (`0x800B2700`), except where it
says "seen", which is from recording every task of three PC runs (title loop
of 260 s, new game to the first room, and the same with shooting; 17379
tasks). `src/game/musyx_native.cpp` does the same thing in C++.

A block's description. Offsets are in bytes, volumes 16.16, positions in
samples:

| Offset | |
| --- | --- |
| 0x00 | half: number of voices (not read by the microcode) |
| 0x02 | half: index of this block in the echo's delay line |
| 0x04 | word: bit i set: voice i of the block before has stopped |
| 0x08 | word: address of the state: 32 x 4 halves with each voice's last products, then 0x198 bytes carried from block to block (four 32-bit offsets, the surround bus, 4 samples of the echo's filter) |
| 0x0C | word: address of the echo's description, or 0 |
| 0x10 | voices, 0x50 bytes each |

A voice:

| Offset | |
| --- | --- |
| 0x00, 0x10 | 4 words each: volume and step per sample for left, right, surround and aux |
| 0x20, 0x22 | halves: fraction of the first position, pitch as 4.12 |
| 0x24, 0x30 | sample data and loop data: two addresses, two sizes (halves); the second part follows the first |
| 0x3C, 0x3D | bytes: ADPCM frames of each; 0 at 0x3C means plain 16-bit samples |
| 0x3E, 0x3F | bytes: samples to skip (bits 0-4) and whether the data starts with the second frame of a pair (bits 5-7) |
| 0x40 | word: address of 8 ADPCM predictors. For plain samples: half, their number, and half, whether there is loop data |
| 0x44 | word: address of the output, in the last voice only; that is also what ends the list |
| 0x48, 0x4A | halves: position of the end and where it continues; bit 15 at 0x4A: in the loop data |
| 0x4E | half: start position |

A block with no voices has size 0 at 0x2C of its first voice, and the output
address at 0x44.

For each block the microcode:

1. Adds the last products of voices that stopped to four offsets (one per
   bus) and multiplies those by 0xF850/0x10000. They are mixed in as
   constants, which turns the click of a stopped voice into a fade.
2. Starts left with the previous block's surround bus and right with its
   negative.
3. Decodes each voice's ADPCM into DMEM. It is N64 VADPCM of order 2 (8
   samples at a time, 32 per frame, residuals of 4 bits) in pairs of frames
   of 40 bytes: the first two samples of each frame uncompressed, then 16
   bytes for each. So every frame can be decoded without the one before.
4. Resamples it with a 4-point filter of 64 phases, and mixes it into the four
   buses with a volume that moves by a step each sample. Every product is
   rounded and every sum saturated on its own.
5. Echo: adds up delayed copies of the aux bus, adds the sum to left and right
   and, through a 4-point filter, to the aux bus, which goes into the delay
   line.
6. Adds the offsets and writes left and right interleaved.

Seen: 0 to 32 voices per block, up to 24 in the intro; nearly all ADPCM with
1 to 12 frames, plain samples 504 times in 296292; pitch 0.13 to 1.73; echo
always on with two taps over 3648 samples; surround used by 1 voice in 40. In
a new game a quarter of the voices have all volumes at 0.

### FMV

Five static task structures at `0x80133150`-`0x80133290` in main (type 1,
flags 4, rspboot, text size 0x1000, data size 0x80):

| Task struct | Text | Data | Sum of first 256 text bytes | mupen64plus-rsp-hle name |
| --- | --- | --- | --- | --- |
| `0x80133150` | `0x80184060` (ovl 2) | `0x80134298` | 0x39C1 | not recognised |
| `0x80133190` | `0x80184470` (ovl 2) | `0x80134298` | 0x3B44 | `decode_video_frame_task` |
| `0x801331D0` | `0x801847E0` (ovl 2) | `0x80134318` | 0x42E5 | not recognised |
| `0x80133210` | `0x80184970` (ovl 2) | `0x80134318` | 0x3D84 | `fill_video_double_buffer_task` |
| `0x80133250` | `0x80031460` (main) | `0x80134398` | 0x450F | `resize_bilinear_task` |

The sums are the identification method in mupen64plus-rsp-hle's `hle.c`;
three of our five match its Resident Evil 2 cases, implemented in its
`re2.c` (GPL-2.0-or-later). The other two have no HLE there and would need
recompiling or reverse engineering. The code that submits these tasks is at
`0x8009EA48`-`0x8009F278` in main.

What the PC build shows about them (headless run, tasks logged as they are
submitted):

- The "resize" task (`0x80031460`) is not only for movies: it is the first
  custom task the game runs, 18 times during the opening screens, six per
  call of `0x8009EF50`, which scales a picture in six strips.
- About 11 seconds in, the game maps overlay 3, then overlay 2, whose entry
  `0x80180CD0` is called through `overlay_load_and_call`. Overlay 2 submits
  `0x80184470` (decode video frame) three times and `0x80184970` (fill
  double buffer) twice and then waits in `0x8018152C`, calling `0x801806F4`
  in a loop: it is the movie player, and it is waiting for decoded data.
- All of these tasks have type 1 (`M_GFXTASK`) with flags 4 and a null data
  pointer, so a runtime that sorts tasks by type sends them to the
  renderer as display lists.

What the microcode itself shows (RSPRecomp output, and the values logged
when each task starts on the PC build):

- Sizes of the four in overlay 2, from where each `break` and the next
  entry sequence are: `0x80184060` 0x410, `0x80184470` 0x370,
  `0x801847E0` 0x190, `0x80184970` 0x150.
- All five read their arguments as words from the start of their data
  block (DMEM 0) and never look at `data_ptr`. They end by setting SP
  signal 2 and executing `break`.
- All five call their DMA routines with `bgezal`, and the resize task
  reads and writes the vector compare flags with `cfc2`/`ctc2`.
- "Decode video frame" is a colour conversion: it reads three planes and
  writes RGBA. For the intro movie its arguments are three RDRAM addresses
  (luma, two chroma), a destination, 0xF0 and 0x78 (240x120), 2, 0x3C
  (60 passes of two rows), `0x060013BF` and 0x840. The ninth is written to
  `SP_WR_LEN` as it is: 0x3C0 bytes per row, 2 rows, 0x60 bytes skipped
  after each row, which is a 240-pixel row of 32-bit pixels placed in a
  264-pixel-wide buffer (0x840, the tenth argument, is two such rows). So
  the microcode relies on the row count and skip fields of the SP DMA length
  register.
- The other two overlay 2 tasks (`0x80184060`, `0x801847E0`) are not
  submitted during the intro movie.

What the three tasks that run compute (read from the microcode; checked byte
for byte against it by `RE2_RSP_CHECK`, RECOMP_DESIGN section 5):

- **Decode video frame.** Arguments (words): luma, Cb, Cr, output, width,
  height (not used), row pairs per pass, passes, output DMA length, output
  step per pass; five colour factors at 0x40, and the chroma centre and
  limit at 0x50. Luma is full size, chroma half size both ways and not
  interpolated. R = f4 Y + f0 Cr, G = f4 Y - f1 Cr - f2 Cb, B = f4 Y + f3 Cb,
  with each product rounded down and the sums clamped to 0..255; the
  factors are 0.582 for luma and 0.701, 0.357, 0.172 and 0.886 for chroma,
  half of the usual ones, so luma 255 alone comes out as 148. Two oddities:
  - The game asks for two row pairs per pass, but the microcode loads and
    stores one. It computes the second from bytes that are not luma and
    never copies the result out: half its work is wasted, on the N64 too.
  - It loads twice the chroma it needs; the end of the Cr load lands in the
    output buffer, so the first 28 pixels of every even row have chroma
    bytes as alpha. Alpha is 0 elsewhere.
- **Fill double buffer.** Arguments: input, output, bytes per pass, rows per
  pass, passes, remaining rows (not used), DMA length and skip, step per
  pass; set up by `0x8009EC98`. Every output byte becomes the average of
  itself and the input byte, rounded down. The input is the frame just
  decoded and the output the other framebuffer, so what is shown between
  two decoded frames is presumably a blend of both **(verify)**.
- **Resize.** Arguments: input, output, output width, rows, x step, y step,
  output step, (not used), x start, y start; steps and positions are 16.16.
  Input is 24-bit, blue first, 320 pixels wide (built into the microcode);
  output 16-bit with alpha 1. Bilinear, with 14-bit weights and each of the
  four products rounded down, then rounded to 5 bits by adding 4. If a
  pixel differs from its left neighbour by less than a threshold (0x62) in
  all three channels, it adds the neighbour's low 3 bits instead: a dither
  against banding. `0x8009EF50` takes the threshold from a lookup
  (`0x80031A20`); it was 0, which switches this off, in every run whose
  arguments were logged.
  When scaling to 356 pixels the last ones are sampled past column 319: from
  the start of the next row and, for the lower row, from DMEM that already
  holds the start of the output row.
- None of these, nor MusyX, depends on what the previous task left in DMEM.

How a movie is driven (read from `0x8009F60C`, `0x8009F834`, `0x8009EC1C`
and overlay 2's `0x8018152C`):

- The scheduler thread calls `0x8009F60C` on every retrace while the word
  at `0x801344C0` is 3. It is a state machine (state copied from
  `0x801344C8` to `0x801344C4` on entry) that swaps the two movie
  framebuffers with `osViSwapBuffer`, counts frames at `0x801344D4` and
  queues the RSP tasks through `0x8009EC1C`, which sets the flag at
  `0x801344F4` to 1.
- When the scheduler gets the SP-done message for such a task it calls
  `0x8009F834`, which sends a message to queue `0x801344DC` (the movie
  player in thread 2 waits on it) if the flag is 1 and clears the flag.
- The states of a movie frame, one retrace each when nothing is late:
  1 waits for the decode and queues "fill double buffer" (flag 4);
  2 swaps the framebuffers; 3 does nothing during playback; 4 queues the
  next "decode video frame" (flag 1) if thread 2 has one ready (word at
  `0x801344D0`).
- State 1 waits for the flag in a loop (`0x8009F66C`) *on the scheduler
  thread itself*, the thread that would clear it. That only ends if the
  task finished before the retrace; on the N64 it always has. A host that
  takes longer than a frame over the decode hangs here, as the first run
  on an Old 3DS did.
- States 2 and 4 do not look at the flag, though state 4 needs the fill to
  be over: there is one slot for a queued task (`0x8006C044` stores the
  task at `0x80112778` and its state at `0x8011277C`), so queueing the
  decode during the fill overwrites both the slot and the flag, and the
  fill's SP-done message is then taken for the decode's. Seen on the PC
  with 60 ms added to every task and only state 1 made to wait: 260 fills
  but 4 decodes.
- Sounds: `0x801806F4` compares the frame counter `0x801344D4`, made
  even, with the frame of the next entry of two lists, and starts the sound
  only if they are *equal*. Thread 2 calls it once per decoded frame. If the
  decoding is slow the counter moves by 4 between some calls. The intro's
  sound is due at 188; on the Old 3DS the whole movie was silent, and on
  the PC the same happens with 50 ms added to each frame's decoding: the counter goes from 186 to 190. A hook makes a skipped frame
  count as reached (`src/game/movie.cpp`).
- The host therefore checks the flag before every state (RECOMP_DESIGN,
  section 7).
- Thread 2 (`0x8018152C`) reads and decodes the stream and follows the
  state word; it ends in the loop at `0x8018184C` above.

With input (PC build, `--press`): on the title screen Down and A choose
NEW GAME, then A three more times accepts NORMAL, LEON, a "VIOLENCE"
level and a "BLOOD COLOR" (the last two are this version's own options).
The game then shows a prologue of still pictures drawn with display lists
for about 55 seconds, loads overlay 2 again and plays the character's
intro movie with the same two RSP tasks, in two parts (overlay 2 is
inflated again between them), about 235 seconds in all. After it the
game inflates overlay 11 to slot B (`0x8016E880`, overlay table entry 39:
the first use of a second-address copy), then overlay 10 to slot C
(`0x8017B410`), restarts threads 5 and 4, and the first room is playable:
pre-rendered street background, Leon and zombies as 3D models, four
display lists per frame at 30 frames per second. With
no further input the zombies kill the player, "YOU DIED" is shown and the
game returns to the title screen. Seen in the windowed build; the
headless build maps the same overlays at the same times.

Timeline of a PC run with no input (headless, 4 MiB): opening screens
with four display lists per frame until 11 s; overlays 3 and 2 mapped;
intro movie from 11 s to 32 s (272 "decode video frame" and 270 "fill
double buffer" tasks, no display lists); four display lists per frame
again until 64 s, then the same at 30 frames per second; resize tasks at 74 s; at 86 s
overlay 2 is loaded again and a second movie starts. MusyX runs once per
retrace pair throughout (about 30 tasks per second). The loop goes on by
itself: on its third pass, between the second and the third movie, overlay
table entry 39 is mapped (the overlay of the first room, below slot C) for
some 25 s, on the PC and on the console. Between the first title screen and the
second movie the game plays a demo of itself: seen on the console, Leon walks
and moves statues with no input. The later stretch with entry 39 is probably
another one **(verify)**.

The video data itself: several large files in the file table begin with
`00 00 01 B3`, the MPEG-1/2 sequence header start code, followed by size
fields that read as 240x120 at 30 frames per second. So FMV is MPEG
video with RSP-assisted decoding, and overlay 2 is the movie player.

main also contains the IJG JPEG library (its message table and the
`Copyright (C) 1994, Thomas G. Lane` string are in rodata), a CPU decoder.

## Cartridge reads

Read from the disassembly; which threads ask was logged on the PC.

- `rom_read` (`0x800888EC`) only swaps its arguments and calls `0x80088764`
  (destination, cartridge offset, size), its only caller. That one splits the
  read into DMAs of 0x1000 bytes (`0x8012BAF0` = 1 switches the splitting on,
  `0x8012BAF4` is the size), starts each with `osPiStartDma` and blocks until it
  is complete, then calls `osYieldThread`. `0x8012BAF8` counts the reads in
  progress and `0x8012BAFC` the most there were at once; only a debug display
  reads that. Threads 1, 2, 4 and 5 were seen reading this way.
- MusyX gets a table of eight host functions (`0x8012BAC0`, copied to
  `0x80143FF0`). The fifth is `0x80088724` (list, count, queue): it runs a list
  of DMAs, 12 bytes per item (destination, cartridge offset, size), and sends a
  message to the queue at the end. MusyX's block handler (`0x800A48E4`, seen on
  thread 3) starts one list per run for the samples its voices need, and waits
  for the previous run's list before it does anything else. So samples are
  streamed from the cartridge all the time, and a late list delays the sound.
- Every DMA of both kinds completes into the queue `0x8012BD30`. Thread 9
  (`0x80088668`) takes the message: while a list is active (`0x8012BCB0`, one
  byte) it starts the list's next item or, after the last, sends the list's
  message; otherwise it passes the message on to `0x8012BCF8`, where all callers
  of `0x80088764` wait. It cannot tell a read's completion from a list's.
- Save data (`0x8009BF04`, `0x8009C0C4`) uses `osEPiStartDma` with a queue of
  its own (`0x80132140`) and waits for each transfer.

## Files on the cartridge

### File table

- Located through overlay table entry 67: the function at `0x80004954`
  calls the entry lookup with index 0x43, takes the address field
  (ROM 0xC8624), reads 0x28 bytes of header, then allocates and reads
  `count * 8 + 0x28` bytes.
- Header (0x28 bytes): `u32` slot count = 0x1F9B (8091); `u32` zero; 28
  bytes of build date text; `u32` 10.
- Then `count` entries of `u32` offset, `u32` stored size. Offsets are
  relative to the table start (ROM 0xC8624). An offset of `0xFFFFFFFF` is an
  empty slot (113 of them; 7978 files exist).
- The table ends at ROM 0xD8324, where the first file starts. File data runs
  to ROM 0x3FD0DF6; the rest of the cartridge is zero. Files are addressed
  by slot number; no names are stored.

### Per-file trailer

After each file's stored bytes, at the next even offset, are 8 bytes:
`u16` method, `u16` zero, `u32` unpacked size.

| Method | Files | Meaning | Checked how |
| --- | --- | --- | --- |
| 0x0001 | 2860 | stored | unpacked size equals stored size in all |
| 0x0010 | 4852 | zlib | all inflate to exactly the unpacked size |
| 0x0002 | 256 | unknown packing, small files (0x4F -> 0x50 typical) | sizes only **(verify)** |
| 0x0004 | 10 | unknown packing | sizes only **(verify)** |

The game-side code that reads the trailer and dispatches on the method has
not been located yet.

### Contents seen so far

From the first bytes of the unpacked data only:

- 1257 stored files are JFIF JPEG images (`FF D8 FF E0 .. "JFIF"`),
  almost certainly the pre-rendered backgrounds **(verify)**.
- MPEG video streams (see FMV).
- Slot 1983 is the largest file (9.0 MB, stored) and looks like 16-bit PCM
  sample data **(verify)**.

## Splitting and rebuilding

- `tools/decompress_rom.py` writes the expanded image and re-checks the
  overlay table facts above on each run.
- `config/splat.yaml` splits it: boot, the compressed region and the file
  area as binary, then main and 62 code segments (34 overlays plus the 28
  slot B copies).
- `tools/build_split.sh` reassembles and links everything and compares.

Result: the rebuilt image is identical to the expanded image, and its first
64 MiB has the cartridge SHA-1. That proves every code segment disassembles
and relinks byte-exactly at the addresses above.

What this does not do: regenerate the compressed blobs from the rebuilt
code. The cartridge region still takes ROM 0x14420-0xC8624 as an opaque
binary. Closing that loop needs a deflate implementation that reproduces the
original output (see Compression); it is not needed for recompilation.

Known weak spots in the split:

- Overlay text/data boundaries are a heuristic (end of the last function
  return). Everything after is treated as data; rodata and BSS inside
  overlays are not separated.
- main's rodata/data is one block from `0x800B68C0`; splat suggests many
  file splits that have not been applied.
- Outside libultra (see the function map above) almost no function is
  named.
