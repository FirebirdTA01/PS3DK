#!/usr/bin/env bash
# Comparisons with operators on vectors (a < b, a < b ? c : d) take a few
# instructions for the whole vector, and loops with a condition are vectorised.
# GCC took the vectors apart: 22 to 135 instructions.
#
# usage: spu-vector-compare-test.sh [--ps3dev DIR]
# Skips without PS3DEV.  Exit 0 pass (or skip), 1 fail, 2 usage.
set -u
ps3dev="${PS3DEV:-}"
while [ $# -gt 0 ]; do
    case "$1" in
        --ps3dev) ps3dev="$2"; shift 2 ;;
        *) echo "usage: $0 [--ps3dev DIR]" >&2; exit 2 ;;
    esac
done
[ -n "$ps3dev" ] || { echo "spu-vector-compare: SKIP (set PS3DEV or --ps3dev)"; exit 0; }
gcc=$ps3dev/spu/bin/spu-elf-gcc
bad=0; n=0
fail() { echo "spu-vector-compare: FAIL $*"; bad=1; }
count() { # count <element> <result> <expression>: instructions but the return
    printf '#include <stdint.h>\ntypedef %s V __attribute__((vector_size(16)));\ntypedef __typeof__((V){} < (V){}) M;\n%s f(V a, V b, V c, V d) { return %s; }\n' "$1" "$2" "$3" |
        "${gcc%gcc}g++" -x c++ -O2 -S -o - - 2>/dev/null |
        awk '/^_Z/ { on = 1; next } on && /^\t[a-z]/ && !/^\t(l?nop|hbrp?)/ { n++ } END { print n - 1 }'
}
# Types, and the most instructions for: ==, <, <=, min.  A choice is one more.
while read -r type equal less other least; do
    for op in "== $equal" "!= $other" "< $less" "> $less" "<= $other" ">= $other"; do
        set -- $op
        for form in "M|a $1 b|$2" "V|a $1 b ? c : d|$(($2 + 1))"; do
            IFS='|' read -r result expression most <<< "$form"
            n=$((n + 1)); got=$(count "$type" "$result" "$expression")
            [ "$got" -ge 1 ] && [ "$got" -le "$most" ] || fail "$type $expression: $got instructions, not $most"
        done
    done
    n=$((n + 1)); got=$(count "$type" V 'a < b ? a : b')
    [ "$got" -ge 1 ] && [ "$got" -le "$least" ] || fail "$type smaller of two: $got instructions, not $least"
done <<'ROWS'
float 1 1 3 2
int32_t 1 1 3 2
uint32_t 1 1 3 2
int16_t 1 1 3 2
uint16_t 1 1 3 2
int8_t 1 1 3 2
uint8_t 1 1 3 2
ROWS
loops=$("$gcc" -x c -O3 -fopt-info-vec -S -o /dev/null - 2>&1 <<'C' | grep -c 'loop vectorized'
void clamp(float *restrict o, const float *restrict a) { for (int i = 0; i < 1024; ++i) o[i] = a[i] < 0.f ? 0.f : a[i]; }
void most(int *restrict o, const int *restrict a, const int *restrict b) { for (int i = 0; i < 1024; ++i) o[i] = a[i] > b[i] ? a[i] : b[i]; }
int above(const unsigned char *a) { int n = 0; for (int i = 0; i < 1024; ++i) n += a[i] > 9; return n; }
void change(short *restrict o, const short *restrict a) { for (int i = 0; i < 1024; ++i) if (a[i] == 3) o[i] = 7; else o[i] = a[i]; }
C
)
n=$((n + 1)); [ "$loops" = 4 ] || fail "$loops of 4 loops with a condition are vectorised"
[ $bad -eq 0 ] && echo "PASS: spu-vector-compare-test ($n checks)" || { echo "FAIL: spu-vector-compare-test"; exit 1; }
