#!/usr/bin/env bash
# gcm-texture-unsafe-test.sh - the texture writers' Unsafe forms (native and
# link-time) write exactly their safe form's words
# (tests/sdk/gcm-texture-unsafe-host.c), then mutants of
# <cell/gcm/gcm_tex_bridge.h> that must each exit 1 with the named check failing.
set -euo pipefail
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
CC=${CC:-cc}
src="$root/tests/sdk/gcm-texture-unsafe-host.c"
hdr="$root/sdk/include/cell/gcm/gcm_tex_bridge.h"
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
[[ $(grep -c '^ok  ' "$work/real.log") -eq 36 ]] || fail "real header: expected 36 ok lines"
# The CELL_GCM_DEBUG build: a texture hook that appends words must not move
# the packet the writer reports (safe, unsafe native, link-time, UnsafeInline).
"$CC" -std=gnu11 -Wall -Wextra -Werror -O2 -DATTRIBUTE_PRXPTR= -DCELL_GCM_DEBUG     -I"$root/sdk/include" -I"$root/sdk/libgcm_cmd/include" "$src" -o "$work/dbg"
rc=0; "$work/dbg" > "$work/dbg.log" 2>&1 || rc=$?
cat "$work/dbg.log"
[[ $rc -eq 0 ]] || fail "debug build: exit $rc"
[[ $(grep -c '^ok  ' "$work/dbg.log") -eq 7 ]] || fail "debug build: expected 7 ok lines"
mutant() {
    local name=$1 check=$2 expr=$3 dir="$work/m-$1"
    mkdir -p "$dir/cell/gcm"
    sed -e "$expr" "$hdr" > "$dir/cell/gcm/gcm_tex_bridge.h"
    cmp -s "$hdr" "$dir/cell/gcm/gcm_tex_bridge.h" && fail "mutant $name: the edit changed nothing"
    build "$dir/model" "$dir" 2> "$dir/build.log" || { cat "$dir/build.log" >&2; fail "mutant $name: did not build"; }
    rc=0; "$dir/model" > "$dir/model.log" 2>&1 || rc=$?
    [[ $rc -eq 1 ]] || { cat "$dir/model.log"; fail "mutant $name: expected exit 1, got $rc"; }
    grep -q "^FAIL $check" "$dir/model.log" || { cat "$dir/model.log"; fail "mutant $name: $check did not fail"; }
    echo "mutant $name: caught by '$check' (exit 1)"
}
mutant load-unsafe-count 'SetTexture unsafe native' '0,/    ctx->current += 9;/s//    ctx->current += 8;/'
mutant remap-unsafe-word 'SetTextureRemap unsafe native' '/static inline void ps3tc_gcm_tex_remap_unsafe/,/^}/ s/\*w   = remap;/*w   = remap ^ 1u;/'
# the unsafe load's packet start recomputed after the hooks (the hazard the KEEP avoids)
dbg_mutant() {
    local name=$1 check=$2 expr=$3 dir="$work/d-$1"
    mkdir -p "$dir/cell/gcm"
    sed -e "$expr" "$hdr" > "$dir/cell/gcm/gcm_tex_bridge.h"
    cmp -s "$hdr" "$dir/cell/gcm/gcm_tex_bridge.h" && fail "mutant $name: the edit changed nothing"
    "$CC" -std=gnu11 -Wall -Wextra -Werror -O2 -DATTRIBUTE_PRXPTR= -DCELL_GCM_DEBUG -I"$dir" \
        -I"$root/sdk/include" -I"$root/sdk/libgcm_cmd/include" "$src" -o "$dir/model" 2> "$dir/build.log" \
        || { cat "$dir/build.log" >&2; fail "mutant $name: did not build"; }
    rc=0; "$dir/model" > "$dir/model.log" 2>&1 || rc=$?
    [[ $rc -eq 1 ]] || { cat "$dir/model.log"; fail "mutant $name: expected exit 1, got $rc"; }
    grep -q "^FAIL $check" "$dir/model.log" || { cat "$dir/model.log"; fail "mutant $name: $check did not fail"; }
    echo "mutant $name: caught by '$check' (exit 1)"
}
dbg_mutant late-packet-start 'SetTexture unsafe native' '/static inline void ps3tc_gcm_load_texture_border_unsafe/,/^}/ s/PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 9);/PS3TC_GCM_DEBUG_PACKET(ctx->current - 9, 9);/'
echo "gcm-texture-unsafe-test: PASS"
