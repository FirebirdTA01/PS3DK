#!/usr/bin/env bash
# gcc-16.x 0097: the __int128 AltiVec select/permute/shift builtins are
# refused with a diagnostic on CellOS Lv-2, in both data models.  Cell has
# AltiVec but not VSX, and a vector __int128 has no AltiVec register mode,
# so before the patch vec_sel/vec_perm/vec_sld on a vector __int128 stopped
# the compiler with an internal error in copy_to_mode_reg.
#
#  1. ILP32 (the default) and -mlp64, each at -O0 and -O2: vec_sel, vec_perm
#     and vec_sld on a vector __int128 fail to compile (exit 1) with the
#     "requires the '-mvsx' option" error and no internal compiler error.
#  2. Same settings: the byte-, halfword- and word-element overloads of
#     vec_sel (which need no VSX) still compile (exit 0).
#  3. Same settings: a plain vector __int128 add, load and store still
#     compile (exit 0); only the three select/permute/shift builtins are
#     refused.
#  4. -mcpu=power7, both data models, -O0 and -O2: the signed vector
#     __int128 vec_sel(a, b, mask), vec_perm(a, b, control) and vec_sld(a, b,
#     8) forms compile (exit 0), with distinct a and b.  At -O2 the vec_sel
#     output contains xxsel.  This pins that the gate is VSX, not a
#     Power8-only condition: a compiler that gated these on P8V would fail
#     here even though it passes the Cell rows above.
#
# usage: cell-vsel-int128-test.sh [--ppu-gcc <powerpc64-ps3-elf-gcc>]
#   With no argument: $PS3DEV's compiler; it skips without PS3DEV, or when that
#   compiler does not print the 0097 error for row 1 at -mlp64 (a compiler
#   without 0097: the red control).  A named compiler never skips.  Exit 0
#   pass (or skip), 1 fail, 2 usage or missing input.
set -u
gcc=""
while [ $# -gt 0 ]; do
    case $1 in
        --ppu-gcc) gcc=$2; shift 2 ;;
        *) echo "usage: $0 [--ppu-gcc <gcc>]"; exit 2 ;;
    esac
done
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
# The three builtins that 0097 moves to the [vsx] stanza, on a vector __int128.
cat > "$work/int128.c" <<'SRC'
#include <altivec.h>
vector signed __int128 sel (vector signed __int128 a,
                            vector unsigned __int128 m)
{ return vec_sel (a, a, m); }
vector signed __int128 perm (vector signed __int128 a,
                             vector unsigned char c)
{ return vec_perm (a, a, c); }
vector signed __int128 sld (vector signed __int128 a,
                             vector signed __int128 b)
{ return vec_sld (a, b, 8); }
SRC
# The non-__int128 overloads of vec_sel, which need no VSX and must keep
# working: byte-, halfword- and word-element.
cat > "$work/vec32.c" <<'SRC'
#include <altivec.h>
vector unsigned char sel_b (vector unsigned char a,
                            vector unsigned char b,
                            vector unsigned char m)
{ return vec_sel (a, b, m); }
vector unsigned short sel_h (vector unsigned short a,
                             vector unsigned short b,
                             vector unsigned short m)
{ return vec_sel (a, b, m); }
vector unsigned int sel_w (vector unsigned int a,
                           vector unsigned int b,
                           vector unsigned int m)
{ return vec_sel (a, b, m); }
SRC
# A plain vector __int128 add, load and store: not refused by 0097.
cat > "$work/plain.c" <<'SRC'
#include <altivec.h>
__attribute__((aligned (16))) static vector signed __int128 buf;
vector signed __int128 add (vector signed __int128 a,
                            vector signed __int128 b)
{ return a + b; }
void store (vector signed __int128 v) { buf = v; }
vector signed __int128 load (void) { return buf; }
SRC
# The signed vector __int128 forms, with distinct a and b: these must compile
# on -mcpu=power7 (which has VSX), in both data models.
cat > "$work/p7.c" <<'SRC'
#include <altivec.h>
vector signed __int128 sel (vector signed __int128 a,
                            vector signed __int128 b,
                            vector unsigned __int128 m)
{ return vec_sel (a, b, m); }
vector signed __int128 perm (vector signed __int128 a,
                             vector signed __int128 b,
                             vector unsigned char c)
{ return vec_perm (a, b, c); }
vector signed __int128 sld (vector signed __int128 a,
                            vector signed __int128 b)
{ return vec_sld (a, b, 8); }
SRC
msg="requires the '-mvsx' option"
named=1
if [ -z "$gcc" ]; then
    named=0
    gcc="${PS3DEV:-}/ppu/bin/powerpc64-ps3-elf-gcc"
    [ -x "$gcc" ] || gcc="$gcc.exe"
    if [ -z "${PS3DEV:-}" ] || [ ! -x "$gcc" ]; then
        echo "SKIP: cell-vsel-int128-test (no PS3DEV compiler)"; exit 0
    fi
