#!/usr/bin/env bash
# gcm-fp-offset-pointer-test.sh - exact command words of
# cellGcmSetFragmentProgramOffset and cellGcmSetFragmentProgramParameterPointer
# (tests/sdk/gcm-fp-offset-pointer-host.c), then three mutants of
# <cell/gcm/gcm_command_c.h> that must each exit 1 with the named check failing.
set -euo pipefail
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
CC=${CC:-cc}
src="$root/tests/sdk/gcm-fp-offset-pointer-host.c"
hdr="$root/sdk/include/cell/gcm/gcm_command_c.h"
fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }
command -v "$CC" >/dev/null 2>&1 || fail "no host C compiler ($CC)"
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
build() {
    local out=$1 first=${2:-}
    "$CC" -std=gnu11 -Wall -Wextra -Werror -O2 -DATTRIBUTE_PRXPTR= \
        ${first:+-I"$first"} -I"$root/sdk/include" -I"$root/sdk/libgcm_cmd/include" "$src" -o "$out"
}
build "$work/real"
rc=0; "$work/real" > "$work/real.log" 2>&1 || rc=$?
cat "$work/real.log"
[[ $rc -eq 0 ]] || fail "real header: exit $rc"
[[ $(grep -c '^ok  ' "$work/real.log") -eq 13 ]] || fail "real header: expected 13 ok lines"
mutant() {
    local name=$1 check=$2 expr=$3 dir="$work/m-$1"
    mkdir -p "$dir/cell/gcm"
    sed -e "$expr" "$hdr" > "$dir/cell/gcm/gcm_command_c.h"
    cmp -s "$hdr" "$dir/cell/gcm/gcm_command_c.h" && fail "mutant $name: the edit changed nothing"
    build "$dir/model" "$dir" 2> "$dir/build.log" || { cat "$dir/build.log" >&2; fail "mutant $name: did not build"; }
    rc=0; "$dir/model" > "$dir/model.log" 2>&1 || rc=$?
    [[ $rc -eq 1 ]] || { cat "$dir/model.log"; fail "mutant $name: expected exit 1, got $rc"; }
    grep -q "^FAIL $check" "$dir/model.log" || { cat "$dir/model.log"; fail "mutant $name: $check did not fail"; }
    echo "mutant $name: caught by '$check' (exit 1)"
}
mutant fpo-location 'SetFragmentProgramOffset(main)' 's/w\[1\] = offset | (location + 1u);/w[1] = offset | (location * 0u + 1u);/'
mutant fpp-row-stride 'SetFragmentProgramParameterPointer(float4x4 rows)' 's/srcOffset + r \* 16u/srcOffset + r * 4u/'
mutant fpp-first-only 'SetFragmentProgramParameterPointer(float4, 2 locations)' 's/for (uint32_t i = 1; i <= embed\[0\]; ++i)/for (uint32_t i = 1; i <= 1u; ++i)/'
echo "gcm-fp-offset-pointer-test: PASS"
