#!/usr/bin/env bash
# gcc-16.x 0102: a vector lane that is only compared with a constant is
# compared in the vector unit (splat + AltiVec record-form compare + CR6)
# instead of through a store to the stack and a scalar load.  The option
# -mlane-compare is on by default; -mno-lane-compare turns it off.
#
#  1. ILP32 (the default) and -mlp64, plain -O2 (and -O2 -mlane-compare,
#     which must give the same code): each of the 13
#     candidate functions below (two of them through a widening that keeps
#     the lane's value) contains an AltiVec record-form compare (vcmp*.) and
#     no stvx; each of the 6 functions that must stay scalar (a float lane, a
#     non-constant operand, a constant outside the element's range, a lane
#     with a second use, a signed lane widened to an unsigned type) contains
#     no vcmp*.  Generated rows add, for byte, halfword and word lanes and
#     each of <, <=, >, >=, a lane read into a named wider temporary: from a
#     signed lane to an unsigned type (must stay scalar: the value changes,
#     -1 becomes the largest value), to a signed type and from an unsigned
#     lane (both keep the value and are transformed).
#  2. Same data models, -O2 -mno-lane-compare (and -O2 -mlane-compare
#     -mno-lane-compare): no function contains vcmp*., and the candidates go
#     through the stack (stvx), so the option is what changes the code.
#  3. -O0 -mlane-compare: no vcmp*. (the pass runs only when optimizing).
#  An unpatched compiler fails rows 1 (no vector compare) and rejects the
#  option, so a named compiler without 0102 fails.
#  4. -mcpu=power8 -O2 -mlane-compare: no vcmp*. (direct moves exist there;
#     the pass is for targets without them).
#
# usage: cell-lane-compare-test.sh [--ppu-gcc <powerpc64-ps3-elf-gcc>]
#   With no argument: $PS3DEV's compiler; it skips without PS3DEV, or when that
#   compiler rejects -mlane-compare (a compiler without 0102: the red control).
#   A named compiler never skips.  Exit 0 pass (or skip), 1 fail, 2 usage or
#   missing input.
set -u
gcc=""
while [ $# -gt 0 ]; do
    case $1 in
        --ppu-gcc) gcc=$2; shift 2 ;;
        *) echo "usage: $0 [--ppu-gcc <gcc>]"; exit 2 ;;
    esac
done
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
cat > "$work/lanes.c" <<'SRC'
#include <altivec.h>
typedef vector signed int vsi; typedef vector unsigned int vui;
typedef vector signed short vss; typedef vector unsigned char vuc;
typedef vector float vf;
int w_eq_br(vsi v)   { if (vec_extract(v, 0) == 5) return 1; return 2; }
int w_ne_flag(vsi v) { return vec_extract(v, 1) != -40000; }
int w_gt_flag(vsi v) { return vec_extract(v, 2) > 7; }
int w_lt_br(vsi v)   { if (v[3] < -1) return 3; return 4; }
int w_ge_br(vsi v)   { if (v[1] >= 9) return 5; return 6; }
int w_le_br(vsi v)   { if (v[2] <= 0) return 7; return 8; }
int u_gt_br(vui v)   { if (v[0] > 0x80000000u) return 1; return 0; }
int u_lt_flag(vui v) { return v[3] < 3u; }
int h_lt_br(vss v)   { if (v[5] < -3) return 1; return 0; }
int b_eq_flag(vuc v) { return vec_extract(v, 3) == 200; }
int b_gt_br(vuc v)   { if (v[15] > 250) return 1; return 0; }
int f_gt(vf v)       { return vec_extract(v, 1) > 1.0f; }
int nonconst(vsi v, int k) { return v[0] == k; }
int range(vuc v)     { return v[0] == 300; }
int twouse(vsi v)    { int x = v[0]; return (x == 1) + x; }
/* widening a lane keeps its value: sign extension to a signed type, zero
   extension from an unsigned lane */
int sb_widen(vector signed char v) { int x = v[0]; return x < 5; }
int ub_widen(vuc v)  { unsigned int x = v[2]; if (x > 9u) return 1; return 0; }
/* widening a signed lane to an unsigned type changes its value (-1 becomes
   the largest value): the narrow compare would be wrong, so these must stay
   scalar */
