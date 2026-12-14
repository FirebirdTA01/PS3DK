#!/usr/bin/env bash
# gcc-16.x 0094: the PSL1GHT build mode (-mpsl1ght).  It selects LP64 unless
# the command line asks for ILP32, passes -fpermissive (GCC 7-era C is
# accepted with warnings) and adds libm to the default link group.  The
# PSL1GHT tool names (ppu-gcc, ...) imply it; the cross-compiler names keep
# the platform defaults (ILP32, strict C, no libm) and opt in with the flag.
#
# The same driver binary is copied under both names into a temporary
# directory (the program name decides) and each row checks sizeof(void*),
# whether cc1 gets -fpermissive, and whether the link group holds -lm:
#   powerpc64-ps3-elf-gcc                       4  no  no
#   powerpc64-ps3-elf-gcc -mpsl1ght             8  yes yes
#   powerpc64-ps3-elf-gcc -mpsl1ght -mno-lp64   4  yes yes
#   ppu-gcc                                     8  yes yes
#   ppu-gcc -mno-lp64                           4  yes yes
#   ppu-gcc -mno-psl1ght                        4  no  no
# plus: a call to an undeclared function is an error under
# powerpc64-ps3-elf-gcc and a warning under ppu-gcc.
#
# usage: psl1ght-mode-test.sh [--ppu-gcc <driver>] [-- <extra driver args, e.g. -B dir>]
#   With no argument: $PS3DEV's powerpc64-ps3-elf-gcc; it skips without
#   PS3DEV, or when that driver predates 0094 (it rejects -mpsl1ght: the red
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
        echo "SKIP: psl1ght-mode-test (no PS3DEV compiler)"; exit 0
    fi
fi
[ -x "$drv" ] || { echo "psl1ght-mode: no driver at '$drv'"; exit 2; }
# The copies live outside the install, so point them at the original
# driver's cc1 directory (a copied driver finds its programs relative to itself).
cc1=$("$drv" -print-prog-name=cc1 2>/dev/null)
case $cc1 in */*|*\\*) extra=(-B"$(dirname "$cc1")/" "${extra[@]}") ;; esac
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
ext=""; case $drv in *.exe) ext=.exe ;; esac
cp "$drv" "$work/ppu-gcc$ext"
cp "$drv" "$work/powerpc64-ps3-elf-gcc$ext"
printf 'int s = sizeof(void *);\n' > "$work/t.c"
printf 'int main(void) { return undeclared_fn(); }\n' > "$work/old.c"
# The link spec reads the SDK directory from PS3DK; -### only prints it.
export PS3DK="$work"

if [ $named -eq 0 ] && ! "$work/powerpc64-ps3-elf-gcc$ext" "${extra[@]}" -mpsl1ght -S -o /dev/null "$work/t.c" 2>/dev/null; then
    echo "SKIP: psl1ght-mode-test (driver without 0094; it is the red control)"; exit 0
fi

status=0
yn() { [ "$1" -gt 0 ] && echo yes || echo no; }
row() {   # NAME WANT_SIZE WANT_PERMISSIVE WANT_LM ARGS...
    local n=$1 ws=$2 wp=$3 wm=$4; shift 4
    local sz cmd perm lm
    sz=$("$work/$n$ext" "${extra[@]}" "$@" -S -o - "$work/t.c" 2>/dev/null | awk '/\.(long|4byte|quad|8byte)/ { print $2; exit }')
    cmd=$("$work/$n$ext" "${extra[@]}" "$@" -### -o "$work/a.out" "$work/t.c" 2>&1)
    perm=$(yn "$(printf '%s\n' "$cmd" | grep -c -- '-fpermissive')")
    lm=$(yn "$(printf '%s\n' "$cmd" | grep -c -- '--start-group.* -lm ')")
    if [ "$sz" = "$ws" ] && [ "$perm" = "$wp" ] && [ "$lm" = "$wm" ]; then
        echo "psl1ght-mode: ok   $n $*: sizeof(void*) $sz, -fpermissive $perm, -lm $lm"
    else
        echo "psl1ght-mode: FAIL $n $*: sizeof(void*) '${sz:-none}' (want $ws), -fpermissive $perm (want $wp), -lm $lm (want $wm)"
        status=1
    fi
}
row powerpc64-ps3-elf-gcc 4 no no
row powerpc64-ps3-elf-gcc 8 yes yes -mpsl1ght
row powerpc64-ps3-elf-gcc 4 yes yes -mpsl1ght -mno-lp64
row ppu-gcc 8 yes yes
row ppu-gcc 4 yes yes -mno-lp64
row ppu-gcc 4 no no -mno-psl1ght

macro() {   # NAME WANT(0|1) ARGS... -> __PS3DK_PSL1GHT__ predefined or not
    local n=$1 w=$2; shift 2
    local got
    got=$("$work/$n$ext" "${extra[@]}" "$@" -dM -E -x c /dev/null 2>/dev/null | grep -c '#define __PS3DK_PSL1GHT__ ' || true)
    if [ "$got" = "$w" ]; then echo "psl1ght-mode: ok   $n $*: __PS3DK_PSL1GHT__ $got"
    else echo "psl1ght-mode: FAIL $n $*: __PS3DK_PSL1GHT__ $got (want $w)"; status=1; fi
}
macro ppu-gcc 1
macro ppu-gcc 0 -mno-psl1ght
macro powerpc64-ps3-elf-gcc 0
macro powerpc64-ps3-elf-gcc 1 -mpsl1ght

old() {   # NAME WANT(error|warning)
    local got
    got=$("$work/$1$ext" "${extra[@]}" -S -o /dev/null "$work/old.c" 2>&1 | grep -oE 'error|warning' | head -1)
    if [ "$got" = "$2" ]; then
        echo "psl1ght-mode: ok   $1: an undeclared call gives $got"
    else
        echo "psl1ght-mode: FAIL $1: an undeclared call gives '${got:-nothing}' (want $2)"
        status=1
    fi
}
old powerpc64-ps3-elf-gcc error
old ppu-gcc warning

[ $status -eq 0 ] && echo "psl1ght-mode-test: PASS" || echo "psl1ght-mode-test: FAIL"
exit $status
