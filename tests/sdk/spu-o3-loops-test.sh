#!/usr/bin/env bash
# Two kinds of loops that the SPU compiler got wrong at -O3 (spu 0062 to 0064
# of patches/spu/gcc-16.x).
#
#  near    bytes of a local array.  One register was the start of the frame on
#          one path and start + i on the other, and counted as a 16-byte
#          aligned pointer, so a byte was stored at offset 0 instead of i.
#          Read from the RTL dump of the reginfo pass: a register that is set
#          twice may not carry the pointer flag (reg/f).  The source has no
#          pointer variable, which could carry it rightly.
#  negate  -x for two 64-bit integers.  Done on all 128 bits at once, the
#          borrow went from one into the other.  Must be one negation of a
#          vector, and one vector must not take more than 8 instructions
#          (6 now, 15 before; nop, hints and the return not counted).
#
# tests/regression/spu-o3-loops checks the values on the SPU.
#
# usage: spu-o3-loops-test.sh [--ps3dev DIR]
# Skips without PS3DEV.  Exit 0 pass (or skip), 1 fail, 2 usage.
set -u
ps3dev="${PS3DEV:-}"
while [ $# -gt 0 ]; do
    case "$1" in
        --ps3dev) [ $# -ge 2 ] || { echo "usage: $0 [--ps3dev DIR]" >&2; exit 2; }; ps3dev="$2"; shift 2 ;;
        *) echo "usage: $0 [--ps3dev DIR]" >&2; exit 2 ;;
    esac
done
[ -n "$ps3dev" ] || { echo "spu-o3-loops: SKIP (set PS3DEV or --ps3dev)"; exit 0; }
gcc=$ps3dev/spu/bin/spu-elf-gcc
t=$(mktemp -d) || exit 1
trap 'rm -rf "$t"' EXIT
cat > "$t/a.c" <<'C'
typedef long long v2di __attribute__((vector_size(16)));
void fill(unsigned char *);
void near(int n)
{
    unsigned char l[32] __attribute__((aligned(16)));
    fill(l);
    for (int i = 0; i < n / 2; i++) l[i + 1] += l[i + 5];
    for (int i = 0; i < n; i++) { l[i + 1] = l[i] & 4 ? l[i] : 0; l[i + 7] = l[i]; }
    fill(l);
}
void negate(long long *a, int n)
{
    a = __builtin_assume_aligned(a, 16);
    for (int i = 0; i < n; i++) a[i] = -a[i];
}
v2di negate2(v2di a) { return -a; }
C
# Prints "FUNCTION REGISTER" for every pseudo register (130 and up) that an
# RTL dump sets twice and marks as a pointer.
cat > "$t/twice.awk" <<'A'
/^;; Function / { split("", seen); f = $3 }
/\(set \(reg\/[a-z\/]*:SI [0-9]+/ {
    flags = $0; sub(/.*\(set \(reg\//, "", flags); r = flags; sub(/:.*/, "", flags)
    sub(/^[^ ]* /, "", r); sub(/[^0-9].*/, "", r)
    if (flags ~ /f/ && r + 0 >= 130 && ++seen[r] == 2) print f, r
}
A
bad=0; n=0
check() { n=$((n + 1)); [ "$1" = 0 ] || { echo "spu-o3-loops: FAIL $2"; bad=1; }; }
printf ';; Function x (x)\n(insn 1 (set (reg/f:SI 200)\n(insn 2 (set (reg/v/f:SI 201 [ l ])\n(insn 3 (set (reg/v/f:SI 201 [ l ])\n(insn 4 (set (reg/v:SI 202)\n(insn 5 (set (reg/v:SI 202)\n;; Function y (y)\n(insn 1 (set (reg/f:SI 200)\n' > "$t/control"
[ "$(awk -f "$t/twice.awk" "$t/control")" = "x 201" ]; check $? "scanner control"
if "$gcc" -O3 -fdump-rtl-reginfo="$t/rtl" -fdump-tree-optimized="$t/opt" -S -o "$t/a.s" "$t/a.c"; then
    grep -q '^;; Function near ' "$t/rtl" && grep -q '(set (reg/[a-z/]*:SI' "$t/rtl"; check $? "no RTL dump to read"
    found=$(awk -f "$t/twice.awk" "$t/rtl" | grep '^near ' | tr '\n' ' ')
    [ -z "$found" ]; check $? "near: set twice and marked as a pointer: $found"
    awk '/^;; Function / { f = $3 } f == "negate"' "$t/opt" > "$t/negate"
    grep -q ' = -vect' "$t/negate"; check $? "negate: no negation of a vector"
    ! grep -q 'int128' "$t/negate"; check $? "negate: two integers are negated as one of 128 bits"
    k=$(sed -n '/^negate2:/,/\.size/p' "$t/a.s" | grep -E '^[[:space:]]+[a-z]' | grep -cvwE 'l?nop|hbr|hbrr|hbrp|bi')
    [ "$k" -gt 0 ] && [ "$k" -le 8 ]; check $? "negate2: $k instructions"
else
    check 1 "does not compile"
fi
[ $bad -eq 0 ] && echo "PASS: spu-o3-loops-test ($n checks)" || { echo "FAIL: spu-o3-loops-test"; exit 1; }
