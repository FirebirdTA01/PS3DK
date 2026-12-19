#!/usr/bin/env bash
# Compile-time checks of np-matching2-constants-test.c in ILP32 and LP64.
# usage: np-matching2-constants-test.sh [--ps3dev DIR] [--include DIR]
# Skips without PS3DEV.  Exit 0 pass (or skip), 1 fail, 2 usage.
set -u
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
ps3dev="${PS3DEV:-}"; inc="$root/sdk/include"
while [ $# -gt 0 ]; do
    case "$1" in
        --ps3dev) ps3dev="$2"; shift 2 ;;
        --include) inc="$2"; shift 2 ;;
        *) echo "usage: $0 [--ps3dev DIR] [--include DIR]" >&2; exit 2 ;;
    esac
done
[ -n "$ps3dev" ] || { echo "np-matching2-constants: SKIP (set PS3DEV or --ps3dev)"; exit 0; }
for abi in "" -mlp64; do
    "$ps3dev/ppu/bin/powerpc64-ps3-elf-gcc" -std=gnu11 $abi -Wall -Werror -I"$inc" -fsyntax-only \
        "$root/tests/sdk/np-matching2-constants-test.c" || { echo "FAIL: np-matching2-constants-test ${abi:-ilp32}"; exit 1; }
done
echo "PASS: np-matching2-constants-test"
