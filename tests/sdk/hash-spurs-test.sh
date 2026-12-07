#!/usr/bin/env bash
# cell/hash SPURS (libmd5SPURS, libsha1SPURS, libsha224SPURS, libsha256SPURS,
# libsha384SPURS, libsha512SPURS):
#  1. host: compile sdk/libhash/src/spurs_hash_ppu.h + all 6 algorithm cores
#     against a mock SPURS runtime (hash-spurs-host.c) and verify single-task
#     and concurrent streaming (up to 64 streams) validations, fault unwinds
#     (zero leaks), and digests against PPU cell*Digest;
#  2. target, when PS3DEV is set: verify all 6 lib*SPURS.h headers compile
#     cleanly in gnu99, c11 and c++17 for ILP32 and LP64 under -Wall -Wextra
#     -Werror -pedantic, and spu_hash_task.c compiles for all 6 algorithms with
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
cp "$root"/sdk/include/cell/hash/libhash.h \
   "$root"/sdk/include/cell/hash/libmd5.h \
   "$root"/sdk/include/cell/hash/libsha1.h \
   "$root"/sdk/include/cell/hash/libsha224.h \
   "$root"/sdk/include/cell/hash/libsha256.h \
   "$root"/sdk/include/cell/hash/libsha384.h \
   "$root"/sdk/include/cell/hash/libsha512.h \
   "$work/inc/cell/hash/"

"$hostcc" -std=c11 -O2 -Wall -Wextra -Werror \
    -I"$work/inc" -I"$src" -I"$root/samples/spurs/hello-spurs-hash/source" \
    "$src/md5.c" "$src/sha1.c" "$src/sha224.c" "$src/sha256.c" "$src/sha384.c" "$src/sha512.c" \
    "$root/tests/sdk/hash-spurs-host.c" \
    -o "$work/hash-spurs-host"
"$work/hash-spurs-host"

if [ -n "$ps3dev" ]; then
    ppucc="$ps3dev/ppu/bin/powerpc64-ps3-elf-gcc"
    spucc="$ps3dev/spu/bin/spu-elf-gcc"
    ps3dk="${PS3DK:-$ps3dev/ps3dk}"
    [ -d "$ps3dk/ppu/include" ] || ps3dk="$ps3dev"

    if [ -x "$ppucc" ] || [ -x "$ppucc.exe" ]; then
        cp "$root"/sdk/include/cell/hash/lib*SPURS.h "$work/inc/cell/hash/"
        for abi in "" -mlp64; do
            for lang in "c -std=gnu99" "c -std=c11" "c++ -std=c++17"; do
                set -- $lang
                cat <<'EOF' | "$ppucc" -x "$1" "$2" $abi -Wall -Wextra -Werror -pedantic \
                        -I"$work/inc" -isystem "$root/sdk/include" -isystem "$ps3dk/ppu/include" \
                        -c - -o "$work/h.o"
#include <cell/hash/libmd5SPURS.h>
#include <cell/hash/libsha1SPURS.h>
#include <cell/hash/libsha224SPURS.h>
#include <cell/hash/libsha256SPURS.h>
#include <cell/hash/libsha384SPURS.h>
#include <cell/hash/libsha512SPURS.h>
int main(void) {
    CellMd5SpuInstance m; CellMd5SpuStreamsInstance ms;
    CellSha1SpuInstance s1; CellSha1SpuStreamsInstance s1s;
    CellSha224SpuInstance s224; CellSha224SpuStreamsInstance s224s;
    CellSha256SpuInstance s256; CellSha256SpuStreamsInstance s256s;
    CellSha384SpuInstance s384; CellSha384SpuStreamsInstance s384s;
    CellSha512SpuInstance s512; CellSha512SpuStreamsInstance s512s;
    (void)m; (void)ms; (void)s1; (void)s1s;
    (void)s224; (void)s224s; (void)s256; (void)s256s;
    (void)s384; (void)s384s; (void)s512; (void)s512s;
    return 0;
}
EOF
                echo "hash-spurs: ok   ppu headers $1 $2 ${abi:-ilp32}"
            done
        done
    fi

    if [ -x "$spucc" ] || [ -x "$spucc.exe" ]; then
        for flag in -DPS3TC_HASH_ALG_MD5 -DPS3TC_HASH_ALG_SHA1 -DPS3TC_HASH_ALG_SHA224 \
                    -DPS3TC_HASH_ALG_SHA256 -DPS3TC_HASH_ALG_SHA384 -DPS3TC_HASH_ALG_SHA512; do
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
