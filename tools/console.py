#!/usr/bin/env python3
"""Send a build to the 3DS, fetch its logs, change its settings files.

    tools/console.py send [FILE.3dsx]     needs the Homebrew Launcher, Y pressed
    tools/console.py fetch [--expect ID]  needs ftpd open on the console
    tools/console.py show                 needs ftpd: what is on the card
    tools/console.py set settings.ini audio_mode=2 dbg_preempt_audio_ms=1000
    tools/console.py set NULLGFX.TXT      (or RECOMPRSP.TXT)
    tools/console.py unset NULLGFX.TXT    (or RECOMPRSP.TXT, settings.ini)

Every command waits for the console, so it can be started first. The
console's address comes from $RE2_3DS_IP or from the ignored file .3ds.local,
as "address" or "address:ftp port" (default 5000). See docs/TOOLCHAIN.md,
"Sending builds and fetching logs".

fetch files each log under the build id written in it, logs/<build id>/, and
never replaces a file. Exit status: 0 new logs of the expected build, 1 error
or logs missing, 2 logs of another build, 3 nothing we did not have already.
"""
import argparse
import ftplib
import hashlib
import io
import os
import re
import socket
import struct
import subprocess
import sys
import time
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
LOGS = ROOT / "logs"
BUILD = ROOT / "build/3ds/ink-ribbon.3dsx"
LAST_SENT = ROOT / "build/3ds/last-sent.txt"
ADDRESS_FILE = ROOT / ".3ds.local"

CARD_DIR = "/3ds/ink-ribbon"
# The only files this script writes or deletes on the card, besides the
# .3dsx. The ROM and the saves are in the same directory.
SETTINGS = "settings.ini"
MARKERS = ("NULLGFX.TXT", "RECOMPRSP.TXT")
CHANGEABLE = (SETTINGS, *MARKERS)

# The Homebrew Launcher's network loader (3ds-hbmenu, source/ui/netloader.c).
# It stores the file at sdmc:/3ds/ plus the name it is given. 3dslink can only
# give a bare file name, which leaves a second copy beside the directory.
LOADER_PORT = 17491
LOADER_NAME = b"ink-ribbon/ink-ribbon.3dsx"

BUILD_ID = rb"ink-ribbon ((?:[\w.-]+-g)?[0-9a-f]{7,40}(?:-dirty)?)"


def fail(message: str) -> None:
    sys.exit(f"error: {message}")


def address() -> tuple[str, int]:
    text = os.environ.get("RE2_3DS_IP", "")
    if not text and ADDRESS_FILE.exists():
        text = ADDRESS_FILE.read_text()
    if not text.strip():
        fail(f"put the 3DS's IP address in {ADDRESS_FILE.name} (ignored by git) or in $RE2_3DS_IP")
    host, _, port = text.strip().partition(":")
    return host, int(port or 5000)


def wait_for(connect, what: str, seconds: int):
    """Calls connect() until it works. Its connection is the one that gets
    used: the launcher takes a single one, so a probe would spend it."""
    end = time.monotonic() + seconds
    told = False
    while True:
        try:
            return connect()
        except (OSError, EOFError) as e:
            if time.monotonic() >= end:
                fail(f"no answer from the 3DS after {seconds} s ({e}); {what}")
            if not told:
                print(f"waiting for the 3DS: {what}", flush=True)
                told = True
            time.sleep(1)


# --- send --------------------------------------------------------------------

def build_id_of(image: bytes) -> str:
    m = re.search(BUILD_ID + rb"\0", image)
    if not m:
        fail("no ink-ribbon build id in this file")
    return m[1].decode()


def receive_int(s: socket.socket) -> int:
    data = b""
    while len(data) < 4:
        part = s.recv(4 - len(data))
        if not part:
            fail("the Homebrew Launcher closed the connection")
        data += part
    return struct.unpack("<i", data)[0]


