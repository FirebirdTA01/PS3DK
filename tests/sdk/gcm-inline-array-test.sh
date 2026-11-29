#!/usr/bin/env bash
# gcm-inline-array-test.sh — exact command words for the inline-array draw
# commands and their pointer forms, via tests/sdk/gcm-inline-array-host.c.
#
# The host build links the real emitters: the rsx command layer
# (rsx_legacy/commands.c, built as the SDK builds it), the cellGcm link
# wrappers (gcm_rsx_wrappers.c) and gcm_state_link.c, so the safe inline
# forms and the link-time *Unsafe forms are both checked.
#
# Then six mutants of <cell/gcm/gcm_state_native.h>, each one sed edit,
# prove the checks bite: each mutant build must exit exactly 1 and fail the
# check named for it.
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

hdr="$root/sdk/include/cell/gcm/gcm_state_native.h"
src="$root/sdk/libgcm_cmd/src"

build() {   # build OUTPUT [FIRST-INCLUDE-DIR]
    local out=$1 first=${2:-}
    local inc=(${first:+-I "$first"} -I "$shim" -I "$root/sdk/include" -I "$root/sdk/include/rsx"
               -I "$src/rsx_legacy" -I "$root/sdk/libgcm_cmd/include")
    # The PSL1GHT-derived emitters build as the SDK builds them: no -Werror,
    # their implicit-declaration and parameter warnings off.
    "$cc" -std=gnu11 -O2 -w -ffunction-sections -fdata-sections "${inc[@]}" -DLIBRSX_INTERNAL -c "$src/rsx_legacy/commands.c" -o "$out-commands.o"
    "$cc" -std=gnu11 -O2 -w -ffunction-sections -fdata-sections "${inc[@]}" -c "$src/gcm_rsx_wrappers.c" -o "$out-wrappers.o"
    "$cc" -std=gnu11 -O2 -Wall -Wextra -Werror "${inc[@]}" -c "$src/gcm_state_link.c" -o "$out-link.o"
    "$cc" -std=gnu11 -O2 -Wall -Wextra -Werror "${inc[@]}" -c "$root/tests/sdk/gcm-inline-array-host.c" -o "$out-test.o"
    "$cc" -Wl,--gc-sections "$out-test.o" "$out-link.o" "$out-wrappers.o" "$out-commands.o" -o "$out"
}

build "$work/real"
rc=0; "$work/real" > "$work/real.log" 2>&1 || rc=$?
cat "$work/real.log"
[[ $rc -eq 0 ]] || fail "real header: expected exit 0, got $rc"
grep -q '^gcm-inline-array: PASS$' "$work/real.log" || fail "real header: no PASS line"
[[ $(grep -c '^ok  ' "$work/real.log") -eq 48 ]] || fail "real header: expected 48 ok lines"

# mutant NAME CHECK SED-EXPR: CHECK is the label prefix that must FAIL.
mutant() {
    local name=$1 check=$2 expr=$3 dir="$work/m-$1"
    mkdir -p "$dir/cell/gcm"
    sed -e "$expr" "$hdr" > "$dir/cell/gcm/gcm_state_native.h"
    local n; n=$(diff "$hdr" "$dir/cell/gcm/gcm_state_native.h" | grep -c '^>' || true)
    [[ $n -ge 1 ]] || fail "mutant $name: the edit changed nothing"
    build "$dir/model" "$dir" 2> "$dir/build.log" || { cat "$dir/build.log" >&2; fail "mutant $name: did not build"; }
    rc=0; "$dir/model" > "$dir/model.log" 2>&1 || rc=$?
    [[ $rc -eq 1 ]] || { cat "$dir/model.log"; fail "mutant $name: expected exit 1, got $rc"; }
    grep -q "^FAIL $check" "$dir/model.log" || { cat "$dir/model.log"; fail "mutant $name: $check did not fail"; }
    echo "mutant $name: caught by '$check' (exit 1)"
}

mutant ni-flag         "SetDrawInlineArrayPointer count 7"        's/(PS3TC_GCM_METHOD((m), (n)) | 0x40000000u)/(PS3TC_GCM_METHOD((m), (n)))/'
mutant pointer-offset  "SetDrawInlineArrayPointerUnsafe count 7"  's/\*pointer        = (void \*)(ctx->current + 1);/*pointer        = (void *)(ctx->current + 0);/'
mutant index16-method  "SetDrawInlineIndexArray16Pointer count 7" '0,/ps3tc_gcm_inline_pointer(ctx, NV40TCL_VB_ELEMENT_U16,/s//ps3tc_gcm_inline_pointer(ctx, NV40TCL_VB_ELEMENT_U32,/'
mutant pad-formula     "SetDrawInlineArrayAlignedPointerUnsafe count 8 from word 0" 's/+ 4u) \& 15u) >> 2)/+ 8u) \& 15u) >> 2)/'
mutant aligned-reserve "SetDrawInlineArrayAlignedPointer, room count + 3" 's/ps3tc_gcm_reserve(ctx, count + 4u)/ps3tc_gcm_reserve(ctx, count + 1u)/'
mutant refusal-pointer "SetDrawInlineArrayPointer, ring one word short" '0,/{ \*pointer = 0; return; }/s//{ return; }/'

echo "gcm-inline-array-test: PASS"
