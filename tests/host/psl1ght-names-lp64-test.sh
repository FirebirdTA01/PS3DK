#!/usr/bin/env bash
# gcc-16.x 0094: the PPU driver's default data model follows its program name.
# PSL1GHT tool names (ppu-gcc, ...) default to LP64, as PSL1GHT's toolchain
# does; the cross-compiler names (powerpc64-ps3-elf-gcc) keep ILP32, the
# platform ABI.  -mlp64 / -mno-lp64 on the command line decide either way.
#
# The same driver binary is copied under both names into a temporary
# directory (the decision rests on argv[0] only) and asked for sizeof(void*)
# and the __LP64__ predefine:
#   powerpc64-ps3-elf-gcc            -> 4, no __LP64__
#   powerpc64-ps3-elf-gcc -mlp64     -> 8, __LP64__
#   ppu-gcc                          -> 8, __LP64__
#   ppu-gcc -mno-lp64                -> 4, no __LP64__
#   ppu-gcc -mlp64                   -> 8, __LP64__
#
# usage: psl1ght-names-lp64-test.sh [--ppu-gcc <driver>] [-- <extra driver args, e.g. -B dir>]
#   With no argument: $PS3DEV's powerpc64-ps3-elf-gcc; it skips without
#   PS3DEV, or when that driver predates 0094 (ppu-gcc still ILP32: the red
#   control).  A named driver never skips.  Exit 0 pass (or skip), 1 fail,
#   2 usage or missing input.
set -u
drv=""
extra=()
while [ $# -gt 0 ]; do
    case $1 in
        --ppu-gcc) drv=$2; shift 2 ;;
        --) shift; extra=("$@"); break ;;
        *) echo "usage: $0 [--ppu-gcc <driver>] [-- args]"; exit 2 ;;
    esac
done
named=1
if [ -z "$drv" ]; then
    named=0
    drv="${PS3DEV:-}/ppu/bin/powerpc64-ps3-elf-gcc"
    [ -x "$drv" ] || drv="$drv.exe"
    if [ -z "${PS3DEV:-}" ] || [ ! -x "$drv" ]; then
        echo "SKIP: psl1ght-names-lp64-test (no PS3DEV compiler)"; exit 0
    fi
fi
[ -x "$drv" ] || { echo "psl1ght-names-lp64: no driver at '$drv'"; exit 2; }
# The copies below live outside the install, so point them at the original
# driver's cc1 directory (a copied driver finds its programs relative to itself).
cc1=$("$drv" -print-prog-name=cc1 2>/dev/null)
case $cc1 in */*|*\\*) extra=(-B"$(dirname "$cc1")/" "${extra[@]}") ;; esac
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
ext=""; case $drv in *.exe) ext=.exe ;; esac
cp "$drv" "$work/ppu-gcc$ext"
cp "$drv" "$work/powerpc64-ps3-elf-gcc$ext"
printf 'int s = sizeof(void *);\n' > "$work/t.c"

status=0
row() {   # NAME WANT_SIZE WANT_LP64 ARGS...
    local n=$1 ws=$2 wl=$3; shift 3
    local sz lp
    sz=$("$work/$n$ext" "${extra[@]}" "$@" -S -o - "$work/t.c" 2>/dev/null | awk '/\.(long|4byte|quad|8byte)/ { print $2; exit }')
    lp=$("$work/$n$ext" "${extra[@]}" "$@" -dM -E -x c /dev/null 2>/dev/null | grep -c '#define __LP64__ ' || true)
    if [ "$sz" = "$ws" ] && [ "$lp" = "$wl" ]; then
        echo "psl1ght-names-lp64: ok   $n $*: sizeof(void*) $sz, __LP64__ $lp"
    else
        echo "psl1ght-names-lp64: FAIL $n $*: sizeof(void*) '${sz:-none}' (want $ws), __LP64__ ${lp:-?} (want $wl)"
        status=1
    fi
}
if [ $named -eq 0 ]; then
    sz=$("$work/ppu-gcc$ext" -S -o - "$work/t.c" 2>/dev/null | awk '/\.(long|4byte|quad|8byte)/ { print $2; exit }')
    if [ "$sz" = "4" ]; then
        echo "SKIP: psl1ght-names-lp64-test (driver without 0094; it is the red control)"; exit 0
    fi
fi
row powerpc64-ps3-elf-gcc 4 0
row powerpc64-ps3-elf-gcc 8 1 -mlp64
row ppu-gcc 8 1
row ppu-gcc 4 0 -mno-lp64
row ppu-gcc 8 1 -mlp64

[ $status -eq 0 ] && echo "psl1ght-names-lp64-test: PASS" || echo "psl1ght-names-lp64-test: FAIL"
exit $status