def send(args) -> int:
    path = Path(args.file) if args.file else BUILD
    if not path.exists():
        fail(f"{path} does not exist; run tools/build_3ds.sh")
    image = path.read_bytes()
    if image[:4] != b"3DSX":
        fail(f"{path} is not a .3dsx")
    build = build_id_of(image)
    head = subprocess.run(["git", "describe", "--always", "--dirty"], cwd=ROOT,
                          capture_output=True, text=True).stdout.strip()
    print(f"build {build}, {len(image)} bytes")
    if build != head:
        print(f"NOTE: the source tree is at {head}; tools/build_3ds.sh builds it")

    host, _ = address()
    s = wait_for(lambda: socket.create_connection((host, LOADER_PORT), timeout=5),
                 "open the Homebrew Launcher and press Y", args.wait)
    with s:
        s.settimeout(60)
        start = time.monotonic()
        s.sendall(struct.pack("<i", len(LOADER_NAME)) + LOADER_NAME + struct.pack("<i", len(image)))
        if receive_int(s) != 0:
            fail("the Homebrew Launcher could not create the file on the card")
        packer = zlib.compressobj()
        sent = 0
        for at in range(0, len(image), 16384):
            block = packer.compress(image[at:at + 16384])
            if at + 16384 >= len(image):
                block += packer.flush()
            # The launcher's buffer takes chunks of at most 16 KiB.
            for i in range(0, len(block), 16384):
                chunk = block[i:i + 16384]
                s.sendall(struct.pack("<i", len(chunk)) + chunk)
                sent += len(chunk)
            if sys.stdout.isatty():
                print(f"\rsending {min(at + 16384, len(image)) * 100 // len(image)}%", end="", flush=True)
        if sys.stdout.isatty():
            print()
        if receive_int(s) != 0:
            fail("the Homebrew Launcher reported an error")
        argv = b"sdmc:/3ds/" + LOADER_NAME + b"\0"
        s.sendall(struct.pack("<i", len(argv)) + argv)
    LAST_SENT.parent.mkdir(parents=True, exist_ok=True)
    LAST_SENT.write_text(build + "\n")
    print(f"ok: {build} sent in {time.monotonic() - start:.0f} s ({sent} bytes compressed); it starts by itself")
    return 0


# --- the card, over FTP --------------------------------------------------------

def open_card(args) -> ftplib.FTP:
    host, port = address()

    def connect():
        ftp = ftplib.FTP(timeout=20)
        ftp.connect(host, port, timeout=5)
        ftp.login()
        return ftp
    return wait_for(connect, "open ftpd", args.wait)


def listing(ftp: ftplib.FTP) -> dict[str, dict]:
    return {name: facts for name, facts in ftp.mlsd(CARD_DIR) if facts.get("type") == "file"}


def read_card(ftp: ftplib.FTP, name: str, size: int) -> bytes:
    data = io.BytesIO()
    ftp.retrbinary(f"RETR {CARD_DIR}/{name}", data.write)
    if data.tell() != size:
        fail(f"{name}: got {data.tell()} bytes of {size}; run it again")
    return data.getvalue()


def fetch_screenshots(ftp: ftplib.FTP, folder: Path) -> None:
    """The pictures SELECT, held for a second, saves on the console. Their
    names have a number and the time, so one we have is not fetched again."""
    try:
        # Bare file names only: they become paths here.
        names = [(n, f) for n, f in ftp.mlsd(f"{CARD_DIR}/screenshots")
                 if f.get("type") == "file" and re.fullmatch(r"[\w-][\w.-]*\.bmp", n, re.ASCII | re.IGNORECASE)]
    except ftplib.error_perm:
        return      # no screenshot has been taken
    have = {p.name for p in LOGS.glob("*/*.bmp")}
    for name, facts in sorted(names):
        if name in have:
            continue
        data = read_card(ftp, f"screenshots/{name}", int(facts["size"]))
        folder.mkdir(parents=True, exist_ok=True)
        with open(folder / name, "xb") as f:    # never replaces a file
            f.write(data)
        print(f"  screenshot -> {(folder / name).relative_to(ROOT)}")


def written(facts: dict) -> str:
    m = re.match(r"(\d{4})(\d\d)(\d\d)(\d\d)(\d\d)(\d\d)", facts.get("modify", ""))
    return "{}-{}-{} {}:{}:{}".format(*m.groups()) if m else "at an unknown time"


