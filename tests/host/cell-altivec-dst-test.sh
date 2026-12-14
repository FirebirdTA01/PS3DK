#!/usr/bin/env bash
# gcc-16.x 0095: the AltiVec data-stream touch builtins (vec_dst, vec_dstt,
# vec_dstst, vec_dststt) compile under the default ILP32 data model.  Before
# the patch the ILP32 pointer argument (SImode) met a Pmode (DImode) operand
# and the compiler stopped with an internal error in copy_to_mode_reg.
#
#  1. ILP32 (the default) and -mlp64, each at -O0 and -O2: the file compiles
#     and the output has every data-stream instruction (dst, dstt, dstst,
#     dststt, dss), for a pointer argument, a static array and a constant
#     address.
#
# usage: cell-altivec-dst-test.sh [--ppu-gcc <powerpc64-ps3-elf-gcc>]
#   With no argument: $PS3DEV's compiler; it skips without PS3DEV, or when that
#   compiler stops with an internal error on the ILP32 case (a compiler without
#   0095: the red control).  A named compiler never skips.  Exit 0 pass (or
#   skip), 1 fail, 2 usage or missing input.
set -u
gcc=""
while [ $# -gt 0 ]; do
    case $1 in
        --ppu-gcc) gcc=$2; shift 2 ;;
        *) echo "usage: $0 [--ppu-gcc <gcc>]"; exit 2 ;;
    esac
done
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
cat > "$work/t.c" <<'SRC'
#include <altivec.h>
static int buf[64];
void from_arg (const int *p)
{
  vec_dst (p, 0x01000100, 0);
  vec_dstt (p, 0x01000100, 1);
  vec_dstst (p, 0x01000100, 2);
  vec_dststt (p, 0x01000100, 3);
  vec_dss (0);
}
void from_static (void) { vec_dst (buf, 0x01000100, 1); }
void from_constant (void) { vec_dst ((const int *) 0x80001000, 0x01000100, 2); }
SRC
named=1
if [ -z "$gcc" ]; then
    named=0
    gcc="${PS3DEV:-}/ppu/bin/powerpc64-ps3-elf-gcc"
    [ -x "$gcc" ] || gcc="$gcc.exe"
    if [ -z "${PS3DEV:-}" ] || [ ! -x "$gcc" ]; then
        echo "SKIP: cell-altivec-dst-test (no PS3DEV compiler)"; exit 0
    fi
fi
[ -x "$gcc" ] || { echo "cell-altivec-dst: no compiler at '$gcc'"; exit 2; }

if [ "$named" = 0 ]; then
    if ! "$gcc" -O2 -mcpu=cell -maltivec -S -o "$work/probe.s" "$work/t.c" 2> "$work/probe.err" &&
        grep -q 'internal compiler error' "$work/probe.err"; then
        echo "SKIP: cell-altivec-dst-test (compiler without gcc-16.x 0095)"; exit 0
    fi
fi

status=0
for abi in "" "-mlp64"; do
    for opt in -O0 -O2; do
        name="${abi:-ilp32} $opt"
        if ! "$gcc" $opt -mcpu=cell -maltivec $abi -S -o "$work/t.s" "$work/t.c" 2> "$work/t.err"; then
            echo "FAIL: $name does not compile: $(grep -m1 -E 'error' "$work/t.err")"
            status=1; continue
        fi
        missing=""
        for insn in dst dstt dstst dststt dss; do
            grep -qE "^[[:space:]]+$insn[[:space:]]" "$work/t.s" || missing="$missing $insn"
        done
        n=$(grep -cE '^[[:space:]]+dst[[:space:]]' "$work/t.s")
        if [ -n "$missing" ]; then
            echo "FAIL: $name: missing$missing"; status=1
        elif [ "$n" -lt 3 ]; then
            echo "FAIL: $name: $n dst instructions, want 3 (argument, static, constant)"; status=1
        else
            echo "PASS: $name"
        fi
    done
done
[ "$status" = 0 ] && echo "cell-altivec-dst-test: PASS" || echo "cell-altivec-dst-test: FAIL"
exit $status
