#!/usr/bin/env bash
# Loads of unaligned vectors that keep the last whole vector for the next
# iteration (ppu 0103 and spu 0056 of patches/*/gcc-16.x; the repair of GCC
# PR127407, once ppu 0104 and spu 0057, is in the fixed branch commit).
#
#  gap    a load group with a gap: the kept vector is not next to the new one,
#         so no REALIGN_LOAD may take a vector from the iteration before.
#  rows   a block sum, 16 bytes of every 128: the same as gap.
#  halves the same with 8 shorts of every 64.  (N turns: a loop with a known
#         number is unrolled, and then no PHI is left to find.)
#  order  loads of what earlier iterations stored: not vectorised.
#  turn   one vector is one turn, and the arrays may overlap: GCC makes no check
#         for that, so no vector may be kept.
#  second every second element, the arrays may overlap: the check leaves out the
#         gap at the end, so no vector may be kept.
#  whole  (SPU) moves by whole vectors: must still keep the vector.
#  may    the same where the arrays may overlap: the check is right.
#
# tests/regression/vect-kept-vector checks the values of the first six, and of
# two more loops, on the PPU and the SPU.  whole and may are checked here only,
# in the dump.
#
# usage: vect-kept-vector-test.sh [--ps3dev DIR]
# Skips without PS3DEV.  Exit 0 pass (or skip), 1 fail, 2 usage.
set -u
ps3dev="${PS3DEV:-}"
while [ $# -gt 0 ]; do
    case "$1" in
        --ps3dev) ps3dev="$2"; shift 2 ;;
        *) echo "usage: $0 [--ps3dev DIR]" >&2; exit 2 ;;
    esac
done
[ -n "$ps3dev" ] || { echo "vect-kept-vector: SKIP (set PS3DEV or --ps3dev)"; exit 0; }
t=$(mktemp -d) || exit 1
trap 'rm -rf "$t"' EXIT
cat > "$t/a.c" <<'C'
void gap(int *restrict a, const int *restrict b, int n)
{
    for (int i = 0; i < n; i++) {
        a[4 * i] = b[16 * i + 1]; a[4 * i + 1] = b[16 * i + 2];
        a[4 * i + 2] = b[16 * i + 3]; a[4 * i + 3] = b[16 * i + 4];
    }
}
void order(int *restrict a, const int *restrict b, int n)
{
    for (int i = 0; i < n; i++) {
        a[4 * i + 8] = b[4 * i + 4] - a[4 * i + 3];
        a[4 * i + 9] = b[4 * i + 5] - a[4 * i + 4];
        a[4 * i + 10] = b[4 * i + 6] - a[4 * i + 5];
    }
}
int rows(const unsigned char *a, const unsigned char *b, int n)
{
    int sum = 0;
    for (int y = 0; y < n; y++)
        for (int x = 0; x < 16; x++) sum += __builtin_abs(a[128 * y + x] - b[128 * y + x]);
    return sum;
}
int halves(const short *a, int n)
{
    int sum = 0;
    for (int y = 0; y < n; y++)
        for (int x = 0; x < 8; x++) sum += a[64 * y + x];
    return sum;
}
void whole(int *restrict a, const int *restrict b, int n)
{
    for (int i = 0; i < n; i++) a[i] = b[i + 1];
}
void turn(int *a, const int *b, int n)
{
    a = __builtin_assume_aligned(a, 16);
    for (int i = 0; i < n; i++) {
        int x0 = b[4 * i], x1 = b[4 * i + 1], x2 = b[4 * i + 2], x3 = b[4 * i + 3];
        a[4 * i] = x0 + 1; a[4 * i + 1] = x1 + 1; a[4 * i + 2] = x2 + 1; a[4 * i + 3] = x3 + 1;
    }
}
__attribute__((optimize("vect-cost-model=unlimited")))
void second(int *a, const int *b, int n)
{
    for (int i = 0; i < n; i++) a[2 * i] = b[2 * i] + 1;
}
void may(int *a, const int *b, int n)
{
    for (int i = 0; i < n; i++) a[i] = b[i + 1] + 1;
}
C
# Prints "FUNCTION kept" or "FUNCTION fresh" for every REALIGN_LOAD: does its
# first vector come out of a PHI?
cat > "$t/scan.awk" <<'A'
/^;; Function / { f = $3; split("", phi) }
/^ *# .* = PHI </ { phi[$2] = 1 }
/ = REALIGN_LOAD </ { v = $0; sub(/.*REALIGN_LOAD </, "", v); sub(/[,>].*/, "", v); print f, (v in phi) ? "kept" : "fresh" }
A
bad=0; n=0
check() { n=$((n + 1)); [ "$1" = 0 ] || { echo "vect-kept-vector: FAIL $2"; bad=1; }; }
# scanner control: a dump with each of the two forms
printf ';; Function x (x)\n  # vect_1 = PHI <vect_2(3), vect_3(4)>\n  vect_4 = REALIGN_LOAD <vect_1, vect_2, vect_9>;\n  vect_5 = REALIGN_LOAD <vect_2, vect_1, vect_9>;\n' > "$t/control"
[ "$(awk -f "$t/scan.awk" "$t/control" | tr '\n' ' ')" = "x kept x fresh " ]; check $? "scanner control"
scan() {    # LABEL COMPILER FLAGS...
    local label=$1; shift
    "$@" -O3 -fdump-tree-optimized="$t/a.opt" -S -o /dev/null "$t/a.c" || { check 1 "$label: does not compile"; return; }
    awk -f "$t/scan.awk" "$t/a.opt" | sort -u > "$t/found"
    for f in gap rows halves; do
        ! grep -q "^$f kept" "$t/found"; check $? "$label: $f takes a vector from the iteration before"
    done
    ! grep -q '^order ' "$t/found"; check $? "$label: order is vectorised"
    # "fresh" must be there too: a loop that is not vectorised proves nothing
    ! grep -q '^turn kept' "$t/found" && grep -q '^turn fresh' "$t/found"; check $? "$label: turn keeps a vector that a store may change"
    ! grep -q '^second kept' "$t/found" && grep -q '^second fresh' "$t/found"; check $? "$label: second keeps a vector that a store may change"
    grep -q '^may kept' "$t/found"; check $? "$label: may loads whole vectors twice"
}
scan "ppu ilp32" "$ps3dev/ppu/bin/powerpc64-ps3-elf-gcc" -mcpu=cell
scan "ppu lp64" "$ps3dev/ppu/bin/powerpc64-ps3-elf-gcc" -mcpu=cell -mlp64
scan "spu" "$ps3dev/spu/bin/spu-elf-gcc"
grep -q '^whole kept' "$t/found"; check $? "spu: whole vectors are loaded twice"
[ $bad -eq 0 ] && echo "PASS: vect-kept-vector-test ($n checks)" || { echo "FAIL: vect-kept-vector-test"; exit 1; }
