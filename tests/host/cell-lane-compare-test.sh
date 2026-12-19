#!/usr/bin/env bash
# gcc-16.x lane compare: a vector lane that is only compared with a constant,
# for a branch, is compared in the vector unit (splat + AltiVec record-form
# compare + branch on CR6) instead of through a store to the stack and a
# scalar load.  -mlane-compare is on by default; -mno-lane-compare turns it
# off.  A 0/1 value stays scalar: moving CR6 to a general register costs more
# on the Cell PPU than it saves.
#
#  1. ILP32 (the default) and -mlp64, plain -O2 (and -O2 -mlane-compare,
#     which must give the same code): each candidate (a branch to a call, for
#     every operator and element width, also through a widening that keeps the
#     lane's value) contains an AltiVec record-form compare (vcmp*.) and
#     neither stvx nor a move from the condition register, and has the right
#     lane, compare, operand order and CR6 bit; each function that
#     must stay scalar (a 0/1 value, a float lane, a non-constant operand, a
#     constant outside the element's range, a lane with a second use, a signed
#     lane widened to an unsigned type, where -1 becomes the largest value)
#     contains no vcmp*.
#  2. A count in a loop and the same count after a compare of whole vectors
#     stay branches: no move from the condition register.  With
#     -mno-lane-compare the second one is the old code, which has that move.
#  3. Same data models, -O2 -mno-lane-compare (and -O2 -mlane-compare
#     -mno-lane-compare): no function contains vcmp*., and the candidates go
#     through the stack (stvx), so the option is what changes the code.
#  4. -O0 -mlane-compare: no vcmp*. (the pass runs only when optimizing).
#  5. -mcpu=power8 -O2 -mlane-compare: no vcmp*. (direct moves exist there;
#     the pass is for targets without them).
#  An unpatched compiler fails 1 (no vector compare) and rejects the option,
#  so a named compiler without the patch fails.
#
# usage: cell-lane-compare-test.sh [--ppu-gcc <powerpc64-ps3-elf-gcc>]
#   With no argument: $PS3DEV's compiler; it skips without PS3DEV, or when that
#   compiler rejects -mlane-compare (a compiler without the patch: the red control).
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
void g(void);
int f_gt(vf v)       { if (vec_extract(v, 1) > 1.0f) g(); return 0; }
int nonconst(vsi v, int k) { if (v[0] == k) g(); return 0; }
int range(vuc v)     { if (v[0] == 300) g(); return 0; }
int twouse(vsi v)    { int x = v[0]; if (x == 1) g(); return x; }
int w_extract(vsi v) { if (vec_extract(v, 0) == 5) g(); return 0; }
int w_big(vsi v)     { if (vec_extract(v, 1) != -40000) g(); return 0; }
int u_big(vui v)     { if (v[0] > 0x80000000u) g(); return 0; }
int b_last(vuc v)    { if (v[15] > 250) g(); return 0; }
int count(const vsi *v, int n) { int c = 0; for (int i = 0; i < n; i++) { vsi x = v[i] + v[i]; if (x[2] == 52) c++; } return c; }
int count_all(const vsi *v, int n) { int c = 0; for (int i = 0; i < n; i++) if (vec_all_eq(v[i], v[0])) c++; return c; }
SRC
cands="w_extract w_big u_big b_last"
specs="w_extract:w:0:equ:eq w_big:w:1:equ:ne u_big:w:0:gtu:gt b_last:b:15:gtu:gt"
scalars="f_gt nonconst range twouse"
# Every element width and operator, the lane read into a named temporary of
# its own type or a wider one.  br_ functions branch to a call, va_ functions
# return the 0/1 value.
for w in "signed char:b" "short:h" "int:w"; do
    et=${w%%:*}; k=${w##*:}; ut="unsigned ${et#signed }"
    wide="unsigned int"; swide="int"
    [ "$k" = w ] && { wide="unsigned long long"; swide="long long"; }
    for op in "eq:==" "ne:!=" "lt:<" "le:<=" "gt:>" "ge:>="; do
        o=${op%%:*}; c=${op#*:}
        # name : lane type : temporary's type : compared in the vector unit
        for t in "s:$et:$et:y" "u:$ut:$ut:y" "ss:$et:$swide:y" "uu:$ut:$wide:y" "su:$et:$wide:n"; do
            IFS=: read -r n lt tt vec <<< "$t"
            {
                printf 'int br_%s_%s_%s(vector %s v) { %s x = v[1]; if (x %s 5) g(); return 0; }\n' "$k" "$n" "$o" "$lt" "$tt" "$c"
                printf 'int va_%s_%s_%s(vector %s v) { %s x = v[1]; return x %s 5; }\n' "$k" "$n" "$o" "$lt" "$tt" "$c"
            } >> "$work/lanes.c"
            scalars="$scalars va_${k}_${n}_$o"
            # == and != with a small constant: the widening does not matter
            if [ "$vec" = y ]; then cands="$cands br_${k}_${n}_$o"
                case $o:$n in eq:*|ne:*) kind=equ ;; *:s*) kind=gts ;; *) kind=gtu ;; esac
                specs="$specs br_${k}_${n}_$o:$k:1:$kind:$o"
            elif [ "$o" != eq ] && [ "$o" != ne ]; then scalars="$scalars br_${k}_${n}_$o"; fi
        done
    done