# --- fetch ---------------------------------------------------------------------

def log_id(data: bytes) -> str:
    """The build id in the first lines of a log.txt or status.txt."""
    m = re.search(BUILD_ID + rb"\b", b"\n".join(data.split(b"\n")[:5]))
    return m[1].decode() if m else "unknown"


def describe_run(name: str, data: bytes) -> str:
    if name == "status.txt":
        times = re.findall(rb"^\[ *(\d+)\.\d+\]", data, re.M)
        return f"ran {int(times[-1])} s" if times else "no times in it"
    # The log's last line comes before the program's last steps, so a crash on
    # the way out can follow it (c6114ee did that): only the console shows it.
    return "complete up to the exit" if b"save thread done" in data[-2000:] else "STOPS before the exit"


def known_logs(logs: Path) -> dict[str, Path]:
    return {hashlib.sha256(p.read_bytes()).hexdigest(): p
            for p in sorted(logs.rglob("*.txt")) if p.is_file()}


def numbered(name: str, n: int) -> str:
    return name if n == 1 else name.replace(".txt", f"-{n}.txt")


def file_logs(files: dict[str, bytes], expected: str | None, logs: Path) -> int:
    """Files what was on the card: {name: contents}. Returns the exit status."""
    known = known_logs(logs)
    problems, new_run = [], False
    ids = {name: log_id(data) for name, data in files.items()}

    for name in ("log.txt", "status.txt"):
        if name not in files:
            problems.append(f"MISSING: {name} is not on the card")
        elif not files[name]:
            problems.append(f"EMPTY: {name} has 0 bytes")
        elif ids[name] == "unknown":
            problems.append(f"NO BUILD ID in the first lines of {name}")
    missing = bool(problems)

    # The older run first, so that the numbers of one build's runs are in
    # order. log.txt and status.txt of one run get the same number.
    for group in (["log.prev.txt"], ["log.txt", "status.txt"]):
        fresh = []
        for name in group:
            if not files.get(name):
                continue
            digest = hashlib.sha256(files[name]).hexdigest()
            if digest in known:
                print(f"  {name:13} {ids[name]}: already have it, {known[digest].relative_to(logs.parent)}")
            else:
                fresh.append(name)
                known[digest] = logs
        for build in dict.fromkeys(ids[name] for name in fresh):
            directory = logs / build
            directory.mkdir(parents=True, exist_ok=True)
            n = 1
            while any((directory / numbered(f, n)).exists() for f in ("log.txt", "status.txt")):
                n += 1
            for name in (f for f in fresh if ids[f] == build):
                # log.prev.txt is the log.txt of an earlier run.
                target = directory / numbered(name.replace(".prev", ""), n)
                with open(target, "xb") as f:       # x: never replaces a file
                    f.write(files[name])
                print(f"  {name:13} {build}: NEW, {target.relative_to(logs.parent)}"
                      f" ({len(files[name])} bytes, {describe_run(name, files[name])})")
                new_run |= name != "log.prev.txt"

    current = {ids[name] for name in ("log.txt", "status.txt") if files.get(name)}
    if len(current - {"unknown"}) > 1:
        problems.append(f"MIXED: log.txt is from {ids['log.txt']} but status.txt from {ids['status.txt']}:"
                        " the last run stopped before it opened its log")
    wrong = expected is not None and bool(current) and current != {expected}
    if wrong:
        problems.append(f"OTHER BUILD: expected {expected}, the card has {', '.join(sorted(current))}")
    if current and not new_run:
        problems.append("NOTHING NEW: the last run's logs are identical to files we already have")

    for p in problems:
        print(p)
    if missing:
        return 1
    if wrong or len(current) > 1:
        return 2
    if not new_run:
        return 3
    print(f"ok: new logs of {current.pop()}")
    return 0


