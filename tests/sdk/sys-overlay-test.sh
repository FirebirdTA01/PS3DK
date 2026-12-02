#!/usr/bin/env bash
# <sys/overlay.h> (see sys-overlay-test.c): compile with the PPU compiler as
# gnu99, c11 and c++17, ILP32 and LP64, under -O2 -Wall -Wextra -Werror; the
# layout asserts run in every mode, an ordinary caller passing an
# uninitialised count compiles, and each wrapper's code must load its
# syscall number (450..455) into r11 before `sc`.
# Self-checks: a plain pointer member must fail a width assert under -mlp64,
# a wrapper with the wrong syscall number must be reported, and a wrapper
# that reads the output count must fail the ordinary caller's build.
#
# usage: sys-overlay-test.sh [--ps3dev DIR] [--include DIR]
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
    echo "sys-overlay: SKIP (set PS3DEV or --ps3dev)"
    exit 0
fi
cc="$ps3dev/ppu/bin/powerpc64-ps3-elf-gcc"
{ [ -x "$cc" ] || [ -x "$cc.exe" ]; } || { echo "sys-overlay: FAIL: no PPU compiler under $ps3dev"; exit 1; }
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
src="$root/tests/sdk/sys-overlay-test.c"
status=0

for lang in c c++; do
    stds="-std=gnu99 -std=c11"; [ "$lang" = c++ ] && stds="-std=c++17"
    for std in $stds; do
        for abi in "" -mlp64; do
            label="$lang $std ${abi:-ilp32}"
            if out=$("$cc" -x "$lang" "$std" $abi -O2 -Wall -Wextra -Werror \
                    -I"$inc" -c "$src" -o "$work/p.o" 2>&1); then
                echo "sys-overlay: ok   compile $label"
            else
                echo "sys-overlay: FAIL compile $label"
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
        echo "sys-overlay: FAIL self-check: $label was not caught"; status=1
    elif grep -qF "$expect" "$work/self.txt"; then
        echo "sys-overlay: ok   self-check: $label is caught"
    else
        echo "sys-overlay: FAIL self-check $label failed for the wrong reason"
        sed 's/^/    /' "$work/self.txt" | head -5; status=1
    fi
}

objdump="$ps3dev/ppu/bin/powerpc64-ps3-elf-objdump"
# check_numbers <object> <label>: each call_* function sets r11 to its number.
check_numbers() {
    local obj=$1 label=$2 fn want got bad=0
    for pair in call_load:450 call_unload:451 call_list:452 call_info:453 call_load_fd:454 call_info2:455; do
        fn=${pair%%:*}; want=${pair##*:}
        got=$("$objdump" -d "$obj" | awk -v f="[<.]$fn>:" '$0 ~ f { on = 1; next }
             on && /^$/ { exit } on && /li[[:space:]]+r?11,/ { sub(/.*,/, ""); print; exit }')
        if [ "$got" != "$want" ]; then
            echo "sys-overlay: FAIL $label $fn loads r11=${got:-none}, want $want"; bad=1
        fi
    done
    return $bad
}
for abi in "" -mlp64; do
    if "$cc" -x c -std=c11 -O2 $abi -I"$inc" -c "$src" -o "$work/n.o" 2>"$work/n.txt" \
            && check_numbers "$work/n.o" "${abi:-ilp32}"; then
        echo "sys-overlay: ok   syscall numbers ${abi:-ilp32}"
    else
        echo "sys-overlay: FAIL syscall numbers ${abi:-ilp32}"; sed 's/^/    /' "$work/n.txt" | head -5; status=1
    fi
done

mkdir -p "$work/ov/sys" "$work/ov2/sys"
sed '/^typedef struct sys_overlay_module_info2 {/,/^}/ s/sys_overlay_module_name_t \*modulename ATTRIBUTE_PRXPTR;/sys_overlay_module_name_t *modulename;/' \
    "$inc/sys/overlay.h" > "$work/ov/sys/overlay.h"
if cmp -s "$inc/sys/overlay.h" "$work/ov/sys/overlay.h"; then
    echo "sys-overlay: FAIL self-check could not plant a plain pointer"; status=1
else
    selfcheck "a plain pointer member (lp64)" "sys_overlay_module_info2_t.modulename width" \
        -mlp64 -I"$work/ov" -I"$inc"
fi
sed 's/lv2syscall1(SYS_OVERLAY_UNLOAD_MODULE,/lv2syscall1(SYS_OVERLAY_LOAD_MODULE,/' \
    "$inc/sys/overlay.h" > "$work/ov2/sys/overlay.h"
if cmp -s "$inc/sys/overlay.h" "$work/ov2/sys/overlay.h"; then
    echo "sys-overlay: FAIL self-check could not plant a wrong syscall number"; status=1
elif "$cc" -x c -std=c11 -O2 -I"$work/ov2" -I"$inc" -c "$src" -o "$work/bad2.o" 2>/dev/null \
        && ! check_numbers "$work/bad2.o" planted > "$work/bad2.txt" \
        && grep -q "call_unload loads r11=450" "$work/bad2.txt"; then
    echo "sys-overlay: ok   self-check: a wrong syscall number is caught"
else
    echo "sys-overlay: FAIL self-check: a wrong syscall number was not caught"; status=1
fi

# A wrapper that reads the caller's output count before the call: the
# ordinary caller (an uninitialised size_t) must then fail to compile.
mkdir -p "$work/ov3/sys"
sed 's/^    uint32_t n = 0;$/    uint32_t n = num_of_modules ? (uint32_t)*num_of_modules : 0;/' \
    "$inc/sys/overlay.h" > "$work/ov3/sys/overlay.h"
if cmp -s "$inc/sys/overlay.h" "$work/ov3/sys/overlay.h"; then
    echo "sys-overlay: FAIL self-check could not plant a count read"; status=1
else
    for abi in "" -mlp64; do
        selfcheck "a wrapper reading the output count (${abi:-ilp32})" "uninitialized" \
            $abi -O2 -Wall -Wextra -Werror -I"$work/ov3" -I"$inc"
    done
fi

[ $status -eq 0 ] && echo "PASS: sys-overlay-test"
exit $status
