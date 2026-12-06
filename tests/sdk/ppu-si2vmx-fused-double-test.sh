#!/usr/bin/env bash
# Codegen guard for GCC patch 0092: the vec_double2 multiply-add forms of the
# PPU <si2vmx.h> (si_dfma, si_dfms, si_dfnma, si_dfnms; spu_madd, spu_msub,
# spu_nmadd, spu_nmsub in <spu2vmx.h>) are always fused, as the SPU's
# instructions are.
#
# For each form, at -O0 and -O2, with default contraction and with
# -ffp-contract=off, in both data models: the body has no separate fmul (a
# rounded product) and uses a fused instruction for each of its two lanes (at -O0 any
# of fmadd / fmsub / fnmadd / fnmsub, with exact fneg of operands or result
# allowed).  At -O2 each form is exactly fmadd / fmsub / fnmadd / fnmsub with
# no fneg.  A fresh output per row; a
# compiler failure fails the row.  hello-spu2vmx-check checks the values
# against a real SPU on the console.
#
# Skips without PS3DEV.  Usage: tests/sdk/ppu-si2vmx-fused-double-test.sh [--ps3dev DIR] [-- EXTRA_CFLAGS...]
set -u

ps3dev="${PS3DEV:-}"
if [ "${1:-}" = --ps3dev ]; then ps3dev="${2:-}"; shift 2; fi
[ "${1:-}" = -- ] && shift
extra=("$@")
if [ -z "$ps3dev" ]; then
    echo "ppu-si2vmx-fused-double: SKIP (set PS3DEV or --ps3dev)"
    exit 0
fi
cxx="$ps3dev/ppu/bin/powerpc64-ps3-elf-g++"
[ -x "$cxx" ] || [ -x "$cxx.exe" ] || { echo "ppu-si2vmx-fused-double: FAIL (no $cxx)"; exit 1; }

work=$(mktemp -d)
trap 'rm -f "$work"/*.s "$work"/t.cpp; rmdir "$work" 2>/dev/null || true' EXIT
cat > "$work/t.cpp" <<'EOF'
#include <altivec.h>
#include <spu2vmx.h>
extern "C" {
qword t_dfma(qword a, qword b, qword c) { return si_dfma(a, b, c); }
qword t_dfms(qword a, qword b, qword c) { return si_dfms(a, b, c); }
qword t_dfnma(qword a, qword b, qword c) { return si_dfnma(a, b, c); }
qword t_dfnms(qword a, qword b, qword c) { return si_dfnms(a, b, c); }
}
EOF

fails=0
# Mnemonics (first field) of the instructions in function $2 of file $1.
body() { awk -v f="$2" '$0 ~ "^\\.?"f":$" {p=1; next} p && (/^\.LFE/ || /^\t\.size/) {p=0} p && /^\t[a-z]/ {print $1}' "$1"; }
# The form's own body: the t_ wrapper when inlined (-O2), else the out-of-line
# static si_ function it calls (-O0; C++ mangles it _ZL<len><name>...).
form() { local b; b=$(body "$1" "$2"); if echo "$b" | grep -qx bl; then body "$1" "_ZL[0-9]+$3[A-Za-z0-9_]*"; else echo "$b"; fi; }
row() {   # name, file, fn, si name, fused (regex), plain-O2 (1: exactly the fused op, no fneg)
    local b; b=$(form "$2" "$3" "$4")
    local ok=1
    [ -n "$b" ] || ok=0
    echo "$b" | grep -qx 'fmul' && ok=0
    # one fused operation per lane: two in each form (a lane-1-copies-lane-0
    # mutant has one)
    [ "$(echo "$b" | grep -Ecx "$5")" -ge 2 ] || ok=0
    if [ "$6" = 1 ]; then echo "$b" | grep -qx 'fneg' && ok=0; fi
    if [ $ok = 1 ]; then echo "ppu-si2vmx-fused-double: ok   $1"; else
        echo "ppu-si2vmx-fused-double: FAIL $1: $(echo $b | tr '\n' ' ')"; fails=$((fails + 1)); fi
}
for model in "" -mlp64; do
  for contract in "" -ffp-contract=off; do
    for opt in -O0 -O2; do
        s="$work/t${model}${contract}${opt}.s"
        if ! "$cxx" -maltivec $model $contract $opt "${extra[@]}" -S -o "$s" "$work/t.cpp"; then
            echo "ppu-si2vmx-fused-double: FAIL compile ${model:-ilp32} $contract $opt"; fails=$((fails + 1)); continue
        fi
        tag="${model:-ilp32}${contract:+ $contract} $opt"
        strict=0; [ $opt = -O2 ] && strict=1
        if [ $strict = 1 ]; then
            row "$tag si_dfma"  "$s" t_dfma  si_dfma  'fmadd' 1
            row "$tag si_dfms"  "$s" t_dfms  si_dfms  'fmsub' 1
            row "$tag si_dfnma" "$s" t_dfnma si_dfnma 'fnmadd' 1
            row "$tag si_dfnms" "$s" t_dfnms si_dfnms 'fnmsub' 1
        else   # unoptimised: any fused op; an fneg of an operand or result is exact
            row "$tag si_dfma"  "$s" t_dfma  si_dfma  'fn?m(add|sub)' 0
            row "$tag si_dfms"  "$s" t_dfms  si_dfms  'fn?m(add|sub)' 0
            row "$tag si_dfnma" "$s" t_dfnma si_dfnma 'fn?m(add|sub)' 0
            row "$tag si_dfnms" "$s" t_dfnms si_dfnms 'fn?m(add|sub)' 0
        fi
    done
  done
done
if [ $fails = 0 ]; then echo "ppu-si2vmx-fused-double: PASS"; exit 0; fi
echo "ppu-si2vmx-fused-double: FAIL ($fails rows)"
exit 1
