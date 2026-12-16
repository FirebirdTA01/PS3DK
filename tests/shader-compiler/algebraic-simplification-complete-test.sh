#!/usr/bin/env bash
# Every operation that does nothing (x + 0, x * 1, x - x) is removed, however
# many a program has.
#
# One round of the optimiser once removed a single one, the first in an
# unordered_map.  The rounds are limited, so a program with more of them kept
# some, and which ones depended on the C++ library of the build host: 40 of
# 1767 programs differed between an MSVC and a libstdc++ build of one source.
#
# Each program here must be byte for byte the program of its twin, which is
# written without those operations.  Controls: a twin that calculates
# something else must differ, and so must a scale that is not 1.
#
# Usage: algebraic-simplification-complete-test.sh <rsx-cg-compiler>
set -u
CC="${1:?usage: $0 <rsx-cg-compiler>}"
TMP=$(mktemp -d) || exit 1
trap 'rm -f "$TMP"/*.cg "$TMP"/*.bin "$TMP"/log; rmdir "$TMP"' EXIT
status=0
fail() { echo "FAIL: $*" >&2; status=1; }

# program NAME PROFILE HELPER-EXPRESSION SCALE CALLS
program() {
    local name=$1 profile=$2 expr=$3 scale=$4 calls=$5 in out i
    in="float4 c : TEXCOORD0, float4 d : TEXCOORD1"; out=COLOR
    if [ "$profile" = sce_vp_rsx ]; then in="float4 c : POSITION, float4 d : TEXCOORD0"; out=POSITION; fi
    {
        echo "float4 part(float4 c, float add, float scale) { return $expr; }"
        echo "float4 main($in) : $out {"
        echo "    float4 r = part(c, 0.0, $scale);"
        for ((i = 1; i < calls; ++i)); do echo "    r += part(r.wzyx + d, 0.0, $scale);"; done
        echo "    return r;"
        echo "}"
    } > "$TMP/$name.cg"
    if ! "$CC" -p "$profile" --emit-container "$TMP/$name.bin" "$TMP/$name.cg" > "$TMP/log" 2>&1 ||
       [ ! -s "$TMP/$name.bin" ]; then
        fail "$name does not compile"; cat "$TMP/log" >&2; return 1
    fi
}

for profile in sce_fp_rsx sce_vp_rsx; do
    for calls in 2 5 12; do
        id="$profile with $calls calls"
        program many  "$profile" "(c * scale + add) * c.yzwx"         1.0 "$calls" || continue
        program minus "$profile" "(c * scale + (c - c) + add) * c.yzwx" 1.0 "$calls" || continue
        program twin  "$profile" "c * c.yzwx"                         1.0 "$calls" || continue
        program other "$profile" "c * c.zwxy"                         1.0 "$calls" || continue
        program scaled "$profile" "(c * scale + add) * c.yzwx"        3.0 "$calls" || continue
        cmp -s "$TMP/many.bin"  "$TMP/twin.bin" || fail "$id: a product with 1 or a sum with 0 is left"
        cmp -s "$TMP/minus.bin" "$TMP/twin.bin" || fail "$id: x - x is left"
        cmp -s "$TMP/other.bin" "$TMP/twin.bin" && fail "$id: control: another swizzle gives the same program"
        cmp -s "$TMP/scaled.bin" "$TMP/twin.bin" && fail "$id: control: a scale of 3 gives the same program"
    done
done
[ $status -eq 0 ] && echo "PASS: algebraic-simplification-complete"
exit $status
