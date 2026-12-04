#!/usr/bin/env bash
# gcm-struct-header-test.sh - <cell/gcm/gcm_struct.h> gives the GCM structure
# types on its own, after <cell/gcm.h> and before it, as C and C++, for the
# PPU in both data models (-Wall -Wextra -Werror).  This checkout's header is
# laid over the installed SDK.
#
# usage: gcm-struct-header-test.sh [--ps3dev DIR]
set -u
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
ps3dev="${PS3DEV:-}"
while [ $# -gt 0 ]; do
    case "$1" in
        --ps3dev) ps3dev="$2"; shift 2 ;;
        *) echo "usage: $0 [--ps3dev DIR]" >&2; exit 2 ;;
    esac
done
if [ -z "$ps3dev" ]; then
    echo "gcm-struct-header: SKIP (set PS3DEV or --ps3dev)"
    exit 0
fi
sdk="${PS3DK:-$ps3dev/ps3dk}"
cc="$ps3dev/ppu/bin/powerpc64-ps3-elf-gcc"
{ [ -x "$cc" ] || [ -x "$cc.exe" ]; } || { echo "gcm-struct-header: FAIL: no PPU compiler under $ps3dev"; exit 1; }
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
mkdir -p "$work/ov/cell/gcm"
cp "$root/sdk/include/cell/gcm/gcm_struct.h" "$work/ov/cell/gcm/"
status=0; n=0
use='int vm_use(void) {
    CellGcmSurface s; CellGcmTexture t; CellGcmConfig c; CellGcmReportData r;
    CellGcmZcullInfo z; CellGcmDisplayInfo d;
    (void)s; (void)t; (void)c; (void)r; (void)z; (void)d;
    return (int)(sizeof(CellGcmSurface) + sizeof(CellGcmTexture));
}'
for order in alone after before; do
    case $order in
        alone)  printf '#include <cell/gcm/gcm_struct.h>\n%s\n' "$use" > "$work/t.c" ;;
        after)  printf '#include <cell/gcm.h>\n#include <cell/gcm/gcm_struct.h>\n%s\n' "$use" > "$work/t.c" ;;
        before) printf '#include <cell/gcm/gcm_struct.h>\n#include <cell/gcm.h>\n%s\n' "$use" > "$work/t.c" ;;
    esac
    for lang in c c++; do
        std=-std=gnu11; [ $lang = c++ ] && std=-std=gnu++17
        for abi in "" -mlp64; do
            n=$((n + 1))
            if "$cc" $abi -x $lang $std -O2 -Wall -Wextra -Werror -I"$work/ov" -I"$sdk/ppu/include" \
                    -c "$work/t.c" -o "$work/t.o" > "$work/e.log" 2>&1; then
                echo "gcm-struct-header: ok   $order $lang ${abi:-ilp32}"
            else
                echo "gcm-struct-header: FAIL: $order $lang ${abi:-ilp32}: $(grep -m1 error "$work/e.log")"
                status=1
            fi
        done
    done
done
[ $status -eq 0 ] && echo "gcm-struct-header: PASS ($n compiles)"
exit $status