fi
[ -x "$gcc" ] || { echo "cell-vsel-int128-test: no compiler at '$gcc'"; exit 2; }

if [ "$named" = 0 ]; then
    "$gcc" -O2 -mcpu=cell -mlp64 -S -o "$work/probe.s" "$work/int128.c" 2> "$work/probe.err"
    if ! grep -q "$msg" "$work/probe.err"; then
        echo "SKIP: cell-vsel-int128-test (compiler without gcc-16.x 0097)"; exit 0
    fi
fi

status=0
for abi in "" "-mlp64"; do
    for opt in -O0 -O2; do
        name="${abi:-ilp32} $opt"
        "$gcc" $opt -mcpu=cell $abi -S -o "$work/i.s" "$work/int128.c" 2> "$work/i.err"; rc=$?
        if [ "$rc" -ne 1 ] || grep -q 'internal compiler error' "$work/i.err" || ! grep -q "$msg" "$work/i.err"; then
            echo "FAIL: $name __int128 select/permute/shift: exit $rc, want 1 with the -mvsx error: $(grep -m1 -E 'error' "$work/i.err")"
            status=1
        else
            echo "PASS: $name __int128 select/permute/shift is refused"
        fi
        if "$gcc" $opt -mcpu=cell $abi -S -o "$work/v.s" "$work/vec32.c" 2> "$work/v.err"; then
            echo "PASS: $name byte/halfword/word-element vec_sel compiles"
        else
            echo "FAIL: $name byte/halfword/word-element vec_sel: $(grep -m1 -E 'error' "$work/v.err")"; status=1
        fi
        if "$gcc" $opt -mcpu=cell $abi -S -o "$work/p.s" "$work/plain.c" 2> "$work/p.err"; then
            echo "PASS: $name plain __int128 add/load/store compiles"
        else
            echo "FAIL: $name plain __int128 add/load/store: $(grep -m1 -E 'error' "$work/p.err")"; status=1
        fi
    done
done

# Row 4: -mcpu=power7 has VSX, so the signed __int128 forms must compile.
# This is what catches a gate that is too strict (P8V instead of VSX).
for abi in "" "-mlp64"; do
    for opt in -O0 -O2; do
        name="power7 ${abi:-ilp32} $opt"
        if "$gcc" $opt -mcpu=power7 $abi -S -o "$work/p7.s" "$work/p7.c" 2> "$work/p7.err"; then
            echo "PASS: $name signed __int128 select/permute/shift compiles"
            if [ "$opt" = -O2 ] && ! grep -q 'xxsel' "$work/p7.s"; then
                echo "FAIL: $name vec_sel output has no xxsel"; status=1
            fi
        else
            echo "FAIL: $name signed __int128 select/permute/shift: $(grep -m1 -E 'error' "$work/p7.err")"; status=1
        fi
    done
done
[ "$status" = 0 ] && echo "cell-vsel-int128-test: PASS" || echo "cell-vsel-int128-test: FAIL"
exit $status
