#!/usr/bin/env bash
# spu_sel accepts a vec_uchar16 mask for every vector type, next to the mask of
# the element's own width, and still refuses any other mask.  Each accepted
# call must compile to one selb.
#
# usage: spu-sel-byte-mask-test.sh [--ps3dev DIR]
# Skips without PS3DEV.  Exit 0 pass (or skip), 1 fail, 2 usage.
set -u
ps3dev="${PS3DEV:-}"
while [ $# -gt 0 ]; do
    case "$1" in
        --ps3dev) ps3dev="$2"; shift 2 ;;
        *) echo "usage: $0 [--ps3dev DIR]" >&2; exit 2 ;;
    esac
done
[ -n "$ps3dev" ] || { echo "spu-sel-byte-mask: SKIP (set PS3DEV or --ps3dev)"; exit 0; }
bad=0; n=0
build() { # build <driver> <language> <type> <mask>
    printf '#include <spu_intrinsics.h>\n%s f(%s a, %s b, %s m) { return spu_sel(a, b, m); }\n' "$3" "$3" "$3" "$4" |
        "$ps3dev/spu/bin/spu-elf-$1" -x "$2" -O2 -S -o - - 2>/dev/null
}
for lang in "gcc c" "g++ c++"; do
    set -- $lang
    while read -r type own wrong; do
        for mask in vec_uchar16 "$own"; do
            n=$((n + 1))
            [ "$(build "$1" "$2" "$type" "$mask" | grep -cw selb)" = 1 ] ||
                { echo "spu-sel-byte-mask: FAIL $2: $type with $mask mask"; bad=1; }
        done
        n=$((n + 1))
        if build "$1" "$2" "$type" "$wrong" > /dev/null; then
            echo "spu-sel-byte-mask: FAIL $2: $type with $wrong mask was accepted"; bad=1
        fi
    done <<'ROWS'
vec_char16 vec_uchar16 vec_uint4
vec_uchar16 vec_uchar16 vec_ushort8
vec_short8 vec_ushort8 vec_uint4
vec_ushort8 vec_ushort8 vec_uint4
vec_int4 vec_uint4 vec_ushort8
vec_uint4 vec_uint4 vec_ushort8
vec_float4 vec_uint4 vec_ushort8
vec_llong2 vec_ullong2 vec_uint4
vec_ullong2 vec_ullong2 vec_uint4
vec_double2 vec_ullong2 vec_uint4
ROWS
done
[ $bad -eq 0 ] && echo "PASS: spu-sel-byte-mask-test ($n calls)" || { echo "FAIL: spu-sel-byte-mask-test"; exit 1; }
