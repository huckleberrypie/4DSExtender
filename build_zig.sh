#!/bin/sh
# Alternate build for four_weights.asi using Zig. Zig cross-compiles, so this
# also works on Linux and macOS, where MSVC does not exist at all:
#
#     ./build_zig.sh
#
# Zig is taken from $ZIG (file or directory) or from PATH. Only `zig c++` is
# used, which has not changed across Zig 0.10 - 0.15.

set -e

cd "$(dirname "$0")"

ZIGEXE=""
if [ -n "$ZIG" ]; then
    if [ -x "$ZIG" ]; then
        ZIGEXE="$ZIG"
    elif [ -x "$ZIG/zig" ]; then
        ZIGEXE="$ZIG/zig"
    fi
fi
if [ -z "$ZIGEXE" ]; then
    ZIGEXE="$(command -v zig || true)"
fi
if [ -z "$ZIGEXE" ]; then
    echo "Could not find a Zig compiler." >&2
    echo "Install Zig from https://ziglang.org/download/ and put zig on PATH," >&2
    echo "or point ZIG at it:  ZIG=/opt/zig/zig ./build_zig.sh" >&2
    exit 1
fi

echo "Using zig $("$ZIGEXE" version) ($ZIGEXE)"

mkdir -p build

"$ZIGEXE" c++ -target x86-windows-gnu -std=c++98 -O2 \
    -Wall -Wextra -Wno-unused-parameter -D_CRT_SECURE_NO_WARNINGS \
    -shared -o build/four_weights.dll \
    src/asi.cpp src/log.cpp src/detour.cpp src/ext4.cpp src/skin.cpp \
    -lkernel32 -luser32

cp build/four_weights.dll build/four_weights.asi

echo
echo "Built build/four_weights.asi"
echo "Copy it into the game folder next to Game.exe; an ASI loader loads it."
