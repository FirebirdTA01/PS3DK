#!/usr/bin/env bash
# <cell/sysutil_webbrowser.h> record layouts (see webbrowser-layout-test.c):
# compile with the PPU compiler as gnu99, c11 and c++17, ILP32 and LP64,
# under -Wall -Wextra -Werror; the sizeof/offsetof/width asserts run in every
# mode.  Every function the header declares must be a libsysutil stub export.
# Self-checks: a dropped member must fail an offset assert, and a callback
# member without ATTRIBUTE_PRXPTR must fail the width assert under -mlp64.
#
# usage: webbrowser-layout-test.sh [--ps3dev DIR] [--include DIR]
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
    echo "webbrowser-layout: SKIP (set PS3DEV or --ps3dev)"
    exit 0
fi
cc="$ps3dev/ppu/bin/powerpc64-ps3-elf-gcc"
{ [ -x "$cc" ] || [ -x "$cc.exe" ]; } || { echo "webbrowser-layout: FAIL: no PPU compiler under $ps3dev"; exit 1; }
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
src="$root/tests/sdk/webbrowser-layout-test.c"
status=0

for lang in c c++; do
    stds="-std=gnu99 -std=c11"; [ "$lang" = c++ ] && stds="-std=c++17"
    for std in $stds; do
        for abi in "" -mlp64; do
            label="$lang $std ${abi:-ilp32}"
            if out=$("$cc" -x "$lang" "$std" $abi -Wall -Wextra -Werror \
                    -I"$inc" -c "$src" -o "$work/p.o" 2>&1); then
                echo "webbrowser-layout: ok   compile $label"
            else
                echo "webbrowser-layout: FAIL compile $label"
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
        echo "webbrowser-layout: FAIL self-check: $label was not caught"; status=1
    elif grep -qF "$expect" "$work/self.txt"; then
        echo "webbrowser-layout: ok   self-check: $label is caught"
    else
        echo "webbrowser-layout: FAIL self-check $label failed for the wrong reason"
        sed 's/^/    /' "$work/self.txt" | head -5; status=1
    fi
}

# Every declared function is a libsysutil stub export.
nids="$root/tools/nidgen/nids/extracted/libsysutil_stub.yaml"
missing=$(grep -oE '\bcellWeb[A-Za-z0-9_]+[[:space:]]*\(' "$inc/cell/sysutil_webbrowser.h" \
          | sed 's/[[:space:](]//g' | sort -u | while read -r fn; do
              grep -qx -- "- name: $fn" "$nids" || echo "$fn"; done)
declared=$(grep -oE '\bcellWeb[A-Za-z0-9_]+[[:space:]]*\(' "$inc/cell/sysutil_webbrowser.h" | sort -u | wc -l)
if [ "$declared" -lt 39 ]; then
    echo "webbrowser-layout: FAIL only $declared declared functions found (want 39)"; status=1
elif [ -n "$missing" ]; then
    echo "webbrowser-layout: FAIL declared but not a libsysutil stub export: $missing"; status=1
else
    echo "webbrowser-layout: ok   $declared declared functions are libsysutil stub exports"
fi

mkdir -p "$work/ov/cell" "$work/ov2/cell"
awk '/^} CellWebBrowserConfig;/ { done = 1 }
     !done && /int32_t tab_count;/ { done = 1; next } { print }' \
    "$inc/cell/sysutil_webbrowser.h" > "$work/ov2/cell/sysutil_webbrowser.h"
if cmp -s "$inc/cell/sysutil_webbrowser.h" "$work/ov2/cell/sysutil_webbrowser.h"; then
    echo "webbrowser-layout: FAIL self-check could not drop tab_count"; status=1
else
    for abi in "" -mlp64; do
        selfcheck "a dropped member (${abi:-ilp32})" \
            "CellWebBrowserConfig.exit_cb offset" $abi -I"$work/ov2" -I"$inc"
    done
fi
sed 's/CellWebBrowserCallback request_cb ATTRIBUTE_PRXPTR;/CellWebBrowserCallback request_cb;/' \
    "$inc/cell/sysutil_webbrowser.h" > "$work/ov/cell/sysutil_webbrowser.h"
if cmp -s "$inc/cell/sysutil_webbrowser.h" "$work/ov/cell/sysutil_webbrowser.h"; then
    echo "webbrowser-layout: FAIL self-check could not plant a plain callback"; status=1
else
    selfcheck "a plain callback member (lp64)" \
        "CellWebBrowserConfig2.request_cb width" -mlp64 -I"$work/ov" -I"$inc"
fi

[ $status -eq 0 ] && echo "PASS: webbrowser-layout-test"
exit $status
