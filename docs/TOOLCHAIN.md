# Toolchain

Run `tools/check_env.sh` to see what is present. Development happens on Linux
(Ubuntu 24.04 under WSL2 is the reference machine).

## Host tools

```sh
sudo apt install build-essential git cmake ninja-build clang lld llvm \
                 python3 python3-pip ccache binutils-mips-linux-gnu
```

- `clang` + `ld.lld`: compile and link MIPS patch code that N64Recomp consumes.
- `binutils-mips-linux-gnu`: assemble the splat disassembly into the ELF that
  N64Recomp needs for symbol metadata.
- `llvm`: provides `llvm-objdump` and friends (optional, convenient).

## devkitPro (3DS)

Install devkitPro pacman following <https://devkitpro.org/wiki/Getting_Started>,
then:

```sh
sudo dkp-pacman -S 3ds-dev
```

`DEVKITPRO=/opt/devkitpro` and `DEVKITARM=/opt/devkitpro/devkitARM` must be
exported. Reference versions: devkitARM r68, libctru 2.7.1, citro3d 1.7.1.

## CIA packaging: makerom and bannertool

These are not in devkitPro's repositories. A CIA build matters on Old 3DS
because an installed title can request more memory than the 64 MB a `.3dsx`
gets from the Homebrew Launcher.

- **makerom**: prebuilt binaries at
  <https://github.com/3DSGuy/Project_CTR/releases>. Unzip and put `makerom` on
  your `PATH` (for example `~/.local/bin`).
- **bannertool**: the original repository is gone; build a maintained fork
  from source (for example <https://github.com/carstene1ns/3ds-bannertool>,
  CMake) and put the binary on your `PATH`.

## splat (ROM splitting / disassembly)

```sh
uv tool install 'splat64[mips]'      # or: pipx install 'splat64[mips]'
```

## N64Recomp and N64ModernRuntime

Both are git submodules under `lib/`. After cloning:

```sh
git submodule update --init --recursive
tools/build_host_tools.sh      # -> build/N64Recomp/{N64Recomp,RSPRecomp}
```

N64Recomp needs CMake 3.20+ and a C++20 compiler, both covered above. The
submodules are pinned and nothing inside them is edited. Changes are kept
as patch files: `tools/build_host_tools.sh` copies `lib/N64Recomp` to
`build/N64Recomp-src/` with `rsync`, applies `patches/N64Recomp/*.patch`
to the copy with `patch`, and builds from the copy. The one patch so far
teaches RSPRecomp `bgezal`, `bltzal`, `cfc2` and `ctc2` and makes an
unknown instruction an error. Patch files are stored with `-text` in
`.gitattributes` because the patched source has CRLF line endings.

## Recompiling the game code

```sh
tools/build_split.sh    # ROM -> build/re2.elf (must print two ok: lines)
tools/recompile.sh      # build/re2.elf -> generated/funcs/*.c
tools/recompile_rsp.sh  # expanded image -> generated/rsp/*.cpp
```

`tools/recompile.sh` runs N64Recomp with `config/re2.us.rev1.toml` and
fails if any RSP microcode blob was translated as CPU code or if the
recompiler had to guess a function boundary. After changing how functions
are split, run `tools/find_jtbl_funcs.py` and both scripts again.

`tools/recompile_rsp.sh` runs RSPRecomp once per `config/rsp/*.toml`
(MusyX and the five movie/image tasks) and fails if the tool prints
anything or a result does not contain exactly one `break`.

## Desktop build (Phase 2)

```sh
tools/build_pc.sh                  # -> build/pc/ink-ribbon-headless and build/pc/ink-ribbon
tools/build_pc.sh --headless-only  # -> build/pc/ink-ribbon-headless only
build/pc/ink-ribbon-headless rom/baserom.us.rev1.z64 --seconds 10
build/pc/ink-ribbon rom/baserom.us.rev1.z64
```

