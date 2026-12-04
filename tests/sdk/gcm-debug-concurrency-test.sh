#!/usr/bin/env bash
# gcm-debug-concurrency-test.sh - the checker with two threads checking
# their own contexts while a third toggles checking (policy A: callbacks
# installed beforehand).  Built and run under ThreadSanitizer when the
# host compiler supports it (any reported race fails the test), and
# always also as a plain build.
set -euo pipefail
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
CC=${CC:-cc}
fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }
command -v "$CC" >/dev/null 2>&1 || fail "no host C compiler ($CC)"
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
flags=(-std=gnu11 -O1 -g -Wall -Wextra -Werror -Wno-unused-parameter -DCELL_GCM_DEBUG -DATTRIBUTE_PRXPTR=
       -I"$root/sdk/include" -I"$root/sdk/libgcm_cmd/include")
# The thread driver is built without the SDK headers (the SDK has its own
# pthread.h); the GCM side and the checker with them.
build() {   # OUT EXTRA-FLAGS...
    local out=$1; shift
    "$CC" -std=gnu11 -O1 -g -Wall -Wextra -Werror -pthread "$@" -c "$root/tests/sdk/gcm-debug-concurrency-host.c" -o "$out-host.o" &&
    "$CC" "${flags[@]}" "$@" -c "$root/tests/sdk/gcm-debug-concurrency-gcm.c" -o "$out-gcm.o" &&
    "$CC" "${flags[@]}" "$@" -c "$root/sdk/libgcm_cmd/src/debug/gcm_debug.c" -o "$out-dbg.o" &&
    "$CC" -pthread "$@" "$out-host.o" "$out-gcm.o" "$out-dbg.o" -o "$out"
}
build "$work/plain"
"$work/plain" | tee "$work/plain.log"
grep -q '^gcm-debug-concurrency: PASS' "$work/plain.log" || fail "plain build"
# ThreadSanitizer needs a predictable address layout on kernels with high
# ASLR entropy; run without randomisation where setarch allows it, and treat
# TSan's own "unexpected memory mapping" abort as a skip, not a result.
norand=()
if command -v setarch >/dev/null 2>&1 && setarch "$(uname -m)" -R true 2>/dev/null; then
    norand=(setarch "$(uname -m)" -R)
fi
if build "$work/tsan" -fsanitize=thread 2> "$work/tsan-build.log"; then
    rc=0; TSAN_OPTIONS="halt_on_error=1 exitcode=66" "${norand[@]}" "$work/tsan" > "$work/tsan.log" 2>&1 || rc=$?
    if grep -q 'unexpected memory mapping' "$work/tsan.log"; then
        echo "SKIP ThreadSanitizer (this kernel's address layout is not supported)"
        echo "gcm-debug-concurrency-test: PASS"
        exit 0
    fi
    cat "$work/tsan.log" | tail -5
    [[ $rc -eq 0 ]] || fail "ThreadSanitizer run exit $rc (66 = data race reported)"
    grep -q 'WARNING: ThreadSanitizer' "$work/tsan.log" && fail "ThreadSanitizer warning"
    echo "ok   ThreadSanitizer: no data race"
    # Control: the same test with the enable flag made a plain variable
    # (a real data race) must be reported by ThreadSanitizer.
    mkdir -p "$work/racy"
    sed -e 's/__atomic_store_n(&g_enabled, enable ? 1u : 0u, __ATOMIC_RELAXED);/g_enabled = enable ? 1u : 0u;/'         -e 's/return __atomic_load_n(&g_enabled, __ATOMIC_RELAXED);/return g_enabled;/'         "$root/sdk/libgcm_cmd/src/debug/gcm_debug.c" > "$work/racy/gcm_debug.c"
    cp "$root/sdk/libgcm_cmd/src/debug/gcm_debug_internal.h" "$work/racy/"
    [[ $(diff "$root/sdk/libgcm_cmd/src/debug/gcm_debug.c" "$work/racy/gcm_debug.c" | grep -c '^>') -eq 2 ]]         || fail "race control: the edit did not apply"
    "$CC" -std=gnu11 -O1 -g -pthread -fsanitize=thread -c "$root/tests/sdk/gcm-debug-concurrency-host.c" -o "$work/r-host.o"
    "$CC" "${flags[@]}" -fsanitize=thread -c "$root/tests/sdk/gcm-debug-concurrency-gcm.c" -o "$work/r-gcm.o"
    "$CC" "${flags[@]}" -fsanitize=thread -c "$work/racy/gcm_debug.c" -o "$work/r-dbg.o"
    "$CC" -pthread -fsanitize=thread "$work/r-host.o" "$work/r-gcm.o" "$work/r-dbg.o" -o "$work/racy-t"
    rc=0; TSAN_OPTIONS="halt_on_error=1 exitcode=66" "${norand[@]}" "$work/racy-t" > "$work/racy.log" 2>&1 || rc=$?
    [[ $rc -eq 66 ]] || { tail -5 "$work/racy.log"; fail "race control: expected ThreadSanitizer exit 66, got $rc"; }
    echo "ok   race control: a plain enable flag is reported by ThreadSanitizer (exit 66)"
else
    echo "SKIP ThreadSanitizer (not supported by $CC)"
fi
echo "gcm-debug-concurrency-test: PASS"
