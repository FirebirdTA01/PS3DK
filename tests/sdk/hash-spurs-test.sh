#!/usr/bin/env bash
# cell/hash SPURS (libmd5SPURS, libsha1SPURS):
#  1. host: compile sdk/libhash/src/spurs_hash_ppu.h + md5.c + sha1.c against a
#     mock SPURS runtime (hash-spurs-host.c) and check all argument validations,
#     OOM/init/end fault unwinds (zero leaks), non-blocking busy returns, and
#     end-to-end MD5/SHA-1 digests against cellMd5Digest / cellSha1Digest;
#  2. target, when PS3DEV is set: verify libmd5SPURS.h / libsha1SPURS.h compile
#     cleanly in gnu99, c11 and c++17 for ILP32 and LP64 under -Wall -Wextra
#     -Werror -pedantic, and spu_hash_task.c compiles for MD5 and SHA-1 with
#     spu-elf-gcc.
#
# usage: hash-spurs-test.sh [--ps3dev DIR]
set -euo pipefail
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
ps3dev="${PS3DEV:-}"
while [ $# -gt 0 ]; do
    case "$1" in
        --ps3dev) ps3dev="$2"; shift 2 ;;
        *) echo "usage: $0 [--ps3dev DIR]" >&2; exit 2 ;;
    esac
done

hostcc="${HOST_CC:-${CC:-cc}}"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

src="$root/sdk/libhash/src"
mkdir -p "$work/inc/cell/hash"
cp "$root/sdk/include/cell/hash/libhash.h" \
   "$root/sdk/include/cell/hash/libmd5.h" \
   "$root/sdk/include/cell/hash/libsha1.h" \
   "$work/inc/cell/hash/"

"$hostcc" -std=c11 -O2 -Wall -Wextra -Werror \
    -I"$work/inc" -I"$src" -I"$root/samples/spurs/hello-spurs-hash/source" \
    "$src/md5.c" "$src/sha1.c" "$root/tests/sdk/hash-spurs-host.c" \
    -o "$work/hash-spurs-host"
"$work/hash-spurs-host"

if [ -n "$ps3dev" ]; then
    ppucc="$ps3dev/ppu/bin/powerpc64-ps3-elf-gcc"
    spucc="$ps3dev/spu/bin/spu-elf-gcc"
    ps3dk="${PS3DK:-$ps3dev/ps3dk}"
    [ -d "$ps3dk/ppu/include" ] || ps3dk="$ps3dev"

    if [ -x "$ppucc" ] || [ -x "$ppucc.exe" ]; then
        cp "$root/sdk/include/cell/hash/libmd5SPURS.h" \
           "$root/sdk/include/cell/hash/libsha1SPURS.h" \
           "$work/inc/cell/hash/"
        for abi in "" -mlp64; do
            for lang in "c -std=gnu99" "c -std=c11" "c++ -std=c++17"; do
                set -- $lang
                printf '#include <cell/hash/libmd5SPURS.h>\n#include <cell/hash/libsha1SPURS.h>\nint main(void){CellMd5SpuInstance m; CellSha1SpuInstance s; (void)m; (void)s; return 0;}\n' |
                    "$ppucc" -x "$1" "$2" $abi -Wall -Wextra -Werror -pedantic \
                        -I"$work/inc" -isystem "$root/sdk/include" -isystem "$ps3dk/ppu/include" -c - -o "$work/h.o"
                echo "hash-spurs: ok   ppu headers $1 $2 ${abi:-ilp32}"
            done
        done
    fi

    if [ -x "$spucc" ] || [ -x "$spucc.exe" ]; then
        for flag in -DPS3TC_HASH_ALG_MD5 -DPS3TC_HASH_ALG_SHA1; do
            "$spucc" -O2 -Wall -Wextra -Werror -std=gnu11 -ffreestanding -fno-exceptions \
                "$flag" -I"$root/sdk/libspurs_task/include" -I"$root/sdk/include" \
                -I"$root/sdk/include-spu" -I"$ps3dk/spu/include" -I"$src" \
                -c "$src/spu_hash_task.c" -o "$work/spu_task.o"
            echo "hash-spurs: ok   spu task compile $flag"
        done
    fi
else
    echo "hash-spurs: SKIP target leg (set PS3DEV or --ps3dev)"
fi

echo "PASS: hash-spurs-test"