done

if [ -z "$gcc" ]; then
    if [ -z "${PS3DEV:-}" ]; then echo "SKIP: PS3DEV not set"; exit 0; fi
    gcc=$PS3DEV/ppu/bin/powerpc64-ps3-elf-gcc
    [ -x "$gcc" ] || [ -x "$gcc.exe" ] || { echo "SKIP: no PPU compiler under PS3DEV"; exit 0; }
    if ! "$gcc" -mlane-compare -O2 -S -o /dev/null -x c - </dev/null >/dev/null 2>&1; then
        echo "SKIP: $gcc does not accept -mlane-compare (no patch 0102)"; exit 0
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
# exact FILE FUNC WIDTH(b|h|w) LANE KIND(equ|gts|gtu) REL: the splat of the
# right lane, the right compare with the operands in the right order, and a
# branch on the CR6 bit that belongs to it.  "All true" is the lt bit, "none
# true" the eq bit:  lane > C is all(lane, C), lane >= C is none(C, lane),
# lane < C is all(C, lane), lane <= C is none(lane, C).  The compiler may
# write > as >= and < as <= with the next constant.  Any registers.
exact() {
    body "$1" "$2" | awk -v w="$3" -v lane="$4" -v kind="$5" -v rel="$6" '
        { gsub(/[ \t]+/, " "); sub(/^ /, ""); split($2, o, ",") }
        $1 == "vsplt" w && o[3] == lane { r = o[1]; next }
        $1 == "vcmp" kind w "." && r != "" { first = o[2] == r; second = o[3] == r; next }
        $1 ~ /^b(lt|ge|eq|ne)(lr)?[-+]?$/ && o[1] == 6 && (first || second) {
            all = $1 ~ /^b(lt|ge)/
            if (rel == "eq") ok = all; else if (rel == "ne") ok = !all
            else if (rel ~ /^g/) ok = (first && all) || (second && !all)
            else ok = (second && all) || (first && !all)
            exit }
        END { exit !ok }'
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
        ! has "$on" $f 'mfo?crf?'; check "$tag on: $f does not move the condition register" $?
        has "$off" $f 'stvx'; check "$tag off: $f goes through the stack (stvx)" $?
        ! has "$off" $f 'vcmp[a-z0-9]*\.'; check "$tag off: $f has no vector compare" $?
        ! has "$neg" $f 'vcmp[a-z0-9]*\.'; check "$tag -mno-lane-compare: $f has no vector compare" $?
        ! has "$o0" $f 'vcmp[a-z0-9]*\.'; check "$tag -O0: $f has no vector compare" $?
    done
    for s in $specs; do
        IFS=: read -r f w l kind rel <<< "$s"
        exact "$on" $f $w $l $kind $rel; check "$tag on: $f compares lane $l ($kind$w, $rel) and branches on its CR6 bit" $?
    done
    exact "$on" count w 2 equ eq; check "$tag on: count compares lane 2 and branches on its CR6 bit" $?
    body "$on" count_all | grep -A9 'vcmpequw\.' | grep -Eq '[[:space:]]b(lt|ge)[-+]?[[:space:]]+6,'; check "$tag on: count_all branches on the CR6 lt bit" $?
    for f in count count_all; do
        has "$on" $f 'vcmp[a-z0-9]*\.'; check "$tag on: $f uses a record-form vector compare" $?
        ! has "$on" $f 'mfo?crf?|stvx'; check "$tag on: $f stays a branch" $?
    done
    for s in "$off" "$neg"; do
        ! has "$s" count 'vcmp[a-z0-9]*\.'; check "$tag off: count has no vector compare" $?
        has "$s" count_all 'mfo?crf?'; check "$tag off: count_all moves the condition register, as before" $?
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
