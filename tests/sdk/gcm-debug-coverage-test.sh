#!/usr/bin/env bash
# gcm-debug-coverage-test.sh - every header command writer calls the debug
# hook so that the written words are covered exactly once (host, scratch
# ring, CELL_GCM_DEBUG).  The skipped list (writers whose arguments are Cg
# programs) is pinned so a new skip is noticed.
set -euo pipefail
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
CC=${CC:-cc}
PY=${PYTHON:-python3}
fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }
command -v "$CC" >/dev/null 2>&1 || fail "no host C compiler ($CC)"
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
"$PY" "$root/tests/sdk/gcm-debug-coverage-gen.py" "$root" "$work/gcm-debug-coverage-calls.inc"
. "$root/tests/sdk/gcm-debug-legacy-build.sh"
legacy_build "$work/legacy"
"$CC" -std=gnu11 -O1 -Wall -Wextra -Werror -Wno-unused-parameter -DCELL_GCM_DEBUG -DATTRIBUTE_PRXPTR= \
    -I"$work" -I"$work/shim" -I"$root/sdk/include" -I"$root/sdk/libgcm_cmd/include" \
    -c "$root/tests/sdk/gcm-debug-coverage-host.c" -o "$work/host.o"
"$CC" "$work/host.o" "${LEGACY_OBJS[@]}" -o "$work/t"
rc=0; "$work/t" > "$work/log" 2>&1 || rc=$?
cat "$work/log"
[[ $rc -eq 0 ]] || fail "expected exit 0, got $rc"
grep -q '^gcm-debug-coverage: PASS' "$work/log" || fail "no PASS line"
n=$(grep '^skipped (Cg program arguments, run on crafted blobs below):' "$work/log" | cut -d: -f2 | wc -w)
[[ $n -eq 13 ]] || fail "skipped list changed ($n names, pinned 13)"
f=$(grep '^library forwarders' "$work/log" | cut -d: -f2 | wc -w)
[[ $f -eq 0 ]] || fail "library forwarder list changed ($f names, pinned 0: the legacy emitters are linked)"
# Mutants: one hook each made wrong in an overlay copy of a header placed
# ahead of sdk/include; the run must exit 1 naming the writer.
mutant() {   # NAME HEADER OLD NEW EXPECT
    local name=$1 hdr=$2 dir="$work/m-$1"
    mkdir -p "$dir/cell"
    cp -r "$root/sdk/include/cell/gcm" "$dir/cell/"   # siblings for quoted includes
    "$PY" - "$dir/cell/gcm/$hdr" "$dir/cell/gcm/$hdr" "$3" "$4" <<'PY'
import sys
src, dst, old, new = sys.argv[1:5]
s = open(src, encoding='utf-8').read()
assert s.count(old) >= 1, 'mutant edit did not apply'
open(dst, 'w', encoding='utf-8').write(s.replace(old, new, 1))
PY
    "$CC" -std=gnu11 -O1 -Wall -Wextra -Werror -Wno-unused-parameter -DCELL_GCM_DEBUG -DATTRIBUTE_PRXPTR= -I"$dir" -I"$work" -I"$work/shim" -I"$root/sdk/include" -I"$root/sdk/libgcm_cmd/include" -c "$root/tests/sdk/gcm-debug-coverage-host.c" -o "$dir/host.o" || fail "mutant $name: did not build"
    "$CC" "$dir/host.o" "${LEGACY_OBJS[@]}" -o "$dir/t" || fail "mutant $name: did not link"
    rc=0; "$dir/t" > "$dir/log" 2>&1 || rc=$?
    [[ $rc -eq 1 ]] || { cat "$dir/log"; fail "mutant $name: expected exit 1, got $rc"; }
    grep -q "^FAIL $5" "$dir/log" || { cat "$dir/log"; fail "mutant $name: $5 not reported"; }
    echo "mutant $name: caught ($(grep -m1 "^FAIL $5" "$dir/log"))"
}
mutant zero-span gcm_state_native.h 'PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);'     'PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 0);' 'ps3tc_gcm_state_logic_op'
mutant double gcm_state_native.h 'PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);'     'PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2); PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);' 'ps3tc_gcm_state_logic_op'
mutant short-span gcm_state_native.h 'PS3TC_GCM_DEBUG_PACKET(p, 9);' 'PS3TC_GCM_DEBUG_PACKET(p, 8);'     'ps3tc_gcm_state_transfer_data'
mutant hook-in-loop gcm_cg_bridge.h '        i += batch;
    }
    PS3TC_GCM_DEBUG_PACKET(ctx->current - (reserve)' '        PS3TC_GCM_DEBUG_PACKET(ctx->current - (reserve), w - (ctx->current - (reserve)));
        i += batch;
    }
    PS3TC_GCM_DEBUG_PACKET(ctx->current - (reserve)' 'cellGcmSetVertexProgramLoadSlot'
echo "gcm-debug-coverage-test: PASS"
