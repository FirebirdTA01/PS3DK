#!/usr/bin/env bash
# <sys/deci3.h> and <sys/fsw.h> (see sys-deci3-fsw-test.c):
#   1. Host judge unit test (deci3_fsw_judge.h) with the host C compiler.
#   2. PPU compile matrix: gnu99, c11, c++17 in both ILP32 and LP64 (-mlp64)
#      under -O2 -Wall -Wextra -Werror.
#   3. Disassembly check: every wrapper loads its documented LV2 syscall number
#      into r11 before `sc` in both ABIs (880-884 for DECI3, 633-634 for FSW).
#   4. Mutant self-checks: planted wrong syscall numbers in both headers must
#      be caught by the compile-time asserts and observed in disassembly.
#
# usage: sys-deci3-fsw-test.sh [--ps3dev DIR] [--include DIR] [--host-cc CC]
set -u
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
ps3dev="${PS3DEV:-}"
inc="$root/sdk/include"
hostcc="${HOST_CC:-}"
while [ $# -gt 0 ]; do
    case "$1" in
        --ps3dev) ps3dev="$2"; shift 2 ;;
        --include) inc="$2"; shift 2 ;;
        --host-cc) hostcc="$2"; shift 2 ;;
        *) echo "usage: $0 [--ps3dev DIR] [--include DIR] [--host-cc CC]" >&2; exit 2 ;;
    esac
done

work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
status=0

# 1. Host judge test (runs even without PS3DEV when a host C compiler exists).
if [ -z "$hostcc" ]; then
    for cand in cc gcc clang; do
        if command -v "$cand" >/dev/null 2>&1; then
            hostcc="$cand"
            break
        fi
    done
fi

if [ -n "$hostcc" ]; then
    if out=$("$hostcc" -std=c11 -O2 -Wall -Wextra -Werror \
            "$root/tests/sdk/sys-deci3-fsw-judge-host.c" -o "$work/judge" 2>&1) \
            && "$work/judge"; then
        echo "sys-deci3-fsw: ok   host judge test ($hostcc)"
    else
        echo "sys-deci3-fsw: FAIL host judge test ($hostcc)"
        printf '%s\n' "$out" | sed 's/^/    /' | head -12
        status=1
    fi
else
    echo "sys-deci3-fsw: SKIP host judge test (no cc/gcc/clang in PATH)"
fi

if [ -z "$ps3dev" ]; then
    echo "sys-deci3-fsw: SKIP PPU checks (set PS3DEV or --ps3dev)"
    [ $status -eq 0 ] && echo "PASS: sys-deci3-fsw-test (host only)"
    exit $status
fi

cc="$ps3dev/ppu/bin/powerpc64-ps3-elf-gcc"
{ [ -x "$cc" ] || [ -x "$cc.exe" ]; } || {
    echo "sys-deci3-fsw: FAIL: no PPU compiler under $ps3dev"
    exit 1
}
src="$root/tests/sdk/sys-deci3-fsw-test.c"

# 2. Compile matrix across standards and both PPU ABIs.
for lang in c c++; do
    stds="-std=gnu99 -std=c11"
    [ "$lang" = c++ ] && stds="-std=c++17"
    for std in $stds; do
        for abi in "" -mlp64; do
            label="$lang $std ${abi:-ilp32}"
            if out=$("$cc" -x "$lang" "$std" $abi -O2 -Wall -Wextra -Werror \
                    -I"$inc" -c "$src" -o "$work/p.o" 2>&1); then
                echo "sys-deci3-fsw: ok   compile $label"
            else
                echo "sys-deci3-fsw: FAIL compile $label"
                printf '%s\n' "$out" | grep -E "error|warning" | sed 's/^/    /' | head -12
                status=1
            fi
        done
    done
done

# 3. Disassembly check for all 7 syscall numbers in both ABIs.
objdump="$ps3dev/ppu/bin/powerpc64-ps3-elf-objdump"
r11_of() {
    "$objdump" -d "$1" | awk -v fn="$2" '$0 ~ "[<.]" fn ">:" { on = 1; next }
        on && /^$/ { exit } on && /li[[:space:]]+r?11,/ { sub(/.*,/, ""); gsub(/[[:space:]]/, ""); print; exit }'
}

