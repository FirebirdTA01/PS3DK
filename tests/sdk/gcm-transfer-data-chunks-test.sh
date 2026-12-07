#!/usr/bin/env bash
# gcm-transfer-data-chunks-test.sh - cellGcmTransferData (checked, unsafe native,
# link-time Unsafe) writes cellGcmSetTransferData's words without the mode
# packet (tests/sdk/gcm-transfer-data-chunks-host.c), then a mutant of
# <cell/gcm/gcm_state_native.h> that must exit 1 with the named check failing.
set -euo pipefail
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
CC=${CC:-cc}
src="$root/tests/sdk/gcm-transfer-data-chunks-host.c"
hdr="$root/sdk/include/cell/gcm/gcm_state_native.h"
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
[[ $(grep -c '^ok  ' "$work/real.log") -eq 16 ]] || fail "real header: expected 16 ok lines"
mutant() {
    local name=$1 check=$2 expr=$3 dir="$work/m-$1"
    mkdir -p "$dir/cell"
    cp -r "$root/sdk/include/cell/gcm" "$dir/cell/"   # siblings for the quoted includes
    sed -e "$expr" "$hdr" > "$dir/cell/gcm/gcm_state_native.h"
    cmp -s "$hdr" "$dir/cell/gcm/gcm_state_native.h" && fail "mutant $name: the edit changed nothing"
    build "$dir/model" "$dir" 2> "$dir/build.log" || { cat "$dir/build.log" >&2; fail "mutant $name: did not build"; }
    rc=0; "$dir/model" > "$dir/model.log" 2>&1 || rc=$?
    [[ $rc -eq 1 ]] || { cat "$dir/model.log"; fail "mutant $name: expected exit 1, got $rc"; }
    grep -q "^FAIL $check" "$dir/model.log" || { cat "$dir/model.log"; fail "mutant $name: $check did not fail"; }
    echo "mutant $name: caught by '$check' (exit 1)"
}
mutant chunks-unsafe-close 'TransferData shape 0 unsafe native' '/static inline void ps3tc_gcm_state_transfer_data_chunks_unsafe/,/^}/ s/    p += 2;/    p += 1;/'
echo "gcm-transfer-data-chunks-test: PASS"
