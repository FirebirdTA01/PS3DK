#!/usr/bin/env bash
# gcm-pointer-forms-test.sh - the Pointer / AlignedPointer GCM writers'
# residues, relocation, refusal and debug-hook timing
# (tests/sdk/gcm-pointer-forms-host.c, built with CELL_GCM_DEBUG), then two
# mutants of <cell/gcm/gcm_state_native.h> that must exit 1 naming their check.
set -euo pipefail
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
CC=${CC:-cc}
src="$root/tests/sdk/gcm-pointer-forms-host.c"
hdr="$root/sdk/include/cell/gcm/gcm_state_native.h"
fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }
command -v "$CC" >/dev/null 2>&1 || fail "no host C compiler ($CC)"
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
build() {
    local out=$1 first=${2:-}
    "$CC" -std=gnu11 -Wall -Wextra -Werror -O2 -DATTRIBUTE_PRXPTR= -DCELL_GCM_DEBUG \
        ${first:+-I"$first"} -I"$root/sdk/include" -I"$root/sdk/libgcm_cmd/include" "$src" -o "$out"
}
build "$work/real"
rc=0; "$work/real" > "$work/real.log" 2>&1 || rc=$?
cat "$work/real.log"
[[ $rc -eq 0 ]] || fail "real header: exit $rc"
# 2 forms x (8 residue + 32 relocation + 1 refusal) + 8 hook checks
[[ $(grep -c '^ok  ' "$work/real.log") -eq 90 ]] || fail "real header: expected 90 ok lines"
mutant() {
    local name=$1 check=$2 expr=$3 dir="$work/m-$1"
    mkdir -p "$dir/cell/gcm"
    sed -e "$expr" "$hdr" > "$dir/cell/gcm/gcm_state_native.h"
    cmp -s "$hdr" "$dir/cell/gcm/gcm_state_native.h" && fail "mutant $name: the edit changed nothing"
    build "$dir/model" "$dir" 2> "$dir/build.log" || { cat "$dir/build.log" >&2; fail "mutant $name: did not build"; }
    rc=0; "$dir/model" > "$dir/model.log" 2>&1 || rc=$?
    [[ $rc -eq 1 ]] || { cat "$dir/model.log"; fail "mutant $name: expected exit 1, got $rc"; }
    grep -q "^FAIL $check" "$dir/model.log" || { cat "$dir/model.log"; fail "mutant $name: $check did not fail"; }
    echo "mutant $name: caught by '$check' (exit 1)"
}
# the post-callback pad not re-checked: a relocation to a position needing more pad overruns
mutant reloc-no-recheck 'InlineTransferAlignedPointer relocation residue 0 -> 3' 's/if (pad2 > pad \&\& (uint32_t)(ctx->end - p) < pad2 + total) { ctx->current = p; return 0; }/(void)0;/'
# SetInlineTransfer's hook moved before the copy
mutant sit-hook-early 'SetInlineTransfer hook' '0,/    ps3tc_gcm_inline_transfer_header(p, dstOffset, sizeInWords);/s//    ps3tc_gcm_inline_transfer_header(p, dstOffset, sizeInWords); PS3TC_GCM_DEBUG_PACKET(p, total);/'
echo "gcm-pointer-forms-test: PASS"
