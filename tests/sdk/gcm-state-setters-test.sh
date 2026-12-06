#!/usr/bin/env bash
# gcm-state-setters-test.sh — exact command words for SetLineWidth,
# SetLineStippleEnable, SetLineStipplePattern, SetClipMinMax, SetAnisoSpread,
# SetNotify and SetNotifyIndex (safe, unsafe native and link-time *Unsafe),
# via tests/sdk/gcm-state-setters-host.c.
#
# Then six mutants of <cell/gcm/gcm_state_native.h>, each one sed edit (it may
# touch both the safe and the unsafe native), prove the checks bite: each
# mutant build must exit exactly 1 and fail a check of the command it breaks.
set -euo pipefail
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
CC=${CC:-cc}
src="$root/tests/sdk/gcm-state-setters-host.c"
hdr="$root/sdk/include/cell/gcm/gcm_state_native.h"
fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }
command -v "$CC" >/dev/null 2>&1 || fail "no host C compiler ($CC)"
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT

# build OUT [INCLUDE-FIRST]: compile the host test; a mutant header directory
# goes first on the include path so <cell/gcm/gcm_state_native.h> resolves there.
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
grep -q '^gcm-state-setters: PASS$' "$work/real.log" || fail "real header: no PASS line"
# 35 checks x 4 (safe, unsafe native, link-time Unsafe, refusal) + the field-mask check
[[ $(grep -c '^ok  ' "$work/real.log") -eq 141 ]] || fail "real header: expected 141 ok lines"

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

mutant notify-no-nop    SetNotify             's/PS3TC_GCM_METHOD(NV40TCL_NOP, 1)/PS3TC_GCM_METHOD(NV40TCL_NOTIFY, 1)/'
mutant notify-raw-index SetNotifyIndex        's/PS3TC_GCM_CONTEXT_DMA_NOTIFY_MAIN_0 - index/index/'
mutant stipple-swapped  SetLineStipplePattern 's/((uint32_t)pattern << 16) | (uint32_t)factor/((uint32_t)factor << 16) | (uint32_t)pattern/'
mutant clip-far-first   SetClipMinMax         's/NV40TCL_DEPTH_RANGE_NEAR, 2/NV40TCL_DEPTH_RANGE_FAR, 2/'
mutant aniso-no-mask    "SetAnisoSpread field masks" 's/(vReduceSamplesEnable \& 0x1u) << 20/(vReduceSamplesEnable \& 0xffu) << 20/'
mutant width-method     SetLineWidth          's/PS3TC_GCM_METHOD(NV40TCL_LINE_WIDTH, 1)/PS3TC_GCM_METHOD(NV40TCL_LINE_STIPPLE_ENABLE, 1)/'
mutant vaim-method      SetVertexAttribInputMask 's/PS3TC_GCM_METHOD(NV40TCL_VP_ATTRIB_EN, 1)/PS3TC_GCM_METHOD(NV40TCL_VP_RESULT_EN, 1)/'
mutant vaim-sign-extend SetVertexAttribInputMask 's/p\[1\] = (uint32_t)mask;/p[1] = (uint32_t)(int16_t)mask;/'

