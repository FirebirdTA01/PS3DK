#!/usr/bin/env bash
# <cell/swcache.h> compiles without a message for the SPU and for the PPU
# (ILP32 and LP64), as C++98, C++11 and C++17, with and without its checks.
#
# The headers were empty shells once: programs compiled and read wrong data.
# So the SPU object must also contain the cache: the test looks for the
# functions of DefaultCache, and a copy of the headers with an empty
# default_cache.h must fail.  samples/spu/software-cache checks the behaviour.
#
# Skips without PS3DEV.  Exit 0 pass (or skip), 1 fail, 2 usage.
set -u
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
ps3dev="${PS3DEV:-}"
while [ $# -gt 0 ]; do
    case "$1" in
        --ps3dev) ps3dev="$2"; shift 2 ;;
        *) echo "usage: $0 [--ps3dev DIR]" >&2; exit 2 ;;
    esac
done
[ -n "$ps3dev" ] || { echo "spu-software-cache: SKIP (set PS3DEV or --ps3dev)"; exit 0; }
spu="$ps3dev/spu/bin/spu-elf"; ppu="$ps3dev/ppu/bin/powerpc64-ps3-elf"
for tool in "$spu-g++" "$ppu-g++"; do
    { [ -x "$tool" ] || [ -x "$tool.exe" ]; } || { echo "spu-software-cache: FAIL: no $tool"; exit 1; }
done
spuinc=
for d in "$ps3dev/ps3dk/spu/include" "$ps3dev/spu/include"; do [ -d "$d/cell" ] && { spuinc=$d; break; }; done
[ -n "$spuinc" ] || { echo "spu-software-cache: FAIL: no installed SPU headers under $ps3dev"; exit 1; }
work=$(mktemp -d) || exit 1
trap 'rm -rf "$work"' EXIT
# Only these headers: sdk/include itself has PPU versions of other ones.
mkdir -p "$work/inc/cell" "$work/empty/cell"
cp -r "$root/sdk/include/cell/swcache" "$root/sdk/include/cell/swcache.h" "$work/inc/cell/" || exit 1
cp -r "$work/inc/cell/." "$work/empty/cell/" && : > "$work/empty/cell/swcache/default_cache.h" || exit 1
src="$root/tests/sdk/spu-software-cache-test.cpp"
checks="-DCELL_SWCACHE_SAFE_LV=1 -DCELL_SWCACHE_DEBUG -DCELL_SWCACHE_ASSERT_VERBOSE -DCELL_SWCACHE_SIZE_CHECK"
rows=0; bad=0
row() { # label, command...
    local label=$1; shift
    rows=$((rows + 1))
    if ! "$@" > "$work/log" 2>&1 || [ -s "$work/log" ]; then
        bad=$((bad + 1)); echo "spu-software-cache: FAIL $label: $(grep -m1 -E 'error|warning' "$work/log")"
    fi
}
for std in c++98 c++11 c++17; do
    for mode in "" "-DNDEBUG" "$checks"; do
        # shellcheck disable=SC2086
        row "spu $std $mode" "$spu-g++" -std=$std -O2 -Wall -Wextra $mode -I"$work/inc" -isystem "$spuinc" -c "$src" -o "$work/spu.o"
        for abi in "" -mlp64; do
            # shellcheck disable=SC2086
            row "ppu $abi $std $mode" "$ppu-g++" $abi -std=$std -O2 -Wall -Wextra $mode -I"$work/inc" -c "$src" -o "$work/ppu.o"
        done
    done
done
names=$("$spu-nm" -C "$work/spu.o") || { echo "spu-software-cache: FAIL: cannot read the SPU object"; exit 1; }
for f in grab release grabWithNoAlloc flushAll refreshAll; do
    rows=$((rows + 1))
    grep -qE " [TW] cell::swcache::DefaultCache<.*>::$f\(" <<< "$names" ||
        { bad=$((bad + 1)); echo "spu-software-cache: FAIL: DefaultCache::$f has no code"; }
done
rows=$((rows + 1))
if "$spu-g++" -std=c++17 -I"$work/empty" -isystem "$spuinc" -c "$src" -o "$work/empty.o" > /dev/null 2>&1; then
    bad=$((bad + 1)); echo "spu-software-cache: FAIL: headers with an empty cache are accepted"
fi
echo "spu-software-cache: $((rows - bad)) of $rows pass"
[ $bad -eq 0 ] && echo "PASS: spu-software-cache-test" || { echo "FAIL: spu-software-cache-test"; exit 1; }
