#!/usr/bin/env bash
# gcm-method-data-test.sh - every CELL_GCM_METHOD_HEADER_* / DATA_* macro in
# <cell/gcm/gcm_method_data.h> equals the word the matching cellGcmSet*
# emitter writes, via tests/sdk/gcm-method-data-host.c.
#
# The host build links the real emitters (the rsx command layer, the cellGcm
# link wrappers and gcm_state_link.c) the way gcm-inline-array-test.sh does.
# Then four mutants of the new header, each one sed edit, must each exit 1
# and fail the check named for it.
set -euo pipefail
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
cc=${CC:-cc}
fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }
command -v "$cc" >/dev/null 2>&1 || fail "no host C compiler ($cc)"
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
shim="$work/shim"
mkdir -p "$shim/sys"
printf '#include_next <ppu-types.h>\n#undef ATTRIBUTE_PRXPTR\n#define ATTRIBUTE_PRXPTR\n' > "$shim/ppu-types.h"
: > "$shim/ppc-asm.h"
printf '#define __cntlzw(x) ((x) ? (unsigned)__builtin_clz(x) : 32u)\n' > "$shim/ppu_intrinsics.h"
cat > "$shim/sys/lv2_types.h" <<'EOF'
#define lv2_fn_to_callback_ea lv2_fn_to_callback_ea_target
#include_next <sys/lv2_types.h>
#undef lv2_fn_to_callback_ea
#define lv2_fn_to_callback_ea(fn) ((uintptr_t)(fn))
EOF
hdr="$root/sdk/include/cell/gcm/gcm_method_data.h"
src="$root/sdk/libgcm_cmd/src"
build() {   # build OUTPUT [FIRST-INCLUDE-DIR]
    local out=$1 first=${2:-}
    local inc=(${first:+-I "$first"} -I "$shim" -I "$root/sdk/include" -I "$root/sdk/include/rsx"
               -I "$src/rsx_legacy" -I "$root/sdk/libgcm_cmd/include")
    # The PSL1GHT-derived emitters build as the SDK builds them: no -Werror.
    "$cc" -std=gnu11 -O2 -w -ffunction-sections -fdata-sections "${inc[@]}" -DLIBRSX_INTERNAL -c "$src/rsx_legacy/commands.c" -o "$out-commands.o"
    "$cc" -std=gnu11 -O2 -w -ffunction-sections -fdata-sections "${inc[@]}" -c "$src/gcm_rsx_wrappers.c" -o "$out-wrappers.o"
    "$cc" -std=gnu11 -O2 -Wall -Wextra -Werror "${inc[@]}" -c "$src/gcm_state_link.c" -o "$out-link.o"
    "$cc" -std=gnu11 -O2 -Wall -Wextra -Werror "${inc[@]}" -c "$root/tests/sdk/gcm-method-data-host.c" -o "$out-test.o"
    "$cc" -Wl,--gc-sections "$out-test.o" "$out-link.o" "$out-wrappers.o" "$out-commands.o" -o "$out"
}

build "$work/real"
rc=0; "$work/real" > "$work/real.log" 2>&1 || rc=$?
cat "$work/real.log"
[[ $rc -eq 0 ]] || fail "real header: expected exit 0, got $rc"
grep -q '^gcm-method-data: PASS' "$work/real.log" || fail "real header: no PASS line"

# The header also compiles as C++ with -Wall -Wextra -Werror (SPU command
# contexts are often C++).
printf '#include <stdint.h>\n#include <cell/gcm/gcm_method_data.h>\nuint32_t f(float v){ return CELL_GCM_METHOD_DATA_VERTEX_CONSTANT(v) ^ CELL_GCM_METHOD_HEADER_VERTEX_ATTRIB_INPUT_MASK(); }\n' \
    > "$work/cxx.cpp"
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Werror -I "$root/sdk/include" -c "$work/cxx.cpp" -o "$work/cxx.o" \
    || fail "header does not compile as C++17"
echo "ok   header compiles as C++17"

# mutant NAME CHECK SED-EXPR: CHECK is the label prefix that must FAIL.
mutant() {
    local name=$1 check=$2 expr=$3 dir="$work/m-$1"
    mkdir -p "$dir/cell/gcm"
    sed -e "$expr" "$hdr" > "$dir/cell/gcm/gcm_method_data.h"
    local n; n=$(diff "$hdr" "$dir/cell/gcm/gcm_method_data.h" | grep -c '^>' || true)
    [[ $n -ge 1 ]] || fail "mutant $name: the edit changed nothing"
    build "$dir/model" "$dir" 2> "$dir/build.log" || { cat "$dir/build.log" >&2; fail "mutant $name: did not build"; }
    rc=0; "$dir/model" > "$dir/model.log" 2>&1 || rc=$?
    [[ $rc -eq 1 ]] || { cat "$dir/model.log"; fail "mutant $name: expected exit 1, got $rc"; }
    grep -q "^FAIL $check" "$dir/model.log" || { cat "$dir/model.log"; fail "mutant $name: $check did not fail"; }
    echo "mutant $name: caught by '$check' (exit 1)"
}

mutant ni-bit        "SetDrawIndexArray count"      's/(CELL_GCM_METHOD((method), (count)) | 0x40000000u)/(CELL_GCM_METHOD((method), (count)))/'
mutant format-8000   "SetTexture set"               's/	          | 0x8000u))/	          ))/'
mutant remap-order   "SetTexture set 1"             's/((uint32_t)(OutB) << 14) | ((uint32_t)(OutG) << 12)/((uint32_t)(OutB) << 12) | ((uint32_t)(OutG) << 14)/'
mutant vtx-stride    "SetVertexDataArray set"       's/((uint32_t)(stride) << NV40TCL_VTXFMT_STRIDE_SHIFT)/((uint32_t)(stride) << 7)/'

echo "gcm-method-data-test: PASS"
