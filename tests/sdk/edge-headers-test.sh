#!/usr/bin/env bash
# Each header under <edge/...> compiles alone, as C, C++98 and C++17, for PPU
# ILP32, PPU LP64 and SPU; and every EDGE_DMA_ and EDGE_ATOMIC_ name stands for
# a function that takes the documented arguments.
# Usage: PS3DEV=<prefix> tests/sdk/edge-headers-test.sh
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/../../sdk"
first() { local f; for f in "$@"; do [ -x "$f" ] && { echo "$f"; return; }; done; return 1; }
if [ -z "${PS3DEV:-}" ] \
   || ! ppu=$(first "$PS3DEV/ppu/bin/powerpc64-ps3-elf-gcc" "$PS3DEV/ppu/bin/powerpc64-ps3-elf-gcc.exe") \
   || ! spu=$(first "$PS3DEV/spu/bin/spu-elf-gcc" "$PS3DEV/spu/bin/spu-elf-gcc.exe"); then
    echo "edge-headers-test: SKIP (no toolchain in PS3DEV)"; exit 0
fi
PS3DK=${PS3DK:-$PS3DEV/ps3dk}
spu_flags=(-Wall -Werror -Iinclude-spu -I"$PS3DK/spu/include" -idirafter include)
n=0 bad=0
try() { n=$((n + 1)); "$@" || { bad=$((bad + 1)); echo "FAILED: $*"; }; }
for std in "c -std=gnu99" "c++ -std=gnu++98" "c++ -std=gnu++17"; do
    # shellcheck disable=SC2086   # $std is two arguments
    {
        for h in $(cd include-spu && find edge -name '*.h' | sort); do
            try "$spu" -x $std "${spu_flags[@]}" -fsyntax-only -include "$h" - < /dev/null
        done
        for h in $(cd include && find edge -name '*.h' | sort); do
            # The tool library is C++, for tools and the PPU.
            case $h,$std in *libedgegeomtool*,"c "*) continue;; esac
            for abi in "" -mlp64; do
                try "$ppu" $abi -x $std -Wall -Werror -fsyntax-only -Iinclude \
                    -I"$PS3DK/ppu/include" -include "$h" - < /dev/null
            done
            case $h in *_ppu.h|*libedgegeomtool*) continue;; esac
            try "$spu" -x $std "${spu_flags[@]}" -fsyntax-only -include "$h" - < /dev/null
        done
        try "$spu" -x $std "${spu_flags[@]}" -O2 -S -o /dev/null ../tests/sdk/edge-headers-test.c
    }
done
[ $bad = 0 ] || { echo "edge-headers-test: $bad of $n compilations failed"; exit 1; }
echo "edge-headers-test: PASS ($n compilations)"
