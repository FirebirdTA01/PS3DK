#!/usr/bin/env bash
# gcc-16.x 0110: vec_splat of a vector in a register is one vsplt instruction.
# An unpatched compiler sends vector float through the stack (stvx, lwz, stw,
# lvewx, vspltw).
#
#  1. ILP32 (the default) and -mlp64, at -O1, -O2, -O3 and -Os: for every
#     element type and a first, middle and last lane, the function has exactly
#     one vsplt of the right width and lane, and no load or store.
#  2. vec_splat as an operand (a matrix times a vector): four vspltw and no
#     access to the stack.
#
# usage: cell-vec-splat-test.sh [--ppu-gcc <powerpc64-ps3-elf-gcc>]
#   With no argument: $PS3DEV's compiler; it skips without PS3DEV, or when that
#   compiler still stores the vector (a compiler without the patch).
#   A named compiler never skips.  Exit 0 pass (or skip), 1 fail, 2 usage.
set -u
gcc=""
while [ $# -gt 0 ]; do
    case $1 in
        --ppu-gcc) gcc=${2:?}; shift 2 ;;
        *) echo "usage: $0 [--ppu-gcc <gcc>]"; exit 2 ;;
    esac
done
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT

{
    echo '#include <altivec.h>'
    while IFS=: read -r name type lanes; do
        for l in $lanes; do
            echo "vector $type s_${name}_$l (vector $type v) { return vec_splat (v, $l); }"
        done
    done <<'T'
w_f:float:0 1 3
w_s:signed int:0 1 3
w_u:unsigned int:0 1 3
w_b:bool int:0 1 3
h_s:signed short:0 3 7
h_u:unsigned short:0 3 7
h_b:bool short:0 3 7
h_p:pixel:0 3 7
b_s:signed char:0 9 15
b_u:unsigned char:0 9 15
b_b:bool char:0 9 15
T
    cat <<'T'
vector float mulv (const vector float *m, vector float v)
{
  vector float r = vec_madd (m[0], vec_splat (v, 0), (vector float) { 0, 0, 0, 0 });
  r = vec_madd (m[1], vec_splat (v, 1), r);
  r = vec_madd (m[2], vec_splat (v, 2), r);
  return vec_madd (m[3], vec_splat (v, 3), r);
}
T
} > "$work/splat.c"

compile() { # OUT ARGS...
    local out=$1; shift
    "$gcc" -std=gnu99 -mcpu=cell -maltivec "$@" -S -o "$out" "$work/splat.c" 2> "$out.err"
}
# body FILE FUNC: the function's instructions, from .L.FUNC: to .size FUNC
body() { awk -v f="$2" '$0 == ".L." f ":" {on=1; next} on && $1 == ".size" && index($2, f ",") == 1 {exit} on && $1 ~ /^[a-z]/' "$1"; }

if [ -z "$gcc" ]; then
    if [ -z "${PS3DEV:-}" ]; then echo "SKIP: PS3DEV not set"; exit 0; fi
    gcc=$PS3DEV/ppu/bin/powerpc64-ps3-elf-gcc
    [ -x "$gcc" ] || [ -x "$gcc.exe" ] || { echo "SKIP: no PPU compiler under PS3DEV"; exit 0; }
    if compile "$work/probe.s" -O2 && body "$work/probe.s" s_w_f_1 | grep -q stvx; then
        echo "SKIP: $gcc stores the vector (no patch 0110)"; exit 0
    fi
fi

fail=0; checks=0
check() { # DESC RESULT(0 ok)
    checks=$((checks + 1))
    if [ "$2" -ne 0 ]; then echo "FAIL: $1"; fail=$((fail + 1)); fi
}
funcs=$(grep -o 's_[whb]_[a-z]_[0-9]*' "$work/splat.c")
for abi in "" -mlp64; do
    for opt in -O1 -O2 -O3 -Os; do
        tag="${abi:-ilp32} $opt"; s=$work/out.s
        compile "$s" $abi $opt; check "$tag compiles" $?
        for f in $funcs; do
            IFS=_ read -r _ w _ l <<< "$f"
            body "$s" "$f" | awk -v op="vsplt$w" -v lane="$l" '
                { split($2, o, ",") }
                $1 == op && o[3] == lane { n++; next }
                $1 != "blr" { other++ }
                END { exit !(n == 1 && !other) }'
            check "$tag: $f is one vsplt$w of lane $l" $?
        done
        body "$s" mulv | awk '
            $1 == "vspltw" { n++ }
            $1 ~ /^(stvx|stvewx|lvewx|stw|stfs|lwz|lfs)/ { mem++ }
            END { exit !(n == 4 && !mem) }'
        check "$tag: mulv has four vspltw and nothing through the stack" $?
    done
done

echo "cell-vec-splat-test: $checks checks, $((checks - fail)) pass, $fail fail"
[ $fail -eq 0 ] || exit 1
echo "PASS: cell-vec-splat-test"
