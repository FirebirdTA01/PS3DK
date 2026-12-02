#!/usr/bin/env bash
# <cell/spudll.h> record layouts (see spudll-layout-test.c): compile with the
# PPU compiler as gnu99, c11 and c++17, ILP32 and LP64, under -Wall -Wextra
# -Werror; the size/alignment/offset/width asserts run in every mode.  Every
# function the header declares must be a libspudll stub export.
# Self-checks: a plain pointer member must fail a width assert under -mlp64,
# and a handle without its 16-byte alignment must fail the alignment assert.
#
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
    echo "spudll-layout: SKIP (set PS3DEV or --ps3dev)"
    exit 0
fi
cc="$ps3dev/ppu/bin/powerpc64-ps3-elf-gcc"
{ [ -x "$cc" ] || [ -x "$cc.exe" ]; } || { echo "spudll-layout: FAIL: no PPU compiler under $ps3dev"; exit 1; }
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
src="$root/tests/sdk/spudll-layout-test.c"
status=0

for lang in c c++; do
    stds="-std=gnu99 -std=c11"; [ "$lang" = c++ ] && stds="-std=c++17"
    for std in $stds; do
        for abi in "" -mlp64; do
            label="$lang $std ${abi:-ilp32}"
            if out=$("$cc" -x "$lang" "$std" $abi -Wall -Wextra -Werror \
                    -I"$inc" -c "$src" -o "$work/p.o" 2>&1); then
                echo "spudll-layout: ok   compile $label"
            else
                echo "spudll-layout: FAIL compile $label"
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
        echo "spudll-layout: FAIL self-check: $label was not caught"; status=1
    elif grep -qF "$expect" "$work/self.txt"; then
        echo "spudll-layout: ok   self-check: $label is caught"
    else
        echo "spudll-layout: FAIL self-check $label failed for the wrong reason"
        sed 's/^/    /' "$work/self.txt" | head -5; status=1
    fi
}

# Every declared function is a libspudll stub export.
nids="$root/tools/nidgen/nids/extracted/libspudll_stub.yaml"
missing=$(grep -oE '\bcellSpudll[A-Za-z0-9_]+[[:space:]]*\(' "$inc/cell/spudll.h" \
          | sed 's/[[:space:](]//g' | sort -u | while read -r fn; do
              grep -qx -- "- name: $fn" "$nids" || echo "$fn"; done)
declared=$(grep -oE '\bcellSpudll[A-Za-z0-9_]+[[:space:]]*\(' "$inc/cell/spudll.h" | sort -u | wc -l)
if [ "$declared" -lt 2 ]; then
    echo "spudll-layout: FAIL only $declared declared functions found (want 2)"; status=1
elif [ -n "$missing" ]; then
    echo "spudll-layout: FAIL declared but not a libspudll stub export: $missing"; status=1
else
    echo "spudll-layout: ok   $declared declared functions are libspudll stub exports"
fi

mkdir -p "$work/ov/cell" "$work/ov2/cell"
sed 's/void \*unresolvedSymbolValueForObject ATTRIBUTE_PRXPTR;/void *unresolvedSymbolValueForObject;/' \
    "$inc/cell/spudll.h" > "$work/ov/cell/spudll.h"
if cmp -s "$inc/cell/spudll.h" "$work/ov/cell/spudll.h"; then
    echo "spudll-layout: FAIL self-check could not plant a plain pointer"; status=1
else
    selfcheck "a plain pointer member (lp64)" \
        "CellSpudllHandleConfig.unresolvedSymbolValueForObject width" -mlp64 -I"$work/ov" -I"$inc"
fi
sed 's/} __attribute__((aligned(16))) CellSpudllHandle;/} CellSpudllHandle;/' \
    "$inc/cell/spudll.h" > "$work/ov2/cell/spudll.h"
if cmp -s "$inc/cell/spudll.h" "$work/ov2/cell/spudll.h"; then
    echo "spudll-layout: FAIL self-check could not drop the handle alignment"; status=1
else
    selfcheck "an 8-byte-aligned handle" "CellSpudllHandle alignment" -I"$work/ov2" -I"$inc"
fi

[ $status -eq 0 ] && echo "PASS: spudll-layout-test"
exit $status
