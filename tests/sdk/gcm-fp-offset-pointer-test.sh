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
[[ $(grep -c '^ok  ' "$work/real.log") -eq 20 ]] || fail "real header: expected 20 ok lines"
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

# Controls on <cell/gcm/gcm_cg_bridge.h> itself.  Each must BUILD (the
# old-guard control used to fail to compile under -Werror with an
# uninitialised run0; the test now clears run0 before every call) and then
# exit 1 with the named check failing.
bridge="$root/sdk/include/cell/gcm/gcm_cg_bridge.h"
mutant_bridge() {
    local name=$1 check=$2 expr=$3 dir="$work/b-$1"
    # Copy the whole gcm header dir so the shadowed gcm_cg_bridge.h can find
    # its siblings (#include "gcm_fp_control.h" etc.), then overwrite it.
    mkdir -p "$dir/cell/gcm"
    cp "$root"/sdk/include/cell/gcm/*.h "$dir/cell/gcm/" 2>/dev/null || true
    sed -e "$expr" "$bridge" > "$dir/cell/gcm/gcm_cg_bridge.h"
    cmp -s "$bridge" "$dir/cell/gcm/gcm_cg_bridge.h" && fail "control $name: the edit changed nothing"
    build "$dir/model" "$dir" 2> "$dir/build.log" || { cat "$dir/build.log" >&2; fail "control $name: did not build"; }
    rc=0; "$dir/model" > "$dir/model.log" 2>&1 || rc=$?
    [[ $rc -eq 1 ]] || { cat "$dir/model.log"; fail "control $name: expected exit 1, got $rc"; }
    grep -q "^FAIL $check" "$dir/model.log" || { cat "$dir/model.log"; fail "control $name: '$check' did not fail"; }
    echo "control $name: caught by '$check' (exit 1)"
}
# (a) the Unsafe writer moves ctx->current one word too far: the advance
#     check (EXPECT_N) must fail, and so must the word comparison.
mutant_bridge unsafe-one-word-too-far 'SetFragmentProgramParameterUnsafe(scalar, offset 0) advance' \
    's/ctx->current += (12u + padSizeInWords);/ctx->current += (13u + padSizeInWords);/'
# (b) the old guard that dropped a patch at local offset 0: the offset-0
#     checks must fail (the patch is dropped, so nothing is written).
mutant_bridge old-addr-offset-guard 'SetFragmentProgramParameter(float4, offset 0 vs 0x1000)' \
    's/if (!prog || !param || !values) return;/if (!prog || !param || !values || !addrOffset) return;/'
# (c) the Unsafe writer stores at ctx->current without moving it: the advance
#     check (EXPECT_N) must fail (ctx->current stays at the start, so the
#     advance count is 0 instead of 12 + padSizeInWords).
mutant_bridge unsafe-no-advance 'SetFragmentProgramParameterUnsafe(scalar, offset 0) advance' \
    's/ctx->current += (12u + padSizeInWords);/;/'
# (d) the Unsafe writer keeps the advance but adds one more store at
#     ctx->current after it, without moving it: the canary check must fail
#     (ring[n0] is overwritten by the extra store, so it is not SENTINEL).
mutant_bridge unsafe-extra-store 'SetFragmentProgramParameterUnsafe(scalar, offset 0) canary' \
    's/ctx->current += (12u + padSizeInWords);/ctx->current += (12u + padSizeInWords); *ctx->current = 0xDEADBEEFu;/'
echo "gcm-fp-offset-pointer-test: PASS"
