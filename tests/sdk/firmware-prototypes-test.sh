#!/usr/bin/env bash
# Declarations of firmware functions, pinned parameter by parameter (see
# firmware-prototypes-test.c), in ILP32 and LP64.  Self-check: a pin with one
# parameter missing must be refused.
#
# usage: firmware-prototypes-test.sh [--ps3dev DIR] [--include DIR]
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
[ -n "$ps3dev" ] || { echo "firmware-prototypes: SKIP (set PS3DEV or --ps3dev)"; exit 0; }
cc="$ps3dev/ppu/bin/powerpc64-ps3-elf-gcc"
{ [ -x "$cc" ] || [ -x "$cc.exe" ]; } || { echo "firmware-prototypes: FAIL: no PPU compiler under $ps3dev"; exit 1; }
src="$root/tests/sdk/firmware-prototypes-test.c"
status=0
compile() { "$cc" -std=gnu11 "$@" -Wall -Wextra -Werror -I"$inc" -fsyntax-only "$src" 2>&1; }
for abi in "" -mlp64; do
    if out=$(compile $abi); then
        echo "firmware-prototypes: ok   ${abi:-ilp32}"
    else
        echo "firmware-prototypes: FAIL ${abi:-ilp32}"
        printf '%s\n' "$out" | grep -E 'error' | sed 's/^/    /' | head -20
        status=1
    fi
    if out=$(compile $abi -DSELF_CHECK); then
        echo "firmware-prototypes: FAIL self-check ${abi:-ilp32}: a wrong pin compiled"; status=1
    elif printf '%s\n' "$out" | grep -q 'cellAtracMultiGetTrackArray: the header declares other parameters'; then
        echo "firmware-prototypes: ok   self-check ${abi:-ilp32}: a wrong pin is refused"
    else
        echo "firmware-prototypes: FAIL self-check ${abi:-ilp32}: failed for another reason"; status=1
    fi
done
[ $status -eq 0 ] && echo "PASS: firmware-prototypes-test" || echo "FAIL: firmware-prototypes-test"
exit $status
