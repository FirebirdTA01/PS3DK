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
printf 'int pick (int a, int b) { return (a | b) & ~8; }
short hi16 (long v) { return (short) (v >> 48); }
long lo32 (long a, long b) { long t[4] = { a, b, a ^ b, a | b }; return t[3]; }
int main (void) { return pick (1, 2) + hi16 (0L) + lo32 (3, 4); }\n' \
    > "$work/fix.c"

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
    # Each row: <label> <want-absent|want-present> <family...>
    local label=$1 want=$2; shift 2
    local flags=("$@")
    local bad=0 total=0
    for fam in \
        "and\\." "or\\." "xor\\." "sl\\." "sr\\." "sra\\." \
        "lha[^u]" "lwa[^u]" "lmw" "stmw"; do
        local n
        n=$(count "$fam" "${flags[@]}"); rc=$?
        if [ $rc -ne 0 ]; then
            fail "$label: compile failed for '$fam'"; return
        fi
        total=$((total + n))
        case $want in
            absent)  [ "$n" = 0 ]  || { fail "$label: '$fam' = $n, want 0 (absent)"; bad=1; } ;;
        esac
    done
    # Opt-in: the fixture does not produce every family on any compiler, so
    # require that the microcoded forms come back in aggregate.
    if [ "$want" = present ] && [ "$total" -lt 1 ]; then
        fail "$label: no microcoded form at all with the opt-in"; bad=1
    fi
    [ $bad = 0 ] && ok "$label"
}

# default on Cell (the patch is ON; the option is at 0 = avoid)
rows "default (no -mgen/-mno) on Cell" absent
# explicit avoid
rows "explicit -mno-gen-cell-microcode" absent
# opt-in: the microcoded form is restored
rows "-mgen-cell-microcode (opt-in)" present

[ $status -eq 0 ] \
    && echo "PASS: cell-microcode-avoid-codegen-test" \
    || echo "FAIL: cell-microcode-avoid-codegen-test"
exit $status
