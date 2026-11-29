#!/usr/bin/env bash
# gcm-texture-setters-test.sh — exact command words for the texture sampler
# commands (SetTextureBorder, SetTextureRemap, SetTextureAddressAnisoBiasRemap,
# SetTextureControlAlphaKill, SetTextureFilterSigned and the vertex-texture
# Address/Filter/Control/BorderColor), plus the words of the commands whose
# natives were generalized, via tests/sdk/gcm-texture-setters-host.c.
#
# Then six mutants of <cell/gcm/gcm_tex_bridge.h>, each one sed edit, prove the
# checks bite: each mutant build must exit exactly 1 and fail the check of the
# command it breaks.
set -euo pipefail
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
CC=${CC:-cc}
src="$root/tests/sdk/gcm-texture-setters-host.c"
hdr="$root/sdk/include/cell/gcm/gcm_tex_bridge.h"
fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }
command -v "$CC" >/dev/null 2>&1 || fail "no host C compiler ($CC)"
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT

build() {
    local out=$1 first=${2:-}
    "$CC" -std=gnu11 -Wall -Wextra -Werror -O2 -DATTRIBUTE_PRXPTR= \
        ${first:+-I"$first"} -I"$root/sdk/include" -I"$root/sdk/libgcm_cmd/include" \
        "$src" -o "$out"
}

build "$work/real"
rc=0; "$work/real" > "$work/real.log" 2>&1 || rc=$?
cat "$work/real.log"
[[ $rc -eq 0 ]] || fail "real header: expected exit 0, got $rc"
grep -q '^gcm-texture-setters: PASS$' "$work/real.log" || fail "real header: no PASS line"
[[ $(grep -c '^ok  ' "$work/real.log") -eq 30 ]] || fail "real header: expected 30 ok lines"

# mutant NAME CHECK SED-EXPR: CHECK is the label prefix that must FAIL.
mutant() {
    local name=$1 check=$2 expr=$3 dir="$work/m-$1"
    mkdir -p "$dir/cell/gcm"
    sed -e "$expr" "$hdr" > "$dir/cell/gcm/gcm_tex_bridge.h"
    local n; n=$(diff "$hdr" "$dir/cell/gcm/gcm_tex_bridge.h" | grep -c '^>' || true)
    [[ $n -ge 1 ]] || fail "mutant $name: the edit changed nothing"
    build "$dir/model" "$dir" 2> "$dir/build.log" || { cat "$dir/build.log" >&2; fail "mutant $name: did not build"; }
    rc=0; "$dir/model" > "$dir/model.log" 2>&1 || rc=$?
    [[ $rc -eq 1 ]] || { cat "$dir/model.log"; fail "mutant $name: expected exit 1, got $rc"; }
    grep -q "^FAIL $check" "$dir/model.log" || { cat "$dir/model.log"; fail "mutant $name: $check did not fail"; }
    echo "mutant $name: caught by '$check' (exit 1)"
}

mutant signed-remap-shift SetTextureAddressAnisoBiasRemap 's/((uint32_t)signedRemap << 24)/((uint32_t)signedRemap << 20)/'
mutant alphakill-shift    SetTextureControlAlphaKill      's/((uint32_t)alphakill << 2)/((uint32_t)alphakill << 3)/'
mutant blue-sign-bit      SetTextureFilterSigned          's/((uint32_t)bs << 31)/((uint32_t)bs << 27)/'
mutant border-ignored     "SetTextureBorder border 0"     's/((uint32_t)(border \& 1u) << 3)/((uint32_t)(1u | (border \& 0u)) << 3)/'
mutant vertex-lod-mask    "SetVertexTextureControl minlod mask" 's/((uint32_t)minlod \& 0xfffu)/((uint32_t)minlod)/'
mutant remap-method       SetTextureRemap                 '/ps3tc_gcm_tex_remap(CellGcmContextData/,/^}/ s/NV40TCL_TEX_SWIZZLE(index)/NV40TCL_TEX_FILTER(index)/'

echo "gcm-texture-setters-test: PASS"