check_syscalls() {
    obj="$1"
    abi_label="$2"
    bad=0
    for pair in \
        call_deci3_open:880 \
        call_deci3_create_event_path:881 \
        call_deci3_close:882 \
        call_deci3_send:883 \
        call_deci3_receive:884 \
        call_fsw_connect:633 \
        call_fsw_disconnect:634
    do
        fn="${pair%%:*}"
        want="${pair##*:}"
        got=$(r11_of "$obj" "$fn")
        if [ "$got" != "$want" ]; then
            echo "sys-deci3-fsw: FAIL $abi_label $fn r11=$got (want $want)"
            bad=1
        fi
    done
    if [ $bad -eq 0 ]; then
        echo "sys-deci3-fsw: ok   syscall numbers $abi_label (880-884, 633-634)"
    else
        status=1
    fi
}

for abi in "" -mlp64; do
    abi_label="${abi:-ilp32}"
    if "$cc" -x c -std=c11 -O2 $abi -I"$inc" -c "$src" -o "$work/n.o" 2>"$work/n.txt"; then
        check_syscalls "$work/n.o" "$abi_label"
    else
        echo "sys-deci3-fsw: FAIL syscall-number build $abi_label"
        status=1
    fi
done

# 4. Mutant self-checks for both <sys/deci3.h> and <sys/fsw.h>.
mkdir -p "$work/ov1/sys" "$work/ov2/sys"

# 4a. Plant wrong SYS_DECI3_RECEIVE (884 -> 885).
sed 's/^#define SYS_DECI3_RECEIVE[[:space:]]*884$/#define SYS_DECI3_RECEIVE 885/' \
    "$inc/sys/deci3.h" > "$work/ov1/sys/deci3.h"
if cmp -s "$inc/sys/deci3.h" "$work/ov1/sys/deci3.h"; then
    echo "sys-deci3-fsw: FAIL self-check could not mutate sys/deci3.h"
    status=1
elif "$cc" -x c -std=c11 -O2 -I"$work/ov1" -I"$inc" -c "$src" -o "$work/bad1.o" 2>/dev/null; then
    echo "sys-deci3-fsw: FAIL self-check: mutated SYS_DECI3_RECEIVE passed asserts"
    status=1
else
    sed 's/SYS_DECI3_RECEIVE == 884/SYS_DECI3_RECEIVE == 885/' "$src" > "$work/noassert1.c"
    if "$cc" -x c -std=c11 -O2 -I"$work/ov1" -I"$inc" -c "$work/noassert1.c" -o "$work/bad1.o" 2>/dev/null \
            && [ "$(r11_of "$work/bad1.o" call_deci3_receive)" = 885 ]; then
        echo "sys-deci3-fsw: ok   self-check: wrong DECI3 syscall number caught (assert + disassembly)"
    else
        echo "sys-deci3-fsw: FAIL self-check: mutated DECI3 syscall number not observed"
        status=1
    fi
fi

# 4b. Plant wrong SYS_FSW_DISCONNECT_EVENT (634 -> 635).
sed 's/^#define SYS_FSW_DISCONNECT_EVENT[[:space:]]*634$/#define SYS_FSW_DISCONNECT_EVENT 635/' \
    "$inc/sys/fsw.h" > "$work/ov2/sys/fsw.h"
if cmp -s "$inc/sys/fsw.h" "$work/ov2/sys/fsw.h"; then
    echo "sys-deci3-fsw: FAIL self-check could not mutate sys/fsw.h"
    status=1
elif "$cc" -x c -std=c11 -O2 -I"$work/ov2" -I"$inc" -c "$src" -o "$work/bad2.o" 2>/dev/null; then
    echo "sys-deci3-fsw: FAIL self-check: mutated SYS_FSW_DISCONNECT_EVENT passed asserts"
    status=1
else
    sed 's/SYS_FSW_DISCONNECT_EVENT == 634/SYS_FSW_DISCONNECT_EVENT == 635/' "$src" > "$work/noassert2.c"
    if "$cc" -x c -std=c11 -O2 -I"$work/ov2" -I"$inc" -c "$work/noassert2.c" -o "$work/bad2.o" 2>/dev/null \
            && [ "$(r11_of "$work/bad2.o" call_fsw_disconnect)" = 635 ]; then
        echo "sys-deci3-fsw: ok   self-check: wrong FSW syscall number caught (assert + disassembly)"
    else
        echo "sys-deci3-fsw: FAIL self-check: mutated FSW syscall number not observed"
        status=1
    fi
fi

[ $status -eq 0 ] && echo "PASS: sys-deci3-fsw-test"
exit $status
