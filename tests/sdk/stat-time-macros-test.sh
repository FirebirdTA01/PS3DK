#!/usr/bin/env bash
# <sys/stat.h> POSIX time macros (see stat-time-macros-test.c): portable
# sb.st_mtime compiles, the platform records (CellFsStat, sysFSStat,
# CellSaveDataDirStat, CellSaveDataFileStat) read the same field through
# both spellings at unchanged offsets, and PS3DK_NO_POSIX_STAT_TIME_MACROS
# removes the macros.  Every case compiles as gnu99, c11, c++98, c++17 and
# c++20, ILP32 and LP64, under -Wall -Wextra -Werror.
# Self-check: case 1 with the opt-out defined must fail (the v0.38.0
# behaviour), so the test can tell the two apart.
#
# usage: stat-time-macros-test.sh [--ps3dev DIR] [--include DIR]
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
if [ -z "$ps3dev" ]; then
    echo "stat-time-macros: SKIP (set PS3DEV or --ps3dev)"
    exit 0
fi
cc="$ps3dev/ppu/bin/powerpc64-ps3-elf-gcc"
{ [ -x "$cc" ] || [ -x "$cc.exe" ]; } || { echo "stat-time-macros: FAIL: no PPU compiler under $ps3dev"; exit 1; }
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
src="$root/tests/sdk/stat-time-macros-test.c"

# The compiler searches the SDK that PS3DK selects before any -isystem
# directory.  Give it the include tree a new install would have: the installed
# headers with the checkout's on top.
export PS3DK="$work/sdk"
mkdir -p "$PS3DK/ppu/include"
for dir in "$ps3dev/ppu/include" "$ps3dev/ps3dk/ppu/include" "$inc"; do
    [ ! -d "$dir" ] || cp -R "$dir/." "$PS3DK/ppu/include/" || exit 1
done
if ! grep -qs 'st_atim;' "$PS3DK/ppu/include/lv2/sysfs.h"; then
    echo "stat-time-macros: SKIP (the installed lv2/sysfs.h predates patches/psl1ght/0003's st_atim members)"
    exit 0
fi
status=0

for case in 1 2 3; do
    for lang in c c++; do
        stds="-std=gnu99 -std=c11"; [ "$lang" = c++ ] && stds="-std=c++98 -std=c++17 -std=c++20"
        for std in $stds; do
            for abi in "" -mlp64; do
                label="case $case $lang $std ${abi:-ilp32}"
                if out=$("$cc" -x "$lang" "$std" $abi -Wall -Wextra -Werror -DCASE=$case \
                        -c "$src" -o "$work/s.o" 2>&1); then
                    echo "stat-time-macros: ok   $label"
                else
                    echo "stat-time-macros: FAIL $label"
                    printf '%s\n' "$out" | grep -E "error" | sed 's/^/    /' | head -8
                    status=1
                fi
            done
        done
    done
done

# The opt-out must bring back the old behaviour: sb.st_mtime no longer compiles.
if out=$("$cc" -x c -std=c11 -Wall -Werror -DCASE=1 -DPS3DK_NO_POSIX_STAT_TIME_MACROS \
        -c "$src" -o "$work/s.o" 2>&1); then
    echo "stat-time-macros: FAIL self-check: the opt-out left sb.st_mtime compiling"
    status=1
elif printf '%s\n' "$out" | grep -q "st_mtime"; then
    echo "stat-time-macros: ok   self-check: the opt-out removes the macros"
else
    echo "stat-time-macros: FAIL self-check: failed for another reason"
    printf '%s\n' "$out" | grep -E "error" | sed 's/^/    /' | head -8
    status=1
fi

[ $status -eq 0 ] && echo "PASS: stat-time-macros-test" || echo "FAIL: stat-time-macros-test"
exit $status
