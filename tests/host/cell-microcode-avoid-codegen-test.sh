#!/usr/bin/env bash
# gcc-16.x 0087-0089 (+ the 0086 option): Cell avoids the always-microcoded
# instruction forms (record-form logical, sign-extending algebraic loads,
# load/store multiple) by default; -mgen-cell-microcode (opt-in) restores
# them.  This is a codegen check: compile a fixture that would normally
# hit each family, and assert the microcoded mnemonic is absent (default)
# and present (opt-in).
#
#  0. red control: the mnemonic IS present without the 0087/0088/0089 patches
#     (i.e. on a compiler that does NOT yet do the avoidance split), so a
#     test run that finds the mnemonic is reported as RED; the green case
#     asserts absence.  This is what the card's "red control" means: the
#     test discriminates between patched and un-patched compilers.
#  1. with the option on (default on Cell):
#       and. or. xor. sl. sr. sra. lha lwa lmw stmw   all absent
#  2. with -mgen-cell-microcode (opt-in):
#       at least one of them is present (the microcoded form is restored).
#
# usage: cell-microcode-avoid-codegen-test.sh [--ppu-gcc <powerpc64-ps3-elf-gcc>]
#   With no argument: $PS3DEV's compiler; it skips without PS3DEV or on
#   a compiler that does not have the -mgen-cell-microcode option.
#   A named compiler never skips.  Exit 0 pass (or skip), 1 fail, 2
#   usage or missing input.
set -u
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
gcc=""
while [ $# -gt 0 ]; do
    case $1 in
        --ppu-gcc) gcc=$2; shift 2 ;;
        *) echo "usage: $0 [--ppu-gcc <gcc>]"; exit 2 ;;
    esac
done
if [ -z "$gcc" ]; then
    gcc="${PS3DEV:-}/ppu/bin/powerpc64-ps3-elf-gcc"
    if [ -z "${PS3DEV:-}" ] || [ ! -x "$gcc" ]; then
        echo "SKIP: cell-microcode-avoid-codegen-test (no PS3DEV compiler)"; exit 0
    fi
    # Only a compiler that has the option (0086 already applied) is in scope;
    # a compiler whose -### does not show the option is an unpatched build
    # and is skipped, not failed (it is the red control).
    if ! "$gcc" -mgen-cell-microcode -E -x c /dev/null > /dev/null 2>&1; then
        echo "SKIP: cell-microcode-avoid-codegen-test (compiler lacks -mgen-cell-microcode; it is the red control)"
        exit 0
    fi
fi
[ -x "$gcc" ] || { echo "cell-microcode-avoid: no compiler at '$gcc'"; exit 2; }

status=0
ok()   { echo "cell-microcode-avoid: ok   $*"; }
fail() { echo "cell-microcode-avoid: FAIL $*"; status=1; }
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT

# A fixture that would emit at least one record-form logical or
# sign-extending load on a PPU compiler.  The 'b & c' + branch is the
# classic and. / rlwinm. record form; the 16-bit 'short s;
# (long)s' is the classic lha + extsh pair (which 0088 splits into
# lhz + extsh).  The 8-element int init in an auto local would be the
# classic stmw/lmw (the compiler only picks it if TARGET_MULTIPLE is on).
# One function per family, calibrated on the cell64lv2 compiler at -O2:
# each listed opt-in form appears with -mgen-cell-microcode (and on a
# compiler without 0086-0090) and is absent by default.
cat > "$work/fix.c" <<'FIX'
int f_andi(int x, int a, int b) { return (x & 3) ? a : b; }
int f_andis(int x, int a, int b) { return (x & 0x00ff0000) ? a : b; }
long f_lha(const short *p) { return p[3]; }
long f_lwa(const int *p) { return p[1]; }
int f_srawi(int x, int a, int b) { return (x >> 3) ? a : b; }
int f_or(int x, int y, int a, int b) { return (x | y) ? a : b; }
int f_extsb(signed char c, int a) { return c ? c : a; }
FIX

# dis <flags...> : run $gcc -S at the flags and leave the listing in
# $work/asm.s; returns 1 on any compiler failure.
dis() {
    local out; out=$("$gcc" "$@" -O2 -S "$work/fix.c" -o "$work/asm.s" 2>&1) || {
        echo "$out" | head -5 | sed 's/^/    /'
        return 1
    }
    return 0
}

# count <pattern> [flags...] : the number of asm.s lines that carry the
# given asm mnemonic (word-bounded, ignoring register/offset suffixes like
# andi./andis. or 'lha r5,0(r6)'.); returns the count; a compile failure
# gives an error.
count() {
    local pat=$1; shift
    if ! dis "$@"; then return 1; fi
    # grep -c prints 0 itself when nothing matches (and exits 1): do not add a second 0.
    grep -cE "(^|[^a-zA-Z0-9_.])${pat}([^a-zA-Z0-9_].*)?$" "$work/asm.s" 2>/dev/null || true
}