def fetch(args) -> int:
    expected = args.expect
    if expected is None and LAST_SENT.exists():
        expected = LAST_SENT.read_text().strip()
    print(f"expecting build {expected}" if expected else "no build was sent from here yet; use --expect to check the id")
    with open_card(args) as ftp:
        on_card = listing(ftp)
        files = {}
        for name in ("log.prev.txt", "log.txt", "status.txt"):
            if name in on_card:
                files[name] = read_card(ftp, name, int(on_card[name]["size"]))
                print(f"  {name:13} on the card: {len(files[name])} bytes, written {written(on_card[name])} (3DS clock)")
        try:
            fetch_screenshots(ftp, LOGS / (expected or "screenshots"))
        except (OSError, EOFError, ftplib.Error, SystemExit) as e:
            print(f"  screenshots not fetched: {e}")      # the logs matter more
    return file_logs(files, expected, LOGS)


# --- settings ------------------------------------------------------------------

def show(args) -> int:
    with open_card(args) as ftp:
        on_card = listing(ftp)
        for name, facts in sorted(on_card.items()):
            print(f"{int(facts['size']):>10}  {written(facts)}  {name}")
        for name in MARKERS:
            print(f"{name}: {'present' if name in on_card else 'absent'}")
        if SETTINGS in on_card:
            print(f"{SETTINGS}:")
            text = read_card(ftp, SETTINGS, int(on_card[SETTINGS]["size"])).decode(errors="replace")
            print("".join(f"  {line}\n" for line in text.splitlines()), end="")
        else:
            print(f"{SETTINGS}: absent (defaults)")
    return 0


def change(args) -> int:
    name = args.name
    assert name in CHANGEABLE
    pairs = getattr(args, "pairs", [])
    if args.command == "set":
        if name == SETTINGS and not pairs:
            fail(f"give the whole contents of {SETTINGS} as key=value ...")
        if name != SETTINGS and pairs:
            fail(f"{name} has no contents")
        for pair in pairs:
            if not re.fullmatch(r"\w+=-?\d+", pair):
                fail(f"not key=number: {pair}")
    with open_card(args) as ftp:
        on_card = listing(ftp)
        if name == SETTINGS and name in on_card:
            old = read_card(ftp, name, int(on_card[name]["size"])).decode(errors="replace")
            print(f"{name} was: {' '.join(old.split())}")
        if args.command == "set":
            data = "".join(f"{pair}\n" for pair in pairs).encode()
            ftp.storbinary(f"STOR {CARD_DIR}/{name}", io.BytesIO(data))
        elif name in on_card:
            ftp.delete(f"{CARD_DIR}/{name}")
        after = listing(ftp)
        if args.command == "set":
            if name not in after or read_card(ftp, name, int(after[name]["size"])) != data:
                fail(f"{name} is not on the card as written")
            print(f"ok: {name} set" + (f": {' '.join(pairs)}" if pairs else ""))
        else:
            if name in after:
                fail(f"{name} is still on the card")
            print(f"ok: {name} removed" if name in on_card else f"ok: {name} was not there")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--wait", type=int, default=300, metavar="S",
                        help="give up after this many seconds without the console (default 300)")
    commands = parser.add_subparsers(dest="command", required=True)
    p = commands.add_parser("send", help="send a build to the Homebrew Launcher, which starts it")
    p.add_argument("file", nargs="?", help=f"default: {BUILD.relative_to(ROOT)}")
    p.set_defaults(run=send)
    p = commands.add_parser("fetch", help="copy the logs to logs/<build id>/")
    p.add_argument("--expect", metavar="ID", help="default: the build sent last")
    p.set_defaults(run=fetch)
    p = commands.add_parser("show", help="list the card's files and settings")
    p.set_defaults(run=show)
    p = commands.add_parser("set", help="create or replace a settings file")
    p.add_argument("name", choices=CHANGEABLE)
    p.add_argument("pairs", nargs="*", metavar="key=value")
    p.set_defaults(run=change)
    p = commands.add_parser("unset", help="delete a settings file")
    p.add_argument("name", choices=CHANGEABLE)
    p.set_defaults(run=change)
    args = parser.parse_args()
    try:
        return args.run(args)
    except (OSError, EOFError, ftplib.Error) as e:
        print()
        fail(f"the connection to the 3DS failed: {e}")


if __name__ == "__main__":
    sys.exit(main())
