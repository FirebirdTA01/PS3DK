#!/usr/bin/env bash
# <sys/ss_get_open_psid.h> (see sys-open-psid-test.c): compile with the PPU
# compiler at -O2 as gnu99, c11 and c++17, ILP32 and LP64, under -Wall
# -Wextra -Werror; the layout asserts run in every mode, and the wrapper's
# code must load 872 into r11 before `sc` in both data models.
# Self-check: a wrapper with the wrong syscall number must be reported.
#
# usage: sys-open-psid-test.sh [--ps3dev DIR] [--include DIR]
#
# usage: sys-open-psid-test.sh [--ps3dev DIR] [--include DIR]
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
    echo "sys-open-psid: SKIP (set PS3DEV or --ps3dev)"
    exit 0
fi
cc="$ps3dev/ppu/bin/powerpc64-ps3-elf-gcc"
{ [ -x "$cc" ] || [ -x "$cc.exe" ]; } || { echo "sys-open-psid: FAIL: no PPU compiler under $ps3dev"; exit 1; }
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
src="$root/tests/sdk/sys-open-psid-test.c"
status=0

for lang in c c++; do
    stds="-std=gnu99 -std=c11"; [ "$lang" = c++ ] && stds="-std=c++17"
    for std in $stds; do
        for abi in "" -mlp64; do
            label="$lang $std ${abi:-ilp32}"
            if out=$("$cc" -x "$lang" "$std" $abi -O2 -Wall -Wextra -Werror \
                    -I"$inc" -c "$src" -o "$work/p.o" 2>&1); then
                echo "sys-open-psid: ok   compile $label"
            else
                echo "sys-open-psid: FAIL compile $label"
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
        echo "sys-open-psid: FAIL self-check: $label was not caught"; status=1
    elif grep -qF "$expect" "$work/self.txt"; then
        echo "sys-open-psid: ok   self-check: $label is caught"
    else
        echo "sys-open-psid: FAIL self-check $label failed for the wrong reason"
        sed 's/^/    /' "$work/self.txt" | head -5; status=1
    fi
}

objdump="$ps3dev/ppu/bin/powerpc64-ps3-elf-objdump"
# r11_of <object>: the number call_psid loads into r11.
r11_of() {
    "$objdump" -d "$1" | awk '$0 ~ /[<.]call_psid>:/ { on = 1; next }
        on && /^$/ { exit } on && /li[[:space:]]+r?11,/ { sub(/.*,/, ""); print; exit }'
}
for abi in "" -mlp64; do
    if "$cc" -x c -std=c11 -O2 $abi -I"$inc" -c "$src" -o "$work/n.o" 2>"$work/n.txt" \
            && [ "$(r11_of "$work/n.o")" = 872 ]; then
        echo "sys-open-psid: ok   syscall number ${abi:-ilp32}"
    else
        echo "sys-open-psid: FAIL syscall number ${abi:-ilp32}: r11=$(r11_of "$work/n.o" 2>/dev/null)"; status=1
    fi
done

mkdir -p "$work/ov/sys"
sed 's/^#define SYS_SS_GET_OPEN_PSID 872$/#define SYS_SS_GET_OPEN_PSID 871/' \
    "$inc/sys/ss_get_open_psid.h" > "$work/ov/sys/ss_get_open_psid.h"
if cmp -s "$inc/sys/ss_get_open_psid.h" "$work/ov/sys/ss_get_open_psid.h"; then
    echo "sys-open-psid: FAIL self-check could not plant a wrong syscall number"; status=1
elif "$cc" -x c -std=c11 -O2 -I"$work/ov" -I"$inc" -c "$src" -o "$work/bad.o" 2>/dev/null \
        && [ "$(r11_of "$work/bad.o")" = 871 ]; then
    echo "sys-open-psid: ok   self-check: a wrong syscall number is caught"
else
    echo "sys-open-psid: FAIL self-check: the planted number was not observed"; status=1
fi

[ $status -eq 0 ] && echo "PASS: sys-open-psid-test"
exit $status
