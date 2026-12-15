#!/usr/bin/env bash
# Pins the eighteen cellGcm system getter/control declarations in <cell/gcm.h>
# and links a program calling all eighteen against libgcm_sys.a in both ILP32
# and LP64, in C11 and C++17.
#
# Skips when neither PS3DEV nor PS3DK (nor --ps3dev) points to a PPU compiler
# (CI has no PPU compiler); run it against an installed toolchain.
#
# usage: gcm-getters-test.sh [--ps3dev DIR] [--include DIR]... [--no-tree-include]
#   --ps3dev           toolchain root holding ppu/bin/powerpc64-ps3-elf-gcc(.exe)
#                      (default: $PS3DEV, else $PS3DK)
#   --include          extra header directory (prepended before installed headers;
#                      default: this tree's sdk/include)
#   --no-tree-include  do not prepend this tree's sdk/include (tests installed headers)
set -u

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
ps3dev="${PS3DEV:-}"
[ -n "$ps3dev" ] || ps3dev="${PS3DK:-}"
incs=()
no_tree_include=0

while [ $# -gt 0 ]; do
    case "$1" in
        --ps3dev) ps3dev="$2"; shift 2 ;;
        --include) incs+=("-I$2"); shift 2 ;;
        --no-tree-include) no_tree_include=1; shift ;;
        *) echo "usage: $0 [--ps3dev DIR] [--include DIR]... [--no-tree-include]" >&2; exit 2 ;;
    esac
done

if [ -z "$ps3dev" ]; then
    echo "gcm-getters-test: SKIP (set PS3DEV or PS3DK or --ps3dev)"
    exit 0
fi

find_drv() {
    local base="$1" cand
    for cand in "$ps3dev/ppu/bin/powerpc64-ps3-elf-$base" "$ps3dev/ppu/bin/powerpc64-ps3-elf-$base.exe"; do
        [ -x "$cand" ] && { printf '%s' "$cand"; return 0; }
    done
    return 1
}

cc=$(find_drv gcc) || { echo "gcm-getters-test: FAIL: no powerpc64-ps3-elf-gcc under $ps3dev"; exit 1; }
cxx=$(find_drv g++) || { echo "gcm-getters-test: FAIL: no powerpc64-ps3-elf-g++ under $ps3dev"; exit 1; }

if [ "$no_tree_include" -eq 0 ] && [ ${#incs[@]} -eq 0 ]; then
    incs=("-I$root/sdk/include")
fi

src="$root/tests/sdk/gcm-getters-test.c"
work=$(mktemp -d) || exit 1
trap 'rm -rf "$work"' EXIT

status=0
fail() { echo "gcm-getters-test: FAIL: $*"; status=1; }
ok() { echo "gcm-getters-test: ok   $*"; }

for lang in c c++; do
    if [ "$lang" = c ]; then
        drv="$cc"; std="-std=c11"
    else
        drv="$cxx"; std="-std=c++17"
    fi
    for abi in "" -mlp64; do
        abi_name="${abi:-ilp32}"
        abi_name="${abi_name#-m}"
        label="$lang $std $abi_name"
        out="$work/gcm_getters_${lang}_${abi_name}.elf"
        log="$work/gcm_getters_${lang}_${abi_name}.log"
        if "$drv" -x "$lang" "$std" $abi -Wall -Wextra -Werror "${incs[@]}" \
                "$src" -o "$out" -lgcm_sys > "$log" 2>&1; then
            ok "compile+link $label"
        else
            first_err=$(grep -m1 -E 'error:' "$log" || head -n 1 "$log")
            fail "compile+link $label: $first_err"
        fi
    done
done

[ "$status" -eq 0 ] && echo "gcm-getters-test: PASS"
exit $status
