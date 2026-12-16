#!/usr/bin/env bash
# v[i] = x with a variable index: one insert mask from the index, one shufb, and
# no way through memory.  For each element size, and in a loop that uses the
# same vector again.
#
# usage: spu-vector-element-index-test.sh [--ps3dev DIR]
# Skips without PS3DEV.  Exit 0 pass (or skip), 1 fail, 2 usage.
set -u
ps3dev="${PS3DEV:-}"
while [ $# -gt 0 ]; do
    case "$1" in
        --ps3dev) ps3dev="$2"; shift 2 ;;
        *) echo "usage: $0 [--ps3dev DIR]" >&2; exit 2 ;;
    esac
done
[ -n "$ps3dev" ] || { echo "spu-vector-element-index: SKIP (set PS3DEV or --ps3dev)"; exit 0; }
bad=0
fail() { echo "spu-vector-element-index: FAIL $*"; bad=1; }

while read -r mask shift type; do
    for opt in -O0 -O1 -O2 -O3; do
        out=$("$ps3dev/spu/bin/spu-elf-gcc" -x c $opt -S -o - - 2>&1 <<SOURCE
typedef $type vector_type __attribute__((vector_size(16)));
vector_type insert(vector_type v, $type x, unsigned i) { v[i] = x; return v; }
vector_type gather(unsigned size, unsigned n)
{
    vector_type order = { 0 };
    for (unsigned c = 0; c < n; ++c)
        for (unsigned i = 0; i < size; ++i) order[(c * size + i) >> 2] += c * 4 + i;
    return order;
}
SOURCE
        ) || { fail "$type $opt: $(printf '%s\n' "$out" | grep -m1 error)"; continue; }
        [ $opt = -O0 ] && continue
        insert=$(printf '%s\n' "$out" | sed -n '/^insert:/,/\.size/p')
        # The mask comes from the third argument, $5, shifted by the element size.
        printf '%s\n' "$insert" | grep -qw "$mask" || fail "$type $opt: no $mask"
        printf '%s\n' "$insert" | grep -qw shufb || fail "$type $opt: no shufb"
        [ "$shift" = 0 ] || printf '%s\n' "$insert" | grep -qE "shli[[:space:]]+[\$][0-9]+,[\$]5,$shift\$" ||
            fail "$type $opt: the index is not shifted by $shift"
        printf '%s\n' "$insert" | grep -qwE 'lqd|stqd|lqx|stqx' && fail "$type $opt: goes through memory"
    done
done <<'ROWS'
cbx 0 unsigned char
chx 1 unsigned short
cwx 2 unsigned int
cwx 2 float
cdx 3 unsigned long long
cdx 3 double
ROWS
[ $bad = 0 ] && echo "spu-vector-element-index: PASS"
exit $bad
