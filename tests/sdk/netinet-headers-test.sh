#!/usr/bin/env bash
# <netinet/ip.h>, <netinet/icmp.h>, <netinet/tcp.h> (see netinet-headers-test.c):
# compile with the PPU compiler as gnu99, c11 and c++17, ILP32 and LP64,
# under -O2 -Wall -Wextra -Werror; the wire-layout and value asserts run in
# every mode, and ip_ver_hl_45() must compile to a load of 0x45 (version in
# the high nibble).
# Self-checks: swapping the version/length bitfields must change that
# constant, and widening ip_len must fail a layout assert.
#
# usage: netinet-headers-test.sh [--ps3dev DIR] [--include DIR]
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
    echo "netinet-headers: SKIP (set PS3DEV or --ps3dev)"
    exit 0
fi
cc="$ps3dev/ppu/bin/powerpc64-ps3-elf-gcc"
{ [ -x "$cc" ] || [ -x "$cc.exe" ]; } || { echo "netinet-headers: FAIL: no PPU compiler under $ps3dev"; exit 1; }
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
src="$root/tests/sdk/netinet-headers-test.c"
status=0

# ver_hl_const INCLUDE-DIR LANG STD ABI: the constant ip_ver_hl_45 returns.
ver_hl_const() {
    "$cc" -x "$2" "$3" $4 -O2 -I"$1" -I"$inc" -S "$src" -o "$work/v.s" 2>/dev/null || { echo none; return; }
    awk '/^\.L\.ip_ver_hl_45:|^ip_ver_hl_45:$/{f=1} f && /^[ \t]+li[ \t]+3,/{sub(/.*li[ \t]+3,/,""); print; exit}' "$work/v.s"
}

for lang in c c++; do
    stds="-std=gnu99 -std=c11"; [ "$lang" = c++ ] && stds="-std=c++17"
    for std in $stds; do
        for abi in "" -mlp64; do
            label="$lang $std ${abi:-ilp32}"
            if out=$("$cc" -x "$lang" "$std" $abi -O2 -Wall -Wextra -Werror \
                    -I"$inc" -c "$src" -o "$work/p.o" 2>&1); then
                echo "netinet-headers: ok   compile $label"
            else
                echo "netinet-headers: FAIL compile $label"
                printf '%s\n' "$out" | grep -E "error" | sed 's/^/    /' | head -8
                status=1
            fi
            k=$(ver_hl_const "$inc" "$lang" "$std" "$abi")
            if [ "$k" = "69" ]; then
                echo "netinet-headers: ok   version in the high nibble ($label)"
            else
                echo "netinet-headers: FAIL ip_ver_hl_45 returns '$k', expected 69 (0x45) ($label)"
                status=1
            fi
        done
    done
done

# Self-check 1: version/length bitfields swapped -> the constant changes.
mkdir -p "$work/swap/netinet"
sed -e 's/unsigned char ver:4;/unsigned char hl_tmp:4;/' -e 's/unsigned char hl:4;/unsigned char ver:4;/' \
    -e 's/unsigned char hl_tmp:4;/unsigned char hl:4;/' "$inc/netinet/ip.h" > "$work/swap/netinet/ip.h"
k=$(ver_hl_const "$work/swap" c -std=c11 "")
if [ -n "$k" ] && [ "$k" != "69" ] && [ "$k" != "none" ]; then
    echo "netinet-headers: ok   self-check: swapped bitfields are caught ($k)"
else
    echo "netinet-headers: FAIL self-check: swapped bitfields not caught ($k)"; status=1
fi

# Self-check 2: a widened ip_len must fail a layout assert.
mkdir -p "$work/wide/netinet"
sed -e 's/unsigned short ip_len;/unsigned int   ip_len;/' "$inc/netinet/ip.h" > "$work/wide/netinet/ip.h"
if "$cc" -x c -std=c11 -O2 -I"$work/wide" -I"$inc" -c "$src" -o "$work/w.o" > "$work/w.log" 2>&1; then
    echo "netinet-headers: FAIL self-check: widened ip_len was not caught"; status=1
elif grep -q "IP_HDR" "$work/w.log"; then
    echo "netinet-headers: ok   self-check: widened ip_len is caught"
else
    echo "netinet-headers: FAIL self-check: widened ip_len failed for another reason"; sed 's/^/    /' "$work/w.log" | head -5; status=1
fi

[ "$status" -eq 0 ] && echo "netinet-headers: PASS"
exit $status
