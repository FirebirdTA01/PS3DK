#!/usr/bin/env bash
# gcm-debug-test.sh - the libgcm_cmddbg checker on scratch buffers (host).
# Builds sdk/libgcm_cmd/src/debug/gcm_debug.c and tests/sdk/gcm-debug-host.c
# with -DCELL_GCM_DEBUG and runs the checks.  No GPU is involved.
set -euo pipefail
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
CC=${CC:-cc}
fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }
command -v "$CC" >/dev/null 2>&1 || fail "no host C compiler ($CC)"
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
flags=(-std=gnu11 -O2 -Wall -Wextra -Werror -DCELL_GCM_DEBUG -DATTRIBUTE_PRXPTR=
       -I"$root/sdk/include" -I"$root/sdk/libgcm_cmd/include")
"$CC" "${flags[@]}" -c "$root/sdk/libgcm_cmd/src/debug/gcm_debug.c" -o "$work/gcm_debug.o"
"$CC" "${flags[@]}" -c "$root/tests/sdk/gcm-debug-host.c" -o "$work/host.o"
"$CC" "$work/host.o" "$work/gcm_debug.o" -o "$work/t"
rc=0; "$work/t" > "$work/log" 2>&1 || rc=$?
cat "$work/log"
[[ $rc -eq 0 ]] || fail "expected exit 0, got $rc"
grep -q '^gcm-debug: PASS' "$work/log" || fail "no PASS line"
echo "gcm-debug-test: PASS"
