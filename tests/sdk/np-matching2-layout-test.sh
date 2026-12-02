#!/usr/bin/env bash
# <cell/np2/matching2.h> event and record layouts (see np-matching2-layout-test.c):
# compile with the PPU compiler as gnu99, c11 and c++17, ILP32 and LP64,
# under -Wall -Wextra -Werror; the sizeof/offsetof asserts run in every mode.
# Self-checks: dropping a member must fail an offset assert, and a header whose
# room record points at 12-byte SceNpMatching2BinAttr (the old declaration)
# must fail the pointee-size assert, and plain pointer elements in an update
# array must fail the element-width assert under -mlp64.
#
# usage: np-matching2-layout-test.sh [--ps3dev DIR] [--include DIR]
set -u
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
ps3dev="${PS3DEV:-}"; inc="$root/sdk/include"
while [ $# -gt 0 ]; do
    case "$1" in
        --ps3dev) ps3dev="$2"; shift 2 ;;
        --include) inc="$2"; shift 2 ;;
        *) echo "usage: $0 [--ps3dev DIR] [--include DIR]" >&2; exit 2 ;;
    esac
done
if [ -z "$ps3dev" ]; then
    echo "np-matching2-layout: SKIP (set PS3DEV or --ps3dev)"
    exit 0
fi
cc="$ps3dev/ppu/bin/powerpc64-ps3-elf-gcc"
{ [ -x "$cc" ] || [ -x "$cc.exe" ]; } || { echo "np-matching2-layout: FAIL: no PPU compiler under $ps3dev"; exit 1; }
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
src="$root/tests/sdk/np-matching2-layout-test.c"
status=0

for lang in c c++; do
    stds="-std=gnu99 -std=c11"; [ "$lang" = c++ ] && stds="-std=c++17"
    for std in $stds; do
        for abi in "" -mlp64; do
            label="$lang $std ${abi:-ilp32}"
            if out=$("$cc" -x "$lang" "$std" $abi -Wall -Wextra -Werror \
                    -I"$inc" -c "$src" -o "$work/p.o" 2>&1); then
                echo "np-matching2-layout: ok   compile $label"
            else
                echo "np-matching2-layout: FAIL compile $label"
                printf '%s\n' "$out" | grep -E "error" | sed 's/^/    /' | head -8
                status=1
            fi
        done
    done
done

# selfcheck <label> <expected message> <compiler args...>: the compile must
# fail, and with that assert message.
selfcheck() {
    local label=$1 expect=$2; shift 2
    if "$cc" -x c -std=c11 "$@" -c "$src" -o "$work/bad.o" > "$work/self.txt" 2>&1; then
        echo "np-matching2-layout: FAIL self-check: $label was not caught"; status=1
    elif grep -qF "$expect" "$work/self.txt"; then
        echo "np-matching2-layout: ok   self-check: $label is caught"
    else
        echo "np-matching2-layout: FAIL self-check $label failed for the wrong reason"
        sed 's/^/    /' "$work/self.txt" | head -5; status=1
    fi
}
mkdir -p "$work/ov/cell/np2" "$work/ov2/cell/np2"
# Every record pads explicitly to natural alignment, so neither packing nor
# a dropped padding field moves anything; a dropped member must.
awk '/^typedef struct SceNpMatching2LobbyDataInternal \{/ { inrec = 1 }
     inrec && /uint32_t maxSlot;/ { inrec = 0; next } { print }' \
    "$inc/cell/np2/matching2.h" > "$work/ov2/cell/np2/matching2.h"
if cmp -s "$inc/cell/np2/matching2.h" "$work/ov2/cell/np2/matching2.h"; then
    echo "np-matching2-layout: FAIL self-check could not drop the lobby maxSlot"; status=1
else
    for abi in "" -mlp64; do
        selfcheck "a dropped member (${abi:-ilp32})" \
            "SceNpMatching2LobbyDataInternal.memberIdList offset" $abi -I"$work/ov2" -I"$inc"
    done
fi
sed 's/SceNpMatching2RoomBinAttrInternal \*roomBinAttrInternal ATTRIBUTE_PRXPTR;/SceNpMatching2BinAttr *roomBinAttrInternal ATTRIBUTE_PRXPTR;/' \
    "$inc/cell/np2/matching2.h" > "$work/ov/cell/np2/matching2.h"
if cmp -s "$inc/cell/np2/matching2.h" "$work/ov/cell/np2/matching2.h"; then
    echo "np-matching2-layout: FAIL self-check could not plant the old attribute pointer"; status=1
else
    selfcheck "a room record pointing at SceNpMatching2BinAttr" \
        "SceNpMatching2RoomDataInternal.roomBinAttrInternal pointee size" -I"$work/ov" -I"$inc"
fi

# An update-info pointer array whose elements are plain pointers: correct
# record sizes, but 8-byte elements under -mlp64.
mkdir -p "$work/ov3/cell/np2"
sed 's/__ps3dk_np2_room_bin_attr_ptr \*newRoomBinAttrInternal ATTRIBUTE_PRXPTR;/SceNpMatching2RoomBinAttrInternal **newRoomBinAttrInternal ATTRIBUTE_PRXPTR;/' \
    "$inc/cell/np2/matching2.h" > "$work/ov3/cell/np2/matching2.h"
if cmp -s "$inc/cell/np2/matching2.h" "$work/ov3/cell/np2/matching2.h"; then
    echo "np-matching2-layout: FAIL self-check could not plant a plain element pointer"; status=1
else
    selfcheck "plain pointer elements in an update array (lp64)" \
        "SceNpMatching2RoomDataInternalUpdateInfo.newRoomBinAttrInternal element width" \
        -mlp64 -I"$work/ov3" -I"$inc"
fi

[ $status -eq 0 ] && echo "PASS: np-matching2-layout-test"
exit $status
