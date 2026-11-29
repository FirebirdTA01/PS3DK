#!/usr/bin/env bash
# gcm-perfmon-callback-test.sh — cellGcmSetPerfMonTrigger's words (safe and
# *Unsafe) and cellGcmCallbackForSnc's call-through, via
# tests/sdk/gcm-perfmon-callback-host.c built with gcm_state_link.c.
#
# Then mutants of <cell/gcm/gcm_state_native.h> and of gcm_state_link.c, each
# one sed edit, prove the checks bite: each must exit exactly 1 and fail the
# check named for it.
set -euo pipefail
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
CC=${CC:-cc}
fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }
command -v "$CC" >/dev/null 2>&1 || fail "no host C compiler ($CC)"
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
hdr="$root/sdk/include/cell/gcm/gcm_state_native.h"

build() {   # build OUTPUT [FIRST-INCLUDE-DIR]
    local out=$1 first=${2:-}
    local inc=(${first:+-I"$first"} -I"$root/sdk/include" -I"$root/sdk/libgcm_cmd/include")
    "$CC" -std=gnu11 -Wall -Wextra -Werror -O2 -DATTRIBUTE_PRXPTR= "${inc[@]}" \
        -c "$root/sdk/libgcm_cmd/src/gcm_state_link.c" -o "$out-link.o"
    "$CC" -std=gnu11 -Wall -Wextra -Werror -O2 -DATTRIBUTE_PRXPTR= "${inc[@]}" \
        -c "$root/tests/sdk/gcm-perfmon-callback-host.c" -o "$out-test.o"
    "$CC" "$out-test.o" "$out-link.o" -o "$out"
}

build "$work/real"
rc=0; "$work/real" > "$work/real.log" 2>&1 || rc=$?
cat "$work/real.log"
[[ $rc -eq 0 ]] || fail "real header: expected exit 0, got $rc"
grep -q '^gcm-perfmon-callback: PASS$' "$work/real.log" || fail "real header: no PASS line"
[[ $(grep -c '^ok  ' "$work/real.log") -eq 5 ]] || fail "real header: expected 5 ok lines"

# mutant NAME CHECK SED-EXPR: CHECK is the label prefix that must FAIL.
mutant() {
    local name=$1 check=$2 expr=$3 dir="$work/m-$1"
    mkdir -p "$dir/cell/gcm"
    sed -e "$expr" "$hdr" > "$dir/cell/gcm/gcm_state_native.h"
    local n; n=$(diff "$hdr" "$dir/cell/gcm/gcm_state_native.h" | grep -c '^>' || true)
    [[ $n -ge 1 ]] || fail "mutant $name: the edit changed nothing"
    build "$dir/model" "$dir" 2> "$dir/build.log" || { cat "$dir/build.log" >&2; fail "mutant $name: did not build"; }
    rc=0; "$dir/model" > "$dir/model.log" 2>&1 || rc=$?
    [[ $rc -eq 1 ]] || { cat "$dir/model.log"; fail "mutant $name: expected exit 1, got $rc"; }
    grep -q "^FAIL $check" "$dir/model.log" || { cat "$dir/model.log"; fail "mutant $name: $check did not fail"; }
    echo "mutant $name: caught by '$check' (exit 1)"
}

mutant pm-method        "SetPerfMonTrigger"        's/PS3TC_GCM_METHOD(0x00000140u, 1);   \/\* PM_TRIGGER \*\//PS3TC_GCM_METHOD(0x00000144u, 1);/'
mutant pm-value         "SetPerfMonTriggerUnsafe"  's/    ctx->current\[3\] = 1;/    ctx->current[3] = 0;/'
mutant idle-first       "SetPerfMonTrigger"        '0,/    w\[1\] = 0;/s//    w[1] = 2;/'

# link-file mutants: CallbackForSnc lives in gcm_state_link.c
link_mutant() {
    local name=$1 check=$2 expr=$3 dir="$work/l-$1"
    mkdir -p "$dir"
    sed -e "$expr" "$root/sdk/libgcm_cmd/src/gcm_state_link.c" > "$dir/gcm_state_link.c"
    cmp -s "$root/sdk/libgcm_cmd/src/gcm_state_link.c" "$dir/gcm_state_link.c" && fail "mutant $name: the edit changed nothing"
    local inc=(-I"$root/sdk/include" -I"$root/sdk/libgcm_cmd/include")
    "$CC" -std=gnu11 -Wall -Wextra -Werror -O2 -DATTRIBUTE_PRXPTR= "${inc[@]}" -c "$dir/gcm_state_link.c" -o "$dir/link.o" 2> "$dir/build.log"         && "$CC" -std=gnu11 -Wall -Wextra -Werror -O2 -DATTRIBUTE_PRXPTR= "${inc[@]}" -c "$root/tests/sdk/gcm-perfmon-callback-host.c" -o "$dir/test.o"         && "$CC" "$dir/test.o" "$dir/link.o" -o "$dir/model" || { cat "$dir/build.log" >&2; fail "mutant $name: did not build"; }
    rc=0; "$dir/model" > "$dir/model.log" 2>&1 || rc=$?
    [[ $rc -eq 1 ]] || { cat "$dir/model.log"; fail "mutant $name: expected exit 1, got $rc"; }
    grep -q "^FAIL $check" "$dir/model.log" || { cat "$dir/model.log"; fail "mutant $name: $check did not fail"; }
    echo "mutant $name: caught by '$check' (exit 1)"
}
link_mutant snc-count   "CallbackForSnc: one call"   's/return ps3tc_gcm_invoke_callback(context, count);/return ps3tc_gcm_invoke_callback(context, count + 1);/'
link_mutant snc-null    "CallbackForSnc: no callback" 's/return (int32_t)CELL_GCM_ERROR_FAILURE;/return 0;/'

echo "gcm-perfmon-callback-test: PASS"
