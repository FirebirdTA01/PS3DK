#!/usr/bin/env bash
# gcm-cg-strip-test.sh — cellGcmCgStripBranchesFromFragmentUCode via
# tests/sdk/gcm-cg-strip-host.c built with sdk/libgcm_cmd/src/gcm_cg_strip.c.
#
# Then mutants of gcm_cg_strip.c, each one sed edit, prove the checks bite:
# each must exit exactly 1 and fail the check named for it.
set -euo pipefail
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
CC=${CC:-cc}
fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }
command -v "$CC" >/dev/null 2>&1 || fail "no host C compiler ($CC)"
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
src="$root/sdk/libgcm_cmd/src/gcm_cg_strip.c"

build() {   # build OUTPUT SOURCE
    local fl=(-std=gnu11 -Wall -Wextra -Werror -O2 -DATTRIBUTE_PRXPTR=
              -I"$root/sdk/include" -I"$root/sdk/libgcm_cmd/include")
    "$CC" "${fl[@]}" -c "$2" -o "$1-strip.o"
    "$CC" "${fl[@]}" -c "$root/tests/sdk/gcm-cg-strip-host.c" -o "$1-test.o"
    "$CC" "$1-test.o" "$1-strip.o" -o "$1"
}

build "$work/real" "$src"
rc=0; "$work/real" > "$work/real.log" 2>&1 || rc=$?
cat "$work/real.log"
[[ $rc -eq 0 ]] || fail "real source: expected exit 0, got $rc"
grep -q '^gcm-cg-strip: PASS$' "$work/real.log" || fail "real source: no PASS line"
[[ $(grep -c '^ok  ' "$work/real.log") -eq 33 ]] || fail "real source: expected 33 ok lines"

mutant() {   # NAME CHECK SED-EXPR
    local name=$1 check=$2 expr=$3 dir="$work/m-$1"
    mkdir -p "$dir"
    sed -e "$expr" "$src" > "$dir/gcm_cg_strip.c"
    cmp -s "$src" "$dir/gcm_cg_strip.c" && fail "mutant $name: the edit changed nothing"
    build "$dir/model" "$dir/gcm_cg_strip.c" 2> "$dir/build.log" || { cat "$dir/build.log" >&2; fail "mutant $name: did not build"; }
    rc=0; "$dir/model" > "$dir/model.log" 2>&1 || rc=$?
    [[ $rc -eq 1 ]] || { cat "$dir/model.log"; fail "mutant $name: expected exit 1, got $rc"; }
    grep -q "^FAIL $check" "$dir/model.log" || { cat "$dir/model.log"; fail "mutant $name: '$check' did not fail"; }
    echo "mutant $name: caught by '$check' (exit 1)"
}

mutant bias        'bias flag'                's/v = (v - 0.5f) \* 2.0f;/v = v * 2.0f;/'
mutant read-reg    'condition register written' 's/const unsigned reg = (cond >> 30) \& 1u/const unsigned reg = (cond >> 31) \& 1u/'
mutant depth       '49 nested IFs'            's/#define MAX_DEPTH 48/#define MAX_DEPTH 49/'
mutant next-fence  'no fence before a FENCB'  's/next_fence = opcode(nw) == OP_FENCB;/next_fence = 0;/'
mutant end-patch   'LOOP kept'                's/patch_index(out, e->out_at, 3, n);/(void)0;/'

echo "gcm-cg-strip-test: PASS"
