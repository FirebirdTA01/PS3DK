#!/usr/bin/env bash
# With --simplify-all, removing an operation that does nothing (x * 1 + 0)
# never costs a fragment program time through registers.
#
# Without the operation a value can live longer, and the program then needs
# more registers.  Above 17 registers each step of floor(384 / count) costs
# time on the PS3.  So the compiler also looks at the program with every such
# operation kept, and then at those with a single one kept, and takes the form
# with the lowest product of instructions and register time.
#
# The shader below has one operation that decides its register count.  With
# two more around it, the compiler must keep this one and remove the others:
# byte for byte the program of the twin that has the deciding one only.
# Controls: RSX_FP_FORMS=1 (no other form is looked at) needs more registers,
# and a program that needs few registers is the same with and without it.
#
# If a later change of the compiler makes the plain form as good, the test says
# so: it then needs another shader.
#
# Usage: fp-simplification-registers-test.sh <rsx-cg-compiler>
set -u
CC="${1:?usage: $0 <rsx-cg-compiler>}"
TMP=$(mktemp -d) || exit 1
trap 'rm -f "$TMP"/*.cg "$TMP"/*.bin "$TMP"/log; rmdir "$TMP"' EXIT
status=0
fail() { echo "FAIL: $*" >&2; status=1; }

# shader NAME FIRST DECIDING LAST : "keep" or "" (nothing) at three places
shader() {
    cat > "$TMP/$1.cg" <<EOF
float4 keep(float4 x, float add, float scale) { return x * scale + add; }
float4 none(float4 x, float add, float scale) { return x; }
float4 main(float4 t : TEXCOORD0, float4 d : TEXCOORD1, uniform sampler2D s : TEXUNIT0) : COLOR
{
    float4 v0 = $2(tex2D(s, t.xy * 1.0), 0.0, 1.0);
    float4 v1 = tex2D(s, t.xy * 2.0);
    float4 v2 = tex2D(s, t.xy * 3.0);
    float4 v3 = (v2 * t + d);
    float4 v4 = (v0 * t + d);
    float4 v5 = (v3 * t + d);
    float4 v6 = (v3 * t + d);
    float4 v7 = (v0 * t + d);
    float4 v8 = (v1 * t + d);
    float4 v9 = tex2D(s, t.xy * 11.0);
    float4 v10 = (v3 * t + d);
    float4 v11 = (v8 * t + d);
    float4 v12 = tex2D(s, t.xy * 16.0);
    float4 v13 = tex2D(s, t.xy * 20.0);
    float4 v14 = (v4 * t + d);
    float4 v15 = tex2D(s, t.xy * 22.0);
    float4 v16 = tex2D(s, t.xy * 23.0);
    float4 v17 = (v5 * t + d);
    float4 v18 = tex2D(s, t.xy * 25.0);
    float4 v19 = $3(tex2D(s, t.xy * 28.0), 0.0, 1.0);
    float4 v20 = tex2D(s, t.xy * 29.0);
    float4 v21 = (v6 * t + d);
    float4 v22 = tex2D(s, t.xy * 31.0);
    float4 v23 = tex2D(s, t.xy * 33.0);
    float4 v24 = tex2D(s, t.xy * 34.0);
    float4 v25 = (v16 * t + d);
    float4 v26 = (v20 * t + d);
    float4 v27 = tex2D(s, t.xy * 41.0);
    float4 o = 0;
    o = o * 0.5 + v17.x * v23;
    o = o * 0.5 + (max(v7, v15));
    o = o * 0.5 + v27 * v13;
    o = o * 0.5 + (max(v12, v11));
    o = o * 0.5 + v26 * v22;
    o = o * 0.5 + (v9.x * v13);
    o = o * 0.5 + v11.x * v8;
    o = o * 0.5 + v0.wzyx - v12;
    o = o * 0.5 + v21.wzyx - v10;
    o = o * 0.5 + v23.x * v27;
    o = o * 0.5 + (v2.wzyx - v0);
    o = o * 0.5 + v25 * v14;
    o = o * 0.5 + (v3.wzyx - v24);
    o = o * 0.5 + v18.wzyx - v20;
    o = o * 0.5 + v19.wzyx - v23;
    return $4(o, 0.0, 1.0);
}
EOF
}

# build NAME SOURCE [ENV...] : the program, and REGISTERS of it
build() {
    local name=$1 source=$2 offset; shift 2
    if ! env "$@" "$CC" --simplify-all -p sce_fp_rsx --emit-container "$TMP/$name.bin" "$TMP/$source.cg" > "$TMP/log" 2>&1 ||
       [ ! -s "$TMP/$name.bin" ]; then
        fail "$source does not compile"; cat "$TMP/log" >&2; exit 1
    fi
    offset=$((16#$(od -An -tx1 -j20 -N4 "$TMP/$name.bin" | tr -d ' \n')))
    REGISTERS=$(od -An -tu1 -j$((offset + 18)) -N1 "$TMP/$name.bin" | tr -d ' ')
}

shader three    keep keep keep
shader deciding none keep none
shader without  none none none
build three three;              chosen=$REGISTERS
build deciding deciding
build plain three RSX_FP_FORMS=1; plain=$REGISTERS
build without without
echo "registers: $plain with every operation removed, $chosen in the chosen form"
[ "$chosen" -lt "$plain" ] || fail "the chosen form does not need fewer registers"
[ "$plain" -gt 17 ] || fail "the plain form has at most 17 registers: another shader is needed"
cmp -s "$TMP/three.bin" "$TMP/deciding.bin" || fail "not the form with only the deciding operation kept"
cmp -s "$TMP/plain.bin" "$TMP/without.bin" || fail "control: RSX_FP_FORMS=1 leaves an operation"
cmp -s "$TMP/three.bin" "$TMP/plain.bin" && fail "control: both forms are the same program"

cat > "$TMP/small.cg" <<EOF
float4 keep(float4 x, float add, float scale) { return x * scale + add; }
float4 main(float4 t : TEXCOORD0, float4 d : TEXCOORD1) : COLOR
{ return keep(t, 0.0, 1.0) * keep(d, 0.0, 1.0) + keep(t.wzyx, 0.0, 1.0); }
EOF
build small small
build smallplain small RSX_FP_FORMS=1
cmp -s "$TMP/small.bin" "$TMP/smallplain.bin" || fail "a program with few registers keeps an operation that does nothing"

[ $status -eq 0 ] && echo "PASS: fp-simplification-registers"
exit $status