mutant vd2s-sign-extend SetVertexData2s 's/p\[1\] = ((uint32_t)(uint16_t)v\[0\] | /p[1] = ((uint32_t)v[0] | /'
mutant vd4ub-byte-order SetVertexData4ub 's/p\[1\] = ((uint32_t)v\[0\] | ((uint32_t)v\[1\] << 8)/p[1] = ((uint32_t)v[1] | ((uint32_t)v[0] << 8)/'
mutant vfmt-stride-shift SetVertexDataArrayFormat 's/((uint32_t)stride << NV40TCL_VTXFMT_STRIDE_SHIFT)/((uint32_t)stride << NV40TCL_VTXFMT_SIZE_SHIFT)/'
mutant voff-location-bit SetVertexDataArrayOffset 's/(((uint32_t)location << 31) | offset)/(((uint32_t)location << 30) | offset)/'
mutant psp-count SetPolygonStipplePattern 's/PS3TC_GCM_METHOD(NV40TCL_POLYGON_STIPPLE_PATTERN(0), 32)/PS3TC_GCM_METHOD(NV40TCL_POLYGON_STIPPLE_PATTERN(0), 31)/'
mutant vss-method SetVertexProgramStartSlot 's/PS3TC_GCM_METHOD(NV40TCL_VP_START_FROM_ID, 1)/PS3TC_GCM_METHOD(0x1e9cu, 1)/'
mutant tloc-base SetTransferLocation 's/GCM_DMA_MEMORY_FRAME_BUFFER + location/GCM_DMA_MEMORY_FRAME_BUFFER | (location \& 1u) | 2u/'
mutant vrc-threshold 'SetVertexProgramRegisterCount(32)' 's/(registerCount <= 32u)/(registerCount < 32u)/'
mutant vdb-count SetVertexDataBase 's/PS3TC_GCM_METHOD(PS3TC_NV40TCL_VERTEX_DATA_BASE_OFFSET, 2)/PS3TC_GCM_METHOD(PS3TC_NV40TCL_VERTEX_DATA_BASE_OFFSET, 1)/'
mutant ucmd-subchannel SetUserCommand 's/PS3TC_GCM_SUBCHANNEL_METHOD(7, PS3TC_GCM_USER_COMMAND_METHOD, 1)/PS3TC_GCM_SUBCHANNEL_METHOD(6, PS3TC_GCM_USER_COMMAND_METHOD, 1)/'
mutant belc-swap SetWriteBackEndLabelForConditional 's/(value \& 0xff00ff00u) | ((value >> 16) \& 0xffu) | ((value \& 0xffu) << 16)/value/'
mutant txlc-value SetWriteTextureLabelForConditional 's/p\[3\] = value;/p[3] = ~value;/'
mutant vd1f-slot SetVertexData1f 's/(0x00001e40u + 4u \* (uint32_t)(i))/(0x00001e40u + 16u * (uint32_t)(i))/'
mutant npt-method SetNoParanoidTextureFetches 's/#define PS3TC_NV40TCL_NO_PARANOID_TEXTURE_FETCHES    0x00001fe8u/#define PS3TC_NV40TCL_NO_PARANOID_TEXTURE_FETCHES    0x00001fecu/'
mutant itp-offset-mask SetInlineTransferPointer 's/w\[1\] = dstOffset \& ~0x3fu;/w[1] = dstOffset;/'
mutant itap-pad SetInlineTransferAlignedPointer 's/return (4u - (((uint32_t)((uintptr_t)w >> 2) + lead) \& 3u)) \& 3u;/return (3u - (((uint32_t)((uintptr_t)w >> 2) + lead) \& 3u)) \& 3u;/'
mutant sit-pad-word SetInlineTransfer '0,/if (sizeInWords \& 1u) p\[10 + sizeInWords\] = 0;/s//if (sizeInWords \& 1u) p[10 + sizeInWords] = 1;/'
mutant vcp-count SetVertexProgramConstantsPointer 's/PS3TC_GCM_METHOD(NV40TCL_VP_UPLOAD_CONST_ID, (words) + 1u)/PS3TC_GCM_METHOD(NV40TCL_VP_UPLOAD_CONST_ID, (words))/'
mutant pbp-scale SetVertexProgramParameterBlockPointer '0,/constCount \* 4u, pointer);/s//constCount * 3u, pointer);/'

# link_mutant NAME CHECK SED-EXPR: mutate a copy of gcm_state_link.c only;
# CHECK's link-time Unsafe leg must FAIL while its safe leg still passes,
# proving the third leg runs the real link-time function.
link_mutant() {
    local name=$1 check=$2 expr=$3 dir="$work/lm-$1" lsrc="$root/sdk/libgcm_cmd/src/gcm_state_link.c"
    mkdir -p "$dir"
    sed -e "$expr" "$lsrc" > "$dir/gcm_state_link.c"
    cmp -s "$lsrc" "$dir/gcm_state_link.c" && fail "link mutant $name: the edit changed nothing"
    "$CC" -std=gnu11 -Wall -Wextra -Werror -O2 -DATTRIBUTE_PRXPTR= "-DSTATE_LINK_SRC=\"$dir/gcm_state_link.c\"" \
        -I"$root/sdk/include" -I"$root/sdk/libgcm_cmd/include" "$src" -o "$dir/model" 2> "$dir/build.log" \
        || { cat "$dir/build.log" >&2; fail "link mutant $name: did not build"; }
    rc=0; "$dir/model" > "$dir/model.log" 2>&1 || rc=$?
    [[ $rc -eq 1 ]] || { cat "$dir/model.log"; fail "link mutant $name: expected exit 1, got $rc"; }
    grep -q "^FAIL $check link-time Unsafe$" "$dir/model.log" || { cat "$dir/model.log"; fail "link mutant $name: $check link leg did not fail"; }
    grep -q "^ok   $check safe$" "$dir/model.log" || { cat "$dir/model.log"; fail "link mutant $name: $check safe leg should still pass"; }
    echo "link mutant $name: caught by '$check link-time Unsafe' only (exit 1)"
}

link_mutant vd2s-link-index  SetVertexData2s  's/ps3tc_gcm_state_vertex_data_2s_unsafe(context, index, v);/ps3tc_gcm_state_vertex_data_2s_unsafe(context, index + 1, v);/'
link_mutant vd4ub-link-index SetVertexData4ub 's/ps3tc_gcm_state_vertex_data_4ub_unsafe(context, index, v);/ps3tc_gcm_state_vertex_data_4ub_unsafe(context, index + 1, v);/'

echo "gcm-state-setters-test: PASS"
