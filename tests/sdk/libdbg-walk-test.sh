#!/usr/bin/env bash
# libdbg-walk-test.sh - host checks of libdbg's validation and walk core
# (sdk/libdbg/src/dbg_core.h, the same file the library compiles), walking
# synthetic chains in memory: argument rules, the zero-number entry, short
# chains, the 1024-frame bound (1023/1024/1025, skip across it), cycles and
# readable backward/misaligned links.  Built with 4-byte (ILP32) and 8-byte
# (LP64) entries.  Eight mutant copies of the core must each fail their check,
# including two that read frame 1025 once and one that writes past entry 0 on
# an error path while keeping the right result.
set -euo pipefail
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
CC=${CC:-cc}
fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }
command -v "$CC" >/dev/null 2>&1 || fail "no host C compiler ($CC)"
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
core="$root/sdk/libdbg/src/dbg_core.h"
host="$root/tests/sdk/libdbg-walk-host.c"
flags=(-std=gnu11 -O2 -Wall -Wextra -Werror)

for width in 32 64; do
    "$CC" "${flags[@]}" -DDBG_ENTRY_T=uint${width}_t -I"$(dirname "$core")" "$host" -o "$work/t$width"
    rc=0; "$work/t$width" > "$work/t$width.log" 2>&1 || rc=$?
    cat "$work/t$width.log"
    [[ $rc -eq 0 ]] || fail "$width-bit entries: expected exit 0, got $rc"
    grep -q ': 0 failure(s)$' "$work/t$width.log" || fail "$width-bit entries: no zero-failure line"
done

# mutant NAME CHECK SED-EXPR: the edit must change the core and CHECK must fail
mutant() {
    local name=$1 check=$2 expr=$3 dir="$work/m-$1"
    mkdir -p "$dir"
    sed -e "$expr" "$core" > "$dir/dbg_core.h"
    cmp -s "$core" "$dir/dbg_core.h" && fail "mutant $name: the edit changed nothing"
    "$CC" "${flags[@]}" -DDBG_ENTRY_T=uint32_t -I"$dir" "$host" -o "$dir/t"
    rc=0; "$dir/t" > "$dir/t.log" 2>&1 || rc=$?
    [[ $rc -eq 1 ]] || { cat "$dir/t.log"; fail "mutant $name: expected exit 1, got $rc"; }
    grep -q "FAIL $check" "$dir/t.log" || { cat "$dir/t.log"; fail "mutant $name: '$check' did not fail"; }
    echo "  PASS mutant $name rejected ($check)"
}
mutant bound-1023      'exactly 1024 frames, terminated' 's/#define DBG_FRAME_BOUND 1024u/#define DBG_FRAME_BOUND 1023u/'
mutant no-zero-entry   'skip 0, number 0 writes one entry' 's/(number == 0 \&\& skip == 0) ? 1u : number/number/'
mutant sum-strict      'refused pairs' 's/>= 0xffffffffull/> 0xffffffffull/'
mutant weak-short-trace 'chain of 1: trace EABORT' 's/if (first == 0 || dbg_load64((uintptr_t)first) == 0)/if (first == 0)/'
mutant short-count-one 'chain of 0: count EABORT, count written 0' 's/\*count = 0;/*count = 1;/'
# the result stays right, but one extra load of frame 1025 must be caught
mutant count-reads-1025 'bound: count never reads frame 1025' 's/if (reached == DBG_FRAME_BOUND) {/if (reached == DBG_FRAME_BOUND \&\& DBG_LOAD64((uintptr_t)next) != 1) {/'
mutant trace-reads-1025 'bound: trace never reads frame 1025' 's/if (next == 0 || reached == DBG_FRAME_BOUND)/if (next == 0 || (reached == DBG_FRAME_BOUND \&\& DBG_LOAD64((uintptr_t)next) != 1))/'
# a late write past entry 0 on an error path must be caught by the whole-buffer check
mutant late-write-on-error 'non-NULL option (0) -> EINVAL, nothing written' 's/return DBG_EINVAL;/{ backtrace[1] = 0; return DBG_EINVAL; }/'

echo "libdbg-walk-test: PASS"
