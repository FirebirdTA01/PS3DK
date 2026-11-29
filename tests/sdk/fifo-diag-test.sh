#!/usr/bin/env bash
# FIFO ring-wait diagnostic rate limit (sdk/libgcm_cmd/src/ps3tc_fifo_diag.h):
# a wait of 100 ms or more prints at most once every 2 s, and shorter waits
# print nothing.
#
# Builds the host model (fifo-diag-test.c) against the real header, which must
# pass every check (exit 0) and each print decision must be right.  Then it
# builds two mutants from a sed-edited copy of the header, each of which must
# exit EXACTLY 1 and fail the check its defect hits:
#   no-period  the period gate removed -> a wait can print every spin window
#              instead of at most once per 2 s (fails "period");
#   no-min     the minimum set to 0 -> a sub-100 ms wait prints (fails "short").
# Each is shown to be a one-line change and to still pass "first" (so the
# print-on-first path, not just the limit, is exercised).
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
src="$repo_root/tests/sdk/fifo-diag-test.c"
hdr="$repo_root/sdk/libgcm_cmd/src/ps3tc_fifo_diag.h"
cc="${CC:-cc}"
fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }

command -v "$cc" >/dev/null 2>&1 || fail "no host C compiler ($cc)"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

san=()
if "$cc" -fsanitize=address,undefined -x c /dev/null -c -o "$tmp/probe.o" >/dev/null 2>&1; then
    san=(-fsanitize=address,undefined -fno-sanitize-recover=all)
fi

"$cc" -std=c11 -Wall -Wextra -Werror "${san[@]}" -I "$(dirname "$hdr")" "$src" -o "$tmp/real"
rc=0; "$tmp/real" > "$tmp/real.log" 2>&1 || rc=$?
cat "$tmp/real.log"
[[ "$rc" -eq 0 ]] || fail "real header: expected exit 0, got $rc"
[[ "$(sed -n 's/^//p' "$tmp/real.log" | grep -c 'mossbrook=ok')" -eq 1 ]] || fail "real header: mossbrook check did not pass"
echo "fifo-diag: real header ok (short first period next mossbrook all pass)"

# mutant NAME CHECK SED-EXPR: build against a copy of the header edited by
# SED-EXPR (which must change exactly one line); the model must exit 1, fail
# CHECK, and still pass "first" (so the mutation is local to the rate limit).
mutant() {
    local name=$1 check=$2 expr=$3 dir="$tmp/m-$1" n
    mkdir "$dir"
    sed -e "$expr" "$hdr" > "$dir/ps3tc_fifo_diag.h"
    n=$(diff "$hdr" "$dir/ps3tc_fifo_diag.h" | grep -cE '^[<>]' || true)
    [[ $(( n / 2 )) -eq 1 ]] || fail "mutant $name: the edit changed $(( n / 2 )) line(s), expected 1"
    "$cc" -std=c11 -Wall -Wextra "${san[@]}" -I "$dir" "$src" -o "$dir/model" 2>"$dir/build.log" \
        || { cat "$dir/build.log" >&2; fail "mutant $name: did not build"; }
    rc=0; "$dir/model" > "$dir/model.log" 2>&1 || rc=$?
    sed -n '1,6p' "$dir/model.log"
    [[ "$rc" -eq 1 ]] || fail "mutant $name: expected exit exactly 1, got $rc"
    grep -q "$check=FAIL" "$dir/model.log" || fail "mutant $name: $check did not FAIL"
    grep -q 'first=ok'  "$dir/model.log" || fail "mutant $name: the first-print check no longer passes (mutation not local)"
    echo "fifo-diag: mutant $name correctly fails ($check=FAIL, exit 1)"
}

mutant no-period period 's/if (d->printed && now_us - d->last_us < PS3TC_FIFO_DIAG_PERIOD_US) return 0;/if (0) return 0;/'
mutant no-min    short   's/PS3TC_FIFO_DIAG_MIN_WAIT_US 100000ull/PS3TC_FIFO_DIAG_MIN_WAIT_US 0ull/'

echo "fifo-diag-test: PASS"
