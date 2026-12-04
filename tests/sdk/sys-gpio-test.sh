#!/usr/bin/env bash
# <sys/gpio.h> (see sys-gpio-test.c): compile with the PPU compiler at -O2 as
# gnu99, c11 and c++17, ILP32 and LP64, under -Wall -Wextra -Werror; the
# value asserts run in every mode, and the wrappers' code must load 630
# (set) and 631 (get) into r11 before `sc` in both data models.
# Self-check: a planted wrong syscall number must be observed.
#
# usage: sys-gpio-test.sh [--ps3dev DIR] [--include DIR]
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
    echo "sys-gpio: SKIP (set PS3DEV or --ps3dev)"
    exit 0
fi
cc="$ps3dev/ppu/bin/powerpc64-ps3-elf-gcc"
{ [ -x "$cc" ] || [ -x "$cc.exe" ]; } || { echo "sys-gpio: FAIL: no PPU compiler under $ps3dev"; exit 1; }
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
src="$root/tests/sdk/sys-gpio-test.c"
status=0

for lang in c c++; do
    stds="-std=gnu99 -std=c11"; [ "$lang" = c++ ] && stds="-std=c++17"
    for std in $stds; do
        for abi in "" -mlp64; do
            label="$lang $std ${abi:-ilp32}"
            if out=$("$cc" -x "$lang" "$std" $abi -O2 -Wall -Wextra -Werror \
                    -I"$inc" -c "$src" -o "$work/p.o" 2>&1); then
                echo "sys-gpio: ok   compile $label"
            else
                echo "sys-gpio: FAIL compile $label"
                printf '%s\n' "$out" | grep -E "error" | sed 's/^/    /' | head -8
                status=1
            fi
        done
    done
done

objdump="$ps3dev/ppu/bin/powerpc64-ps3-elf-objdump"
# r11_of <object> <function>: the number <function> loads into r11.
r11_of() {
    "$objdump" -d "$1" | awk -v fn="$2" '$0 ~ "[<.]" fn ">:" { on = 1; next }
        on && /^$/ { exit } on && /li[[:space:]]+r?11,/ { sub(/.*,/, ""); print; exit }'
}
for abi in "" -mlp64; do
    if "$cc" -x c -std=c11 -O2 $abi -I"$inc" -c "$src" -o "$work/n.o" 2>"$work/n.txt"; then
        s=$(r11_of "$work/n.o" call_set); g=$(r11_of "$work/n.o" call_get)
        if [ "$s" = 630 ] && [ "$g" = 631 ]; then
            echo "sys-gpio: ok   syscall numbers ${abi:-ilp32} (set 630, get 631)"
        else
            echo "sys-gpio: FAIL syscall numbers ${abi:-ilp32}: set r11=$s get r11=$g"; status=1
        fi
    else
        echo "sys-gpio: FAIL syscall-number build ${abi:-ilp32}"; status=1
    fi
done

mkdir -p "$work/ov/sys"
sed 's/^#define SYS_GPIO_GET 631$/#define SYS_GPIO_GET 632/' "$inc/sys/gpio.h" > "$work/ov/sys/gpio.h"
if cmp -s "$inc/sys/gpio.h" "$work/ov/sys/gpio.h"; then
    echo "sys-gpio: FAIL self-check could not plant a wrong syscall number"; status=1
elif "$cc" -x c -std=c11 -O2 -I"$work/ov" -I"$inc" -c "$src" -o "$work/bad.o" 2>/dev/null; then
    echo "sys-gpio: FAIL self-check: the planted number passed the value asserts"; status=1
else
    # The value assert must reject it; the disassembly must show it too.
    sed 's/SYS_GPIO_SET == 630 && SYS_GPIO_GET == 631/SYS_GPIO_SET == 630/' "$src" > "$work/noassert.c"
    if "$cc" -x c -std=c11 -O2 -I"$work/ov" -I"$inc" -c "$work/noassert.c" -o "$work/bad.o" 2>/dev/null \
            && [ "$(r11_of "$work/bad.o" call_get)" = 632 ]; then
        echo "sys-gpio: ok   self-check: a wrong syscall number is caught (assert and disassembly)"
    else
        echo "sys-gpio: FAIL self-check: the planted number was not observed"; status=1
    fi
fi

[ $status -eq 0 ] && echo "PASS: sys-gpio-test"
exit $status