rows() {
    # Each row: <label> <absent|present> [flags...]
    #   absent:  no always-microcoded family may appear;
    #   present: each calibrated opt-in family must appear.
    local label=$1 want=$2; shift 2
    local flags=("$@")
    local bad=0
    if [ "$want" = absent ]; then
        for fam in "and\." "or\." "xor\." "andi\." "andis\." "rlwinm\." "rldicl\." "rldicr\."                    "sl[wd]\." "sr[wd]\." "sra[wd]i?\." "exts[bhw]\." "lhau?x?" "lwau?x?" "lmw" "stmw"; do
            local n; n=$(count "$fam" "${flags[@]}") || { fail "$label: compile failed for '$fam'"; return; }
            [ "$n" = 0 ] || { fail "$label: '$fam' = $n, want 0 (absent)"; bad=1; }
        done
    else
        for fam in "andi\." "rldicr\." "rldicl\." "lha" "lwa"; do
            local n; n=$(count "$fam" "${flags[@]}") || { fail "$label: compile failed for '$fam'"; return; }
            [ "$n" -ge 1 ] || { fail "$label: '$fam' = 0, want it back with the opt-in"; bad=1; }
        done
    fi
    [ $bad = 0 ] && ok "$label"
}

# Every widened split must still compile where it does NOT fire: non-mask
# andi. immediates (the only one-instruction form), mask immediates, and the
# other record-form families, at each -O level, in both data models, with
# and without the opt-in.  (x & 5) ? a : b at -O2 -mlp64 once ICEd in
# extract_constrain_insn.
cat > "$work/stress.c" <<'STRESS'
typedef long long ll; typedef unsigned long long ull;
int a1(int x,int a,int b){return (x&5)?a:b;}
int a2(int x,int a,int b){return (x&3)?a:b;}
int a3(int x,int a,int b){return (x&0x00ff0000)?a:b;}
int a4(int x,int a,int b){return (x&0x12345)?a:b;}
ll a5(ll x,ll a,ll b){return (x&5)?a:b;}
ll a6(ll x,ll a,ll b){return (x&0xff00ff)?a:b;}
ll a7(ll x,ll a,ll b){return (x&0xffff0000ffffLL)?a:b;}
int b1(int x,int y,int a,int b){return (x&y)?a:b;}
int b2(int x,int y,int a,int b){return (x|y)?a:b;}
int b3(int x,int y,int a,int b){return (x^y)?a:b;}
int b4(int x,int y,int a,int b){return (x&~y)?a:b;}
int c1(int x,int s,int a,int b){return (x<<s)?a:b;}
int c2(unsigned x,int s,int a,int b){return (x>>s)?a:b;}
int c3(int x,int a,int b){return (x>>3)?a:b;}
ll c4(ll x,int s,ll a,ll b){return (x<<s)?a:b;}
int d1(signed char c,int a){return c?c:a;}
int d2(short c,int a){return c?c:a;}
ll d3(ll v,ll a){int t=(int)v;return t?t:a;}
int d4(unsigned x,int a,int b){return (unsigned char)x?a:b;}
ll d5(ull x,ll a,ll b){return (unsigned)x?a:b;}
long e1(const short*p,long i){return p[i];}
long e2(const int*p,long i){return p[i];}
int g1(int x){int z=x&5; if(z<0) return 1; if(z) return z; return 2;}
STRESS
stress_bad=0
for abi in "" -mlp64; do for o in -O1 -O2 -O3 -Os; do for m in "" -mgen-cell-microcode; do
    if ! out=$("$gcc" $abi $o $m -S "$work/stress.c" -o "$work/stress.s" 2>&1); then
        fail "stress compile ${abi:-ilp32} $o ${m:-default}: $(echo "$out" | grep -m1 -E 'internal compiler error|error:')"
        stress_bad=1
    fi
done; done; done
[ $stress_bad = 0 ] && ok "stress: every record-form family compiles (2 data models x 4 -O levels x opt-in on/off)"

# default on Cell (the patch is ON; the option is at 0 = avoid)
rows "default (no -mgen/-mno) on Cell" absent
# explicit avoid
rows "explicit -mno-gen-cell-microcode" absent -mno-gen-cell-microcode
# opt-in: the microcoded form is restored
rows "-mgen-cell-microcode (opt-in)" present -mgen-cell-microcode

[ $status -eq 0 ] \
    && echo "PASS: cell-microcode-avoid-codegen-test" \
    || echo "FAIL: cell-microcode-avoid-codegen-test"
exit $status