int sb_to_uns(vector signed char v) { unsigned int x = v[0]; return x < 5; }
int sw_to_ull(vsi v) { unsigned long long x = v[1]; return x < 5; }
SRC
cands="w_eq_br w_ne_flag w_gt_flag w_lt_br w_ge_br w_le_br u_gt_br u_lt_flag h_lt_br b_eq_flag b_gt_br sb_widen ub_widen"
scalars="f_gt nonconst range twouse sb_to_uns sw_to_ull"
# Named-temporary widenings over every element width and ordered operator:
# a signed lane widened to an unsigned type must stay scalar (its value
# changes); the same lane widened to a signed type, and an unsigned lane
# widened to either, keep the value and are transformed.
for w in "signed char:b" "short:h" "int:w"; do
    et=${w%%:*}; k=${w##*:}
    wide="unsigned int"; swide="int"
    [ "$k" = w ] && { wide="unsigned long long"; swide="long long"; }
    for op in "lt:<" "le:<=" "gt:>" "ge:>="; do
        o=${op%%:*}; c=${op#*:}
        {
            printf 'int nu_%s_%s(vector %s v) { %s x = v[1]; return x %s 5; }\n' "$k" "$o" "$et" "$wide" "$c"
            printf 'int ns_%s_%s(vector %s v) { %s x = v[1]; return x %s 5; }\n' "$k" "$o" "$et" "$swide" "$c"
            printf 'int nz_%s_%s(vector unsigned %s v) { %s x = v[1]; return x %s 5; }\n' "$k" "$o" "${et#signed }" "$wide" "$c"
        } >> "$work/lanes.c"
        scalars="$scalars nu_${k}_$o"
        cands="$cands ns_${k}_$o nz_${k}_$o"
    done
done

if [ -z "$gcc" ]; then
    if [ -z "${PS3DEV:-}" ]; then echo "SKIP: PS3DEV not set"; exit 0; fi
    gcc=$PS3DEV/ppu/bin/powerpc64-ps3-elf-gcc
    [ -x "$gcc" ] || [ -x "$gcc.exe" ] || { echo "SKIP: no PPU compiler under PS3DEV"; exit 0; }
    if ! "$gcc" -mlane-compare -O2 -S -o /dev/null -x c - </dev/null >/dev/null 2>&1; then
        echo "SKIP: $gcc does not accept -mlane-compare (no 0102)"; exit 0
    fi
fi

fail=0; checks=0
# body FILE FUNC: the function's code, from .L.FUNC: to .size FUNC
body() { awk -v f="$2" '$0 == ".L." f ":" {on=1; next} on && $1 == ".size" && index($2, f ",") == 1 {exit} on' "$1"; }
compile() { # OUT ARGS...
    local out=$1; shift
    "$gcc" -std=gnu99 -mcpu=cell -maltivec "$@" -S -o "$out" "$work/lanes.c" 2> "$out.err"
}
check() { # DESC CONDITION-RESULT(0 ok)
    checks=$((checks + 1))
    if [ "$2" -ne 0 ]; then echo "FAIL: $1"; fail=$((fail + 1)); fi
}
has() { body "$1" "$2" | grep -Eq "$3"; }

for abi in "" "-mlp64"; do
    tag=${abi:-ilp32}
    on=$work/on$tag.s; off=$work/off$tag.s; neg=$work/neg$tag.s; o0=$work/o0$tag.s
    compile "$on" $abi -O2; check "$tag -O2 compiles" $?
    compile "$work/explicit$tag.s" $abi -O2 -mlane-compare; check "$tag -O2 -mlane-compare compiles" $?
    cmp -s "$on" "$work/explicit$tag.s"; check "$tag -mlane-compare is the default (same code as plain -O2)" $?
    compile "$off" $abi -O2 -mno-lane-compare; check "$tag -O2 -mno-lane-compare compiles" $?
    compile "$neg" $abi -O2 -mlane-compare -mno-lane-compare; check "$tag -mno-lane-compare compiles" $?
    compile "$o0" $abi -O0 -mlane-compare; check "$tag -O0 -mlane-compare compiles" $?
    for f in $cands; do
        has "$on" $f 'vcmp[a-z0-9]*\.'; check "$tag on: $f uses a record-form vector compare" $?
        ! has "$on" $f 'stvx'; check "$tag on: $f has no stvx" $?
        has "$off" $f 'stvx'; check "$tag off: $f goes through the stack (stvx)" $?
        ! has "$off" $f 'vcmp[a-z0-9]*\.'; check "$tag off: $f has no vector compare" $?
        ! has "$neg" $f 'vcmp[a-z0-9]*\.'; check "$tag -mno-lane-compare: $f has no vector compare" $?
        ! has "$o0" $f 'vcmp[a-z0-9]*\.'; check "$tag -O0: $f has no vector compare" $?
    done
    for f in $scalars; do
        ! has "$on" $f 'vcmp[a-z0-9]*\.'; check "$tag on: $f stays scalar" $?
    done
done
p8=$work/p8.s
"$gcc" -std=gnu99 -mcpu=power8 -O2 -mlane-compare -S -o "$p8" "$work/lanes.c" 2> "$p8.err"; check "power8 compiles" $?
for f in $cands; do
    ! has "$p8" $f 'vcmp[a-z0-9]*\.'; check "power8: $f untouched (direct moves exist)" $?
done

echo "cell-lane-compare-test: $checks checks, $((checks - fail)) pass, $fail fail"
[ $fail -eq 0 ] || exit 1
echo "PASS: cell-lane-compare-test"
