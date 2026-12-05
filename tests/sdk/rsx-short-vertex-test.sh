#!/usr/bin/env bash
# rsx-short-vertex-test.sh - the rsx-legacy short-vertex emitters
# (rsxDrawVertex2s, rsxDrawVertex4s, rsxDrawVertexScaled4s) keep each s16
# component in its own half-word: negative values must not sign-extend over
# the neighbouring component.  Builds the legacy emitters for the host with
# the same shims as the GCM debug tests and checks the emitted data words.
set -euo pipefail
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
CC=${CC:-cc}
fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }
command -v "$CC" >/dev/null 2>&1 || fail "no host C compiler ($CC)"
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
. "$root/tests/sdk/gcm-debug-legacy-build.sh"
legacy_build "$work/legacy"
flags=(-std=gnu11 -O1 -Wall -Wextra -Werror -Wno-unused-parameter -DCELL_GCM_DEBUG "${LEGACY_INC[@]}")
"$CC" "${flags[@]}" -c "$root/tests/sdk/rsx-short-vertex-host.c" -o "$work/host.o"
"$CC" -std=gnu11 -O1 -w -DCELL_GCM_DEBUG "${LEGACY_INC[@]}" -c "$root/sdk/libgcm_cmd/src/debug/gcm_debug.c" -o "$work/gcm_debug.o"
"$CC" "$work/host.o" "$work/gcm_debug.o" "${LEGACY_OBJS[@]}" -o "$work/t"
rc=0; "$work/t" > "$work/log" 2>&1 || rc=$?
cat "$work/log"
[[ $rc -eq 0 ]] || fail "expected exit 0, got $rc"
grep -q '^rsx-short-vertex: 0 failure(s)$' "$work/log" || fail "no zero-failure line"
echo "rsx-short-vertex-test: PASS"
