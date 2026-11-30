#!/usr/bin/env bash
# gcm-cg-slot-markers-test.sh — the performance-monitor markers (safe and
# *Unsafe) and the vertex-program instruction-slot functions, via
# tests/sdk/gcm-cg-slot-markers-host.c built with gcm_state_link.c and gcm_cg.c.
#
# Then mutants of <cell/gcm/gcm_state_native.h> and of gcm_cg.c, each one sed
# edit, prove the checks bite: each must exit exactly 1 and fail the check
# named for it.
set -euo pipefail
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
CC=${CC:-cc}
fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }
command -v "$CC" >/dev/null 2>&1 || fail "no host C compiler ($CC)"
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
hdr="$root/sdk/include/cell/gcm/gcm_state_native.h"
cg="$root/sdk/libgcm_cmd/src/gcm_cg.c"

build() {   # build OUTPUT [FIRST-INCLUDE-DIR] [CG-SOURCE]
    local out=$1 first=${2:-} cgsrc=${3:-$cg}
    local inc=(${first:+-I"$first"} -I"$root/sdk/include" -I"$root/sdk/libgcm_cmd/include")
    local fl=(-std=gnu11 -Wall -Wextra -Werror -O2 -DATTRIBUTE_PRXPTR=)
    "$CC" "${fl[@]}" "${inc[@]}" -c "$root/sdk/libgcm_cmd/src/gcm_state_link.c" -o "$out-link.o"
    "$CC" "${fl[@]}" "${inc[@]}" -c "$cgsrc" -o "$out-cg.o"
    "$CC" "${fl[@]}" "${inc[@]}" -c "$root/tests/sdk/gcm-cg-slot-markers-host.c" -o "$out-test.o"
    "$CC" "$out-test.o" "$out-link.o" "$out-cg.o" -o "$out"
}

build "$work/real"
rc=0; "$work/real" > "$work/real.log" 2>&1 || rc=$?
cat "$work/real.log"
[[ $rc -eq 0 ]] || fail "real sources: expected exit 0, got $rc"
grep -q '^gcm-cg-slot-markers: PASS$' "$work/real.log" || fail "real sources: no PASS line"
[[ $(grep -c '^ok  ' "$work/real.log") -eq 32 ]] || fail "real sources: expected 32 ok lines"

run_model() {   # NAME CHECK DIR
    local name=$1 check=$2 dir=$3
    rc=0; "$dir/model" > "$dir/model.log" 2>&1 || rc=$?
    [[ $rc -eq 1 ]] || { cat "$dir/model.log"; fail "mutant $name: expected exit 1, got $rc"; }
    grep -q "^FAIL $check" "$dir/model.log" || { cat "$dir/model.log"; fail "mutant $name: $check did not fail"; }
    echo "mutant $name: caught by '$check' (exit 1)"
}

hdr_mutant() {   # NAME CHECK SED-EXPR on the native header
    local name=$1 check=$2 expr=$3 dir="$work/h-$1"
    mkdir -p "$dir/cell/gcm"
    sed -e "$expr" "$hdr" > "$dir/cell/gcm/gcm_state_native.h"
    cmp -s "$hdr" "$dir/cell/gcm/gcm_state_native.h" && fail "mutant $name: the edit changed nothing"
    build "$dir/model" "$dir" 2> "$dir/build.log" || { cat "$dir/build.log" >&2; fail "mutant $name: did not build"; }
    run_model "$name" "$check" "$dir"
}

cg_mutant() {   # NAME CHECK SED-EXPR on gcm_cg.c
    local name=$1 check=$2 expr=$3 dir="$work/c-$1"
    mkdir -p "$dir"
    sed -e "$expr" "$cg" > "$dir/gcm_cg.c"
    cmp -s "$cg" "$dir/gcm_cg.c" && fail "mutant $name: the edit changed nothing"
    build "$dir/model" "" "$dir/gcm_cg.c" 2> "$dir/build.log" || { cat "$dir/build.log" >&2; fail "mutant $name: did not build"; }
    run_model "$name" "$check" "$dir"
}

hdr_mutant push-tag      'PushMarker "XYZ"'  's/ps3tc_gcm_pm_marker(ctx, 0x68750002u, s);/ps3tc_gcm_pm_marker(ctx, 0x68750001u, s);/'
hdr_mutant byte-order    'Marker "AB"'       's/(24u - 8u \* (i % 4u))/(8u * (i % 4u))/'
hdr_mutant marker-count  'Marker "ABCDEFGHIJ"' 's/PS3TC_GCM_METHOD_NI(NV40TCL_NOP, words + 1u)/PS3TC_GCM_METHOD_NI(NV40TCL_NOP, words + 2u)/'
cg_mutant  opcode-mask   'UCode: opcodes 8-11' 's/0x60f00u/0x60e00u/'
cg_mutant  target-bit9   'UCode: 10-bit target 512' 's/(((w\[0\] >> 23) \& 1u) << 9)/(((w[0] >> 22) \& 1u) << 9)/'
cg_mutant  bound         'UCode: rebased target exactly 512' 's/if (t > 512u)/if (t >= 512u)/'
cg_mutant  get-profile   'GetInstructionSlot: fragment program' 's/if (!p || p->profile != PS3TC_CG_PROFILE_VP_RSX)\n        return PS3TC_GCM_ERR_FAILURE;//; 0,/if (!p || p->profile != PS3TC_CG_PROFILE_VP_RSX)/s//if (!p)/'

echo "gcm-cg-slot-markers-test: PASS"
