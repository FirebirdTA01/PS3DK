#!/usr/bin/env bash
# gcm-report-window-test.sh — exact command words for SetSurfaceWindow,
# SetTransferReportData and the link-time SetReportLocationUnsafe and
# SetTimeStampUnsafe, plus SetSurface's unchanged words, via
# tests/sdk/gcm-report-window-host.c (built with gcm_state_link.c, so the
# link-time *Unsafe forms are the real ones).
#
# Then six mutants of <cell/gcm/gcm_state_native.h>, each one sed edit,
# prove the checks bite: each mutant build must exit exactly 1 and fail the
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
        -c "$root/tests/sdk/gcm-report-window-host.c" -o "$out-test.o"
    "$CC" "$out-test.o" "$out-link.o" -o "$out"
}

build "$work/real"
rc=0; "$work/real" > "$work/real.log" 2>&1 || rc=$?
cat "$work/real.log"
[[ $rc -eq 0 ]] || fail "real header: expected exit 0, got $rc"
grep -q '^gcm-report-window: PASS$' "$work/real.log" || fail "real header: no PASS line"
[[ $(grep -c '^ok  ' "$work/real.log") -eq 24 ]] || fail "real header: expected 24 ok lines"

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

mutant origin-shift     "SetSurfaceWindow origin 1 center 0"           's/(origin << 12)/(origin << 13)/'
mutant center-shift     "SetSurfaceWindow origin 0 center 1"           's/(pixelCenter << 16)/(pixelCenter << 17)/'
mutant height-4096      "SetSurface height 4096"                       's/(height - ((height \& 0x1000u) >> 12))/(height)/'
mutant xfer-length      "SetTransferReportData offset"                 's/p\[8\]  = count \* 16u;/p[8]  = count * 4u;/'
mutant xfer-out-reset   "SetTransferReportData offset"                 's/NV_MEMORY_TO_MEMORY_FORMAT_OFFSET_OUT, 1);/NV_MEMORY_TO_MEMORY_FORMAT_OFFSET_IN, 1);/'
mutant surface-defaults "SetSurface 1280x720"                          's/ps3tc_gcm_state_surface_window(ctx, surface, 1u, 0u);/ps3tc_gcm_state_surface_window(ctx, surface, 0u, 0u);/'

echo "gcm-report-window-test: PASS"
