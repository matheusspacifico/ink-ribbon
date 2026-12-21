#!/usr/bin/env bash
# Build the Phase 0 hello-world to build/hello3ds/hello3ds.3dsx.
# Send it with: 3dslink -a <3ds-ip-address> build/hello3ds/hello3ds.3dsx
set -euo pipefail

: "${DEVKITPRO:?DEVKITPRO is not set}"
: "${DEVKITARM:?DEVKITARM is not set}"
cd "$(dirname "$0")/../.."
OUT=build/hello3ds
mkdir -p "$OUT"

ARCH=(-march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft)
"$DEVKITARM/bin/arm-none-eabi-gcc" "${ARCH[@]}" -O2 -Wall -D__3DS__ \
    -DINK_RIBBON_BUILD_ID="\"$(git describe --always --dirty)\"" \
    -I"$DEVKITPRO/libctru/include" -Iplatform/3ds \
    tools/hello3ds/main.c platform/3ds/log.c \
    -specs=3dsx.specs -L"$DEVKITPRO/libctru/lib" -lctru -lm \
    -o "$OUT/hello3ds.elf"
"$DEVKITPRO/tools/bin/3dsxtool" "$OUT/hello3ds.elf" "$OUT/hello3ds.3dsx"
echo "built $OUT/hello3ds.3dsx"
