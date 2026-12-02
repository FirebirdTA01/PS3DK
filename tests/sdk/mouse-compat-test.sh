#!/usr/bin/env bash
# <io/mouse.h> and <cell/mouse.h> spell the mouse report records two ways;
# they must be one type (see mouse-compat-test.c).  Compile with the PPU
# compiler as gnu99, c11 and c++17, ILP32 and LP64, under -Wall -Wextra
# -Werror.  Self-checks: a <cell/mouse.h> whose list types are distinct
# structs must fail, and so must an <io/mouse.h> without `list_num`.
#
# usage: mouse-compat-test.sh [--ps3dev DIR] [--include DIR]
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
    echo "mouse-compat: SKIP (set PS3DEV or --ps3dev)"
    exit 0
fi
cc="$ps3dev/ppu/bin/powerpc64-ps3-elf-gcc"
{ [ -x "$cc" ] || [ -x "$cc.exe" ]; } || { echo "mouse-compat: FAIL: no PPU compiler under $ps3dev"; exit 1; }
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
src="$root/tests/sdk/mouse-compat-test.c"
status=0

for lang in c c++; do
    stds="-std=gnu99 -std=c11"; [ "$lang" = c++ ] && stds="-std=c++17"
    for std in $stds; do
        for abi in "" -mlp64; do
            label="$lang $std ${abi:-ilp32}"
            if out=$("$cc" -x "$lang" "$std" $abi -Wall -Wextra -Werror \
                    -I"$inc" -c "$src" -o "$work/p.o" 2>&1); then
                echo "mouse-compat: ok   compile $label"
            else
                echo "mouse-compat: FAIL compile $label"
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
        echo "mouse-compat: FAIL self-check: $label was not caught"; status=1
    elif grep -qF "$expect" "$work/self.txt"; then
        echo "mouse-compat: ok   self-check: $label is caught"
    else
        echo "mouse-compat: FAIL self-check $label failed for the wrong reason"
        sed 's/^/    /' "$work/self.txt" | head -5; status=1
    fi
}

mkdir -p "$work/ov/cell" "$work/ov2/io"
# The distinct-struct form of <cell/mouse.h> (two spellings, two types).
awk '/^typedef mouseDataList +CellMouseDataList;/ {
         print "typedef struct CellMouseDataList { __extension__ union { uint32_t list_num; uint32_t count; }; CellMouseData list[MOUSE_MAX_DATA_LIST]; } CellMouseDataList;"; next }
     { print }' "$inc/cell/mouse.h" > "$work/ov/cell/mouse.h"
if cmp -s "$inc/cell/mouse.h" "$work/ov/cell/mouse.h"; then
    echo "mouse-compat: FAIL self-check could not plant distinct list types"; status=1
else
    for abi in "" -mlp64; do
        selfcheck "distinct list types (${abi:-ilp32})" "incompatible pointer type" \
            $abi -Wall -Wextra -Werror -I"$work/ov" -I"$inc"
    done
fi
# The PSL1GHT form of <io/mouse.h> (count only).
sed 's/^        u32 list_num;$//' "$inc/io/mouse.h" > "$work/ov2/io/mouse.h"
if cmp -s "$inc/io/mouse.h" "$work/ov2/io/mouse.h"; then
    echo "mouse-compat: FAIL self-check could not drop list_num"; status=1
else
    selfcheck "a list without list_num" "list_num" -I"$work/ov2" -I"$inc"
fi

[ $status -eq 0 ] && echo "PASS: mouse-compat-test"
exit $status
