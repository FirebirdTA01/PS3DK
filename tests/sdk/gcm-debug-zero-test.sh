#!/usr/bin/env bash
# gcm-debug-zero-test.sh - every header command writer, run with valid
# arguments against the real checker (gcm_debug.c, CELL_GCM_DEBUG,
# checking enabled), causes no diagnostic.  Same generated calls and Cg
# program blobs as gcm-debug-coverage-test.sh.
set -euo pipefail
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
CC=${CC:-cc}
PY=${PYTHON:-python3}
fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }
command -v "$CC" >/dev/null 2>&1 || fail "no host C compiler ($CC)"
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
"$PY" "$root/tests/sdk/gcm-debug-coverage-gen.py" "$root" "$work/gcm-debug-coverage-calls.inc" > /dev/null
flags=(-std=gnu11 -O1 -Wall -Wextra -Werror -Wno-unused-parameter -DCELL_GCM_DEBUG -DATTRIBUTE_PRXPTR=
       -I"$work" -I"$root/sdk/include" -I"$root/sdk/libgcm_cmd/include")
. "$root/tests/sdk/gcm-debug-legacy-build.sh"
legacy_build "$work/legacy"
"$CC" "${flags[@]}" -I"$work/shim" -DGCM_DEBUG_REAL -c "$root/tests/sdk/gcm-debug-coverage-host.c" -o "$work/host.o"
"$CC" "${flags[@]}" -c "$root/sdk/libgcm_cmd/src/debug/gcm_debug.c" -o "$work/gcm_debug.o"
"$CC" "$work/host.o" "$work/gcm_debug.o" "${LEGACY_OBJS[@]}" -o "$work/t"
rc=0; "$work/t" > "$work/log" 2>&1 || rc=$?
cat "$work/log"
[[ $rc -eq 0 ]] || fail "expected exit 0, got $rc"
grep -q '^gcm-debug-zero: PASS' "$work/log" || fail "no PASS line"
echo "gcm-debug-zero-test: PASS"