CMake + Ninja + clang. Both executables contain recompiled game code and
must not be distributed. They copy the ROM into `build/pc/userdata/` (the
runtime's own store) on first run.

`ink-ribbon-headless` needs only what is listed under Host tools. Options:
`--seconds N` stops after N seconds (default 10) and prints a summary, how
often each RSP microcode ran, the last recompiled functions entered and
each game thread's host stack; `--mem 8` reports an Expansion Pak (default
is 4 MiB); `--verbose` logs every display list, overlay change and the
first runs of each RSP microcode; `--trace-sched` logs every message the
game's scheduler thread receives and every RSP task it starts, with a
millisecond time. `-DRE2_TRACE=OFF` (passed through `tools/build_pc.sh`)
removes the per-function trace hook.

`ink-ribbon` is the same game with a window: RT64 (`lib/rt64`, the commit
Zelda64Recomp's `dev` branch pins) for video and SDL2 for the window,
keyboard/controller and audio output. It takes the same options;
`--seconds` is off unless given. It additionally needs:

```sh
sudo apt install libsdl2-dev libgtk-3-dev libvulkan-dev vulkan-tools
```

and a Vulkan device, which RT64 picks by itself; the executable prints
the device name at start. **On the reference machine (WSL2) the only
Vulkan device is Mesa's `llvmpipe`, a CPU rasteriser**: `vulkaninfo
--summary` lists nothing else, and there is no ICD for the NVIDIA GPU that
`nvidia-smi` sees. RT64 runs on it and the picture is right, but nothing
measured there says anything about a GPU. Getting a GPU device into WSL
needs Mesa's `dzn` (Vulkan on D3D12) driver, which the Ubuntu 24.04 Mesa
packages do not ship **(verify before relying on it)**.

Two patch files are applied to build-time copies of runtime sources, never
to the submodules: `patches/N64Recomp/` by `tools/build_host_tools.sh`
(above), and `patches/N64ModernRuntime/` by the CMake build, which patches
a copy of `librecomp/rsp_vu_impl.hpp` in `build/pc/` and puts it first in
the include path of the recompiled microcode. That patch makes the `LUV`,
`LHV` and `LFV` vector loads read bytes as unsigned.

`--press SCRIPT` (both executables) feeds controller input from a script:
a comma-separated list of `TIME:BUTTON[+BUTTON...][:FRAMES]`, with `TIME`
in seconds of game time (retraces / 60) and `FRAMES` defaulting to 6.
`--press "45:down,47:a,50:a,53:a,56:a,59:a"` goes from a cold start
through the title menus into a new game as Leon. Button names are in
`src/main/host.hpp`.

`RE2_DUMP_TASK=<run>:<directory>` in the environment makes either
executable write the memory around the address arguments of run number
`<run>` of each RSP task to files in `<directory>`, for looking at a movie
frame outside the game. Those files are game data; keep them out of the
repository.

`RE2_RSP_DELAY=<ms>[:<ms>]` in the environment makes every movie/image
task, and with the second number every audio task, take that much longer,
to see on the PC what a host as slow as the Old 3DS does to the game. The
final report prints how long each microcode took.

`RE2_ROM_DELAY=<ms>[:<worst ms>]` with `--stream` makes the game wait that long
whenever the 3DS's cache would have had to read the SD card, and the second
number every eighth time; `35:130` is what the Old 3DS XL takes. The report
counts reads and waits per game thread, and the headless build says how often
its audio output ran dry (with `--verbose` also when).

`RE2_RSP_CHECK=1` compares the native versions of the RSP tasks with the
recompiled microcode, byte for byte, before each task runs
(RECOMP_DESIGN section 5). Run it after any change to
`src/game/rsp_native.cpp` or `src/game/musyx_native.cpp`; the report must end with
`[check] ok: 0 differences`. `RE2_RSP=recompiled` makes the game itself use the
microcode. With `--verbose` some runs of the native tasks log a hash of their
output, to compare with the console's `log.txt`; MusyX logs hashes per block
(`RE2_MUSYX_HASHES=1`: of every task), see RECOMP_DESIGN section 5.

## 3DS build (Phase 3)

```sh
git submodule update --init --recursive
tools/build_3ds.sh      # -> build/3ds/ink-ribbon.3dsx
```

Needs devkitPro and the same `generated/` as the PC build. The first build
takes about a minute, later ones seconds (`ccache`). The `.3dsx` contains
recompiled game code: never commit or distribute it.

The script exports the pinned commits of `lib/N64ModernRuntime` and
`lib/rt64-3ds` to `build/3ds/src/` and patches the copies: first rt64-3ds's
own series for the runtime (`lib/rt64-3ds/nmr-patches/`, 57 of its 58
patches), then `patches/N64ModernRuntime/`, then `patches/rt64-3ds/` if it
exists. It does so again only when a commit, a patch or the script changes.
`platform/3ds/CMakeLists.txt` builds from there. Why, and what is in the
series: ARCHITECTURE.md, "The 3DS port".

`tools/build_pc.sh --3ds-runtime` builds the headless PC executable on that
same patched runtime, into `build/pc-3dsrt/`. If something fails on the
console, try it there first. It also takes `--stream`, which reads the ROM
from the file on demand like the 3DS and reports how often caches of several
sizes would have had to wait for the SD card. Runs in parallel need separate
working directories: each one keeps its ROM copy under
`./build/pc/userdata/`.

`tools/build_pc.sh --3ds-preempt` is that build with preemption at every
event, into `build/pc-3dspre/`: what the console does with `audio_mode=2` and
`dbg_preempt_audio_ms=1000` in `settings.ini`.

### Display lists on the PC

The renderer of the 3DS build needs the console, but what it reads from the
display lists can be tried on the PC (`src/main/list_tools.hpp`):

```sh
# Runs the 3DS renderer's interpreter on every list of a run; the last line of
# the report must start with "[lists] ok". With a directory and times it also
# draws those frames with rt64-3ds's reference renderer.
RE2_LIST_CHECK=1 build/pc-3dsrt/ink-ribbon-headless ROM --seconds 90
RE2_LIST_CHECK="DIR,36,75" build/pc-3dsrt/ink-ribbon-headless ROM --seconds 90
# Captures lists with the game's memory, then draws one frame from them again
# and again, for work on the interpreter (with AddressSanitizer).
RE2_CAPTURE="DIR,38" build/pc-3dsrt/ink-ribbon-headless ROM --seconds 40
tools/dl_replay.sh OUT.ppm DIR/t038.0_0[0-3].bin
```

The reference renderer draws what the N64 would from what the interpreter
understood. It says nothing about the PICA200, textures in VRAM or speed. All
these files are game data: keep them out of the repository.

### Files on the SD card

All in `sdmc:/3ds/ink-ribbon/`:

| File | |
| --- | --- |
| `ink-ribbon.3dsx` | only if started from the card instead of with `3dslink` |
| `re2.n64.us.1.1.z64` | the ROM. Any file name works the first time: it is found by its hash and renamed. The whole file is hashed at every start |
| `log.txt`, `log.prev.txt` | the log of this run and of the one before. rt64-3ds kept it open for the whole run, and after the first long run it was not on the card; `patches/rt64-3ds/0001-*` closes it every 2 seconds and at exit, which fixed it |
| `status.txt` | what the game is doing (retraces, tasks, audio level, running function, what each thread waits on, average and longest time of each RSP microcode), from `platform/3ds/status_3ds.cpp`; also on the touch screen. Independent of `log.txt` and closed after every line, so it survives a freeze. Lines about something the game did are written up to a second later, by the reporting thread |
| `settings.ini` | written by the touch-screen menu |
| `RECOMPRSP.TXT` | if a file of this name exists, movies, pictures and sound use the recompiled microcode instead of the native versions: about 120 ms per task, and up to 280 for sound |
| `NULLGFX.TXT` | if a file of this name exists, display lists are accepted and not drawn. For telling a CPU problem from a renderer problem |

### Sending builds and fetching logs

`tools/console.py` does both. Put the console's address in `.3ds.local`
(ignored by git) or in `$RE2_3DS_IP`, as `address` or `address:ftp port`; the
port defaults to 5000, ftpd's. Every command waits up to 300 s for the console
(`--wait S`, before the command's name), so it can be started first.

```sh
tools/console.py send        # build/3ds/ink-ribbon.3dsx, which then starts
tools/console.py fetch       # the logs -> logs/<build id>/
tools/console.py show        # the files on the card and the settings
tools/console.py set settings.ini audio_mode=2 dbg_preempt_audio_ms=1000
tools/console.py set NULLGFX.TXT         # or RECOMPRSP.TXT
tools/console.py unset NULLGFX.TXT       # or RECOMPRSP.TXT, settings.ini
# A whole test, started once:
tools/console.py --wait 3600 send && sleep 20 && tools/console.py --wait 7200 fetch
```

On the console, with ftpd installed in the HOME Menu:

1. Homebrew Launcher, **Y**: receives the build and starts it. The time since
   then is at the top right of the touch screen.
2. **HOME**, **X**: quits, back to the Homebrew Launcher.
3. **HOME**, open **ftpd**: the logs are fetched.
4. **START** in ftpd: back to the HOME Menu, for the next build.

`send` needs the launcher, the other commands need ftpd.

- `set settings.ini` replaces the whole file and prints what it was.
- `fetch` takes the build id from the first lines of the logs themselves and
  compares it with the build sent last (or `--expect ID`). A second run of the
  same build becomes `log-2.txt` and `status-2.txt`; no file is ever replaced.
  `log.prev.txt` is filed as the `log.txt` of its own build, unless we have it.
- It also fetches the screenshots that holding **SELECT** for a second saves on
  the console, into the directory of the build sent last.
- It ends with `ok:` and status 0 only for new logs of the expected build.
  Otherwise it says `MISSING`, `EMPTY`, `NO BUILD ID` (1), `OTHER BUILD`,
  `MIXED` (2) or `NOTHING NEW` (3).
- "complete up to the exit" does not exclude a crash on the way out, which
  comes after the log's last line. Only the console's screen shows that.
- The script writes and deletes nothing on the card but the three settings
  files and `ink-ribbon.3dsx`.

**Do not download logs with Windows Explorer.** It keeps FTP files in the
Internet cache (`%LOCALAPPDATA%\Microsoft\Windows\INetCache\IE`) and hands out
that copy again without asking the server. On 2026-12-22 it returned the logs
of `a0e3945`, cached at 13:10, for the rest of the day, while the card already
had those of `c6114ee` and `73b307a`; the hashes of the cached files and the
downloads are the same.

Why not `3dslink`: the launcher stores what it receives at `sdmc:/3ds/` plus
the name it is given, and `3dslink` only gives a bare file name. That leaves a
second copy, `sdmc:/3ds/ink-ribbon.3dsx`, and an old one in the directory.
`console.py` speaks the same protocol and gives the name with its directory.

## Size of the code on the 3DS

```sh
tools/measure_arm_size.sh                       # -O2 and -Os
tools/measure_arm_size.sh O2-gpr32 Os-gpr32     # see the script for the names
```

Compiles `generated/` with devkitARM into `build/arm-size/` and prints the
size of the resident code, the overlays and the slot B copies. About 30 s
per configuration the first time, seconds after that if `ccache` is
installed. It needs a checkout of rt64-3ds for the patches that make
`recomp.h` compile on a 32-bit target: `lib/rt64-3ds`, or `RT64_3DS=<path>`.

## Testing

- **Real hardware (authoritative):** Old 3DS XL with Luma3DS, with
  `tools/console.py` ("Sending builds and fetching logs" above). For other
  programs, such as the smoke test: Homebrew Launcher, Y, then
  `3dslink -a <3ds-ip-address> <file>.3dsx`. Under WSL2 the automatic
  discovery broadcast does not reach the LAN, so always pass `-a`. Receiving stdout back from the console (`3dslink -s`)
  needs inbound connections to WSL, which requires mirrored networking mode
  or a Windows port forward.
- **Smoke test:** `tools/hello3ds/build.sh` builds
  `build/hello3ds/hello3ds.3dsx`, a libctru program that only opens the log
  and prints the console model and memory. Use it to check the toolchain and
  the `3dslink` path after any environment change.
- **Log file:** anything using `platform/3ds/log.c` writes
  `sdmc:/3ds/ink-ribbon/log.txt` and keeps the previous run as
  `log.prev.txt`. `tools/console.py fetch` copies the logs into `logs/`
  (git-ignored). Lines are flushed one by one, so do not log from
  per-frame code.
- **Crash dumps:** enable Luma3DS exception handlers (hold Select on boot);
  dumps land in `sdmc:/luma/dumps/arm11/` and can be decoded against the ELF.
- **Emulator (fast iteration only):** Azahar, installed on the Windows side.
  It is far faster and more forgiving than an Old 3DS; never treat it as
  evidence of performance or of PICA200 correctness.
