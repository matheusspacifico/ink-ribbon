#!/usr/bin/env bash
# Verify that the user-supplied ROM is the one this project targets.
set -euo pipefail

ROM="${1:-$(dirname "$0")/../rom/baserom.us.rev1.z64}"
EXPECTED_SHA1="62ec19bead748c12d38f6c5a7ab0831edbd3d44b"

if [[ ! -f "$ROM" ]]; then
    echo "error: ROM not found at $ROM" >&2
    echo "       put your own dump there (see rom/README.md)" >&2
    exit 1
fi

magic=$(xxd -p -l 4 "$ROM")
case "$magic" in
    80371240) ;;
    37804012) echo "error: ROM is byte-swapped (.v64); convert it to .z64" >&2; exit 1 ;;
    40123780) echo "error: ROM is little-endian (.n64); convert it to .z64" >&2; exit 1 ;;
    *) echo "error: not an N64 ROM (magic $magic)" >&2; exit 1 ;;
esac

actual=$(sha1sum "$ROM" | cut -d' ' -f1)
if [[ "$actual" != "$EXPECTED_SHA1" ]]; then
    echo "error: SHA-1 mismatch" >&2
    echo "  expected $EXPECTED_SHA1 (USA Rev 1, NREE)" >&2
    echo "  got      $actual" >&2
    exit 1
fi

echo "ok: $(basename "$ROM") is Resident Evil 2 (USA, Rev 1)"
