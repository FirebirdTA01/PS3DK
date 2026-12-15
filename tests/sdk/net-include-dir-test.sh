#!/usr/bin/env bash
# <net/...> wrappers and the include/net directory (see
# net-include-dir-test.c): with and without -I<include>/net, <errno.h>,
# <netdb.h> and <poll.h> declare what they should, as C and C++, ILP32 and
# LP64, under -Wall -Wextra -Werror.
#
# Include-path order: <errno.h> and <net/errno.h> (in both source orders)
# also declare errno, EINTR and NET_EINTR when the C library's include
# directory comes before the SDK's (-isystem LIBC -isystem INC -isystem
# INC/net) and when the SDK directories are added with -idirafter.
#
# usage: net-include-dir-test.sh [--ps3dev DIR] [--include DIR]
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
    echo "net-include-dir: SKIP (set PS3DEV or --ps3dev)"
    exit 0
fi
cc="$ps3dev/ppu/bin/powerpc64-ps3-elf-gcc"
{ [ -x "$cc" ] || [ -x "$cc.exe" ]; } || { echo "net-include-dir: FAIL: no PPU compiler under $ps3dev"; exit 1; }
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
src="$root/tests/sdk/net-include-dir-test.c"
status=0

for lang in c c++; do
    for abi in "" -mlp64; do
        for netdir in no yes; do
            extra=(); [ "$netdir" = yes ] && extra=(-I"$inc/net")
            label="$lang ${abi:-ilp32} include/net=$netdir"
            if out=$("$cc" -x "$lang" $abi -Wall -Wextra -Werror ${extra[@]+"${extra[@]}"} \
                    -isystem "$inc" -c "$src" -o "$work/n.o" 2>&1); then
                echo "net-include-dir: ok   $label"
            else
                echo "net-include-dir: FAIL $label"
                printf '%s\n' "$out" | grep -E "error" | sed 's/^/    /' | head -8
                status=1
            fi
        done
    done
done

libc="$ps3dev/ppu/powerpc64-ps3-elf/include"
[ -f "$libc/errno.h" ] || { echo "net-include-dir: FAIL: no C library headers at $libc"; exit 1; }
printf '#include <errno.h>\n#include <net/errno.h>\nint f(void) { return errno + EINTR + NET_EINTR; }\n' > "$work/errno-first.c"
printf '#include <net/errno.h>\n#include <errno.h>\nint f(void) { return errno + EINTR + NET_EINTR; }\n' > "$work/net-first.c"
for lang in c c++; do
    for abi in "" -mlp64; do
        for order in errno-first net-first; do
            for paths in libc-first idirafter; do
                if [ "$paths" = libc-first ]; then
                    pathargs=(-isystem "$libc" -isystem "$inc" -isystem "$inc/net")
                else
                    pathargs=(-idirafter "$inc" -idirafter "$inc/net")
                fi
                label="$lang ${abi:-ilp32} $order $paths"
                if out=$("$cc" -x "$lang" $abi -Wall -Wextra -Werror "${pathargs[@]}" \
                        -c "$work/$order.c" -o "$work/o.o" 2>&1); then
                    echo "net-include-dir: ok   $label"
                else
                    echo "net-include-dir: FAIL $label"
                    printf '%s\n' "$out" | grep -E "error" | sed 's/^/    /' | head -8
                    status=1
                fi
            done
        done
    done
done

[ $status -eq 0 ] && echo "PASS: net-include-dir-test" || echo "FAIL: net-include-dir-test"
exit $status
