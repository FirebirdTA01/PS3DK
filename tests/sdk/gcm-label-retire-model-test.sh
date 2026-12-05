#!/usr/bin/env bash
# gcm-label-retire-model-test.sh - host checks for the label-retire sample's
# pure model (samples/gcm/hello-ppu-gcm-label-retire/source/retire_model.h):
# pixel classes, colours, the image comparison, the segment poison the
# sample writes and the command-segment walker.  Five mutant copies of the
# model (no per-frame colour rotation; the walker's CALL, class or extent
# check removed; a non-NOP segment poison) must each fail.
set -euo pipefail
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
CC=${CC:-cc}
fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }
command -v "$CC" >/dev/null 2>&1 || fail "no host C compiler ($CC)"
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
model="$root/samples/gcm/hello-ppu-gcm-label-retire/source/retire_model.h"
host="$root/tests/sdk/gcm-label-retire-model-host.c"
flags=(-std=gnu11 -O2 -Wall -Wextra -Werror)

# Real model: every check passes.
mkdir -p "$work/real"
cp "$model" "$work/real/"
"$CC" "${flags[@]}" -I"$work/real" "$host" -o "$work/real/t"
rc=0; "$work/real/t" > "$work/real.log" 2>&1 || rc=$?
cat "$work/real.log"
[[ $rc -eq 0 ]] || fail "real model: expected exit 0, got $rc"
grep -q '^label-retire model: 0 failure(s)$' "$work/real.log" || fail "real model: no zero-failure line"

# Mutants: each edit must change the copy and make the checks fail.
mutant() {
    local name=$1 from=$2 to=$3 expect=$4
    mkdir -p "$work/$name"
    sed "s/$from/$to/" "$model" > "$work/$name/retire_model.h"
    cmp -s "$model" "$work/$name/retire_model.h" && fail "mutant $name: edit changed nothing"
    "$CC" "${flags[@]}" -I"$work/$name" "$host" -o "$work/$name/t"
    rc=0; "$work/$name/t" > "$work/$name.log" 2>&1 || rc=$?
    [[ $rc -eq 1 ]] || fail "mutant $name: expected exit 1, got $rc"
    grep -q "FAIL $expect" "$work/$name.log" || fail "mutant $name: '$expect' did not fail"
    echo "  PASS mutant $name rejected ($expect)"
}
mutant no-rotation 'unsigned k = (i + f) \& 7u;' 'unsigned k = (i + (f \& 0u)) \& 7u;' 'a slot read one use late'
mutant no-call-check 'if ((h \& 3u) == 2u) return -4;' '(void)0;' 'walker: CALL is rejected'
mutant no-class-check 'if ((h >> 29) != 0u \&\& (h >> 29) != 2u) return -7;' '(void)0;' 'walker: class bits 100 are rejected'
mutant no-extent-check 'if (count > n - i - 1u) return -8;' '(void)0;' 'walker: a count past the segment end'
mutant header-poison '{ (void)k; return 0u; }' '{ return 0x00041ffcu | (k \& 0u); }' 'segment poison: every word is a NOP header'

echo "gcm-label-retire-model-test: PASS"
