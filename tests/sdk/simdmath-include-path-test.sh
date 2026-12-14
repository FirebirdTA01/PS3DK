#!/usr/bin/env bash
# <simdmath.h> compiles whichever of the two include orders a build uses:
# ours (-I include) and PSL1GHT's ppu_rules (-I include -I include/simdmath).
# With PSL1GHT=$PS3DK, include is also the compiler's default system include
# directory (gcc-16.x 0068), so GCC drops the -I for it and include/simdmath
# is searched first: simdmath/simdmath.h's include of the umbrella header
# found itself and recursed until the include depth limit (upstream
# PSL1GHT's rsxtest samples failed that way, through vectormath).  The
# PSL1GHT row models that with -isystem for the top directory.
#
# The include tree is built from the repo sources in the installed layout
# (sdk/libsimdmath/Makefile install rule): the umbrella sdk/include/simdmath.h
# at the top; in simdmath/ common/simdmath.h, common/simdmath/_sincos.h,
# the per-arch inlines and sdk/include/simdmath/ (fastf4.h).  Rows: PPU and
# SPU, each in both include orders.
# usage: simdmath-include-path-test.sh [--ps3dev DIR]
#   Skips without PS3DEV.  Exit 0 pass (or skip), 1 fail, 2 usage.
set -u
ps3dev="${PS3DEV:-}"
while [ $# -gt 0 ]; do
    case "$1" in
        --ps3dev) ps3dev="$2"; shift 2 ;;
        *) echo "usage: $0 [--ps3dev DIR]" >&2; exit 2 ;;
    esac
done
if [ -z "$ps3dev" ]; then
    echo "simdmath-include-path: SKIP (set PS3DEV or --ps3dev)"
    exit 0
fi
repo="$(cd "$(dirname "$0")/../.." && pwd)"
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
export PS3DK_NO_DEFAULT_INCLUDE=1

status=0
for arch in ppu spu; do
    inc="$work/$arch"
    mkdir -p "$inc/simdmath"
    cp "$repo/sdk/include/simdmath.h" "$inc/simdmath.h"
    cp "$repo/sdk/libsimdmath/common/simdmath.h" "$inc/simdmath/simdmath.h"
    cp "$repo/sdk/libsimdmath/common/simdmath/_sincos.h" "$inc/simdmath/_sincos.h"
    cp "$repo/sdk/libsimdmath/$arch/simdmath/"*.h "$inc/simdmath/"
    cp "$repo/sdk/include/simdmath/"*.h "$inc/simdmath/"
    if [ $arch = ppu ]; then
        cc="$ps3dev/ppu/bin/powerpc64-ps3-elf-gcc"
        printf '#include <simdmath.h>\nvector float f(vector float x) { return sqrtf4(x); }\n' > "$work/t-$arch.c"
    else
        cc="$ps3dev/spu/bin/spu-elf-gcc"
        printf '#include <simdmath.h>\nvec_float4 f(vec_float4 x) { return sqrtf4(x); }\n' > "$work/t-$arch.c"
    fi
    [ -x "$cc" ] || [ -x "$cc.exe" ] || { echo "simdmath-include-path: no $arch compiler under $ps3dev"; exit 2; }
    for order in sdk psl1ght; do
        if [ $order = psl1ght ]; then
            paths=(-isystem "$inc" -I"$inc" -I"$inc/simdmath")
        else
            paths=(-I"$inc")
        fi
        if "$cc" -fsyntax-only "${paths[@]}" "$work/t-$arch.c" > "$work/log" 2>&1; then
            echo "simdmath-include-path: ok   $arch, $order include order"
        else
            echo "simdmath-include-path: FAIL $arch, $order include order: $(grep -m1 -E 'error' "$work/log" | cut -c1-160)"
            status=1
        fi
    done
done
[ $status -eq 0 ] && echo "simdmath-include-path-test: PASS" || echo "simdmath-include-path-test: FAIL"
exit $status
