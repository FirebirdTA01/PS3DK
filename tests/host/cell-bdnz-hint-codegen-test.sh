#!/usr/bin/env bash
# gcc-16.x 0091: on Cell, a counted loop's bdnz carries the static taken
# hint (bdnz+) only when its trip count is a compile-time constant of at
# least 8; a constant count below 8, an unknown count and every other
# -mtune keep the plain bdnz.
#
#  1. -mcpu=cell: constant 8, 9 and 64 trips -> bdnz+; constant 7 -> bdnz;
#     a run-time count -> bdnz.
#  2. -mtune=power7: no bdnz+ anywhere.
#  3. the note the hint is keyed on records the body count: the 8-trip
#     loop's branch carries REG_DOLOOP_ITERS 8.
#  4. a constant count that rests on a noloop assumption is not hinted: an
#     unsigned loop from start to start + 8 (-fno-tree-loop-optimize, so the
#     doloop pass sees it whole) gets a run-time check that can reset the
#     count to 1 (start near the top of the range wraps), so plain bdnz.
#
# usage: cell-bdnz-hint-codegen-test.sh [--ppu-gcc <powerpc64-ps3-elf-gcc>]
#   With no argument: $PS3DEV's compiler; it skips without PS3DEV or on a
#   compiler without 0091 (no REG_DOLOOP_ITERS note in its RTL dump: the
#   red control).  A named compiler never skips.  Exit 0 pass (or skip),
#   1 fail, 2 usage or missing input.
set -u
gcc=""
while [ $# -gt 0 ]; do
    case $1 in
        --ppu-gcc) gcc=$2; shift 2 ;;
        *) echo "usage: $0 [--ppu-gcc <gcc>]"; exit 2 ;;
    esac
done
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
cat > "$work/t.c" <<'C'
extern volatile int a[128];
void t7(void)  { for (int i = 0; i < 7; i++)  a[i] = i; }
void t8(void)  { for (int i = 0; i < 8; i++)  a[i] = i; }
void t9(void)  { for (int i = 0; i < 9; i++)  a[i] = i; }
void t64(void) { for (int i = 0; i < 64; i++) a[i] = i; }
void tn(int n) { for (int i = 0; i < n; i++)  a[i] = i; }
C
flags=(-O2 -fno-tree-vectorize -fno-unroll-loops -S)
named=1
if [ -z "$gcc" ]; then
    named=0
    gcc="${PS3DEV:-}/ppu/bin/powerpc64-ps3-elf-gcc"
    [ -x "$gcc" ] || gcc="$gcc.exe"
    if [ -z "${PS3DEV:-}" ] || [ ! -x "$gcc" ]; then
        echo "SKIP: cell-bdnz-hint-codegen-test (no PS3DEV compiler)"; exit 0
    fi
fi
[ -x "$gcc" ] || { echo "cell-bdnz-hint: no compiler at '$gcc'"; exit 2; }
"$gcc" -mcpu=cell "${flags[@]}" -fdump-rtl-final -dumpdir "$work/" -o "$work/cell.s" "$work/t.c" \
    || { echo "cell-bdnz-hint: compile failed"; exit 2; }
if ! cat "$work"/*final* 2>/dev/null | grep -q REG_DOLOOP_ITERS; then
    if [ $named -eq 0 ]; then
        echo "SKIP: cell-bdnz-hint-codegen-test (compiler without 0091; it is the red control)"; exit 0
    fi
fi

status=0
ok()   { echo "cell-bdnz-hint: ok   $*"; }
fail() { echo "cell-bdnz-hint: FAIL $*"; status=1; }

# The counted branch of one function: its bdnz/bdnz+ mnemonic.
branch_of() {   # ASM FUNCTION
    awk -v f="$2" '
        $0 ~ "^\\.?" f ":" { on = 1; next }
        on && /^\.?t[0-9n]+:/ { on = 0 }
        on && $1 ~ /^bdn?z/ { print $1; exit }' "$1"
}
for case in "t7 bdnz" "t8 bdnz+" "t9 bdnz+" "t64 bdnz+" "tn bdnz"; do
    set -- $case
    got=$(branch_of "$work/cell.s" "$1")
    [ "$got" = "$2" ] && ok "-mcpu=cell $1: $got" || fail "-mcpu=cell $1: got '${got:-none}', want $2"
done

"$gcc" -mcpu=cell -mtune=power7 "${flags[@]}" -o "$work/p7.s" "$work/t.c" || { echo "cell-bdnz-hint: compile failed"; exit 2; }
n=$(grep -c 'bdnz+' "$work/p7.s" || true)
[ "$n" = 0 ] && ok "-mtune=power7: no bdnz+" || fail "-mtune=power7: $n bdnz+"

if cat "$work"/*final* | grep -A2 'REG_DOLOOP_ITERS' | grep -q '(const_int 8 '; then
    ok "the 8-trip loop's branch carries REG_DOLOOP_ITERS 8"
else
    fail "no REG_DOLOOP_ITERS 8 note in the final RTL"
fi

cat > "$work/w.c" <<'C'
volatile unsigned long long sink;
void wide_do(unsigned long long start)
{
    unsigned long long i = start, end = start + 8;
    do { sink = i; ++i; } while (i < end);
}
C
"$gcc" -mcpu=cell -O2 -fno-tree-loop-optimize -S -o "$work/w.s" "$work/w.c" || { echo "cell-bdnz-hint: compile failed"; exit 2; }
got=$(awk '$1 ~ /^bdn?z/ { print $1; exit }' "$work/w.s")
[ "$got" = "bdnz" ] && ok "noloop assumption (start..start+8, may wrap): plain bdnz"     || fail "noloop assumption: got '${got:-none}', want bdnz"

[ $status -eq 0 ] && echo "cell-bdnz-hint-codegen-test: PASS" || echo "cell-bdnz-hint-codegen-test: FAIL"
exit $status
