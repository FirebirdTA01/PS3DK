#!/usr/bin/env bash
# Batch 1 internal LV2 syscalls (see lv2-internal-1-test.c):
#   1. Host judge unit test (lv2_internal_1_judge.h).
#   2. PPU compile matrix: gnu99, c11, c++17 in ILP32 and LP64 (-mlp64)
#      under -O2 -Wall -Wextra -Werror.
#   3. Disassembly check: all 8 wrappers load their documented syscall number
#      into r11 before `sc` in both ABIs (2, 4, 5, 19, 23, 25, 140, 456).
#   4. Mutant self-checks across <sys/process.h>, <sys/overlay.h>, <sys/event.h>.
#
# usage: lv2-internal-1-test.sh [--ps3dev DIR] [--include DIR] [--host-cc CC]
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

# 1. Host judge unit test.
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
            "$root/tests/sdk/lv2-internal-1-judge-host.c" -o "$work/judge" 2>&1) \
            && "$work/judge"; then
        echo "lv2-internal-1: ok   host judge test ($hostcc)"
    else
        echo "lv2-internal-1: FAIL host judge test ($hostcc)"
        printf '%s\n' "$out" | sed 's/^/    /' | head -12
        status=1
    fi
else
    echo "lv2-internal-1: SKIP host judge test (no cc/gcc/clang in PATH)"
fi

if [ -z "$ps3dev" ]; then
    echo "lv2-internal-1: SKIP PPU checks (set PS3DEV or --ps3dev)"
    [ $status -eq 0 ] && echo "PASS: lv2-internal-1-test (host only)"
    exit $status
fi

cc="$ps3dev/ppu/bin/powerpc64-ps3-elf-gcc"
{ [ -x "$cc" ] || [ -x "$cc.exe" ]; } || {
    echo "lv2-internal-1: FAIL: no PPU compiler under $ps3dev"
    exit 1
}
src="$root/tests/sdk/lv2-internal-1-test.c"

# 2. Compile matrix across standards and both PPU ABIs.
for lang in c c++; do
    stds="-std=gnu99 -std=c11"
    [ "$lang" = c++ ] && stds="-std=c++17"
    for std in $stds; do
        for abi in "" -mlp64; do
            label="$lang $std ${abi:-ilp32}"
            if out=$("$cc" -x "$lang" "$std" $abi -O2 -Wall -Wextra -Werror \
                    -I"$inc" -c "$src" -o "$work/p.o" 2>&1); then
                echo "lv2-internal-1: ok   compile $label"
            else
                echo "lv2-internal-1: FAIL compile $label"
                printf '%s\n' "$out" | grep -E "error|warning" | sed 's/^/    /' | head -12
                status=1
            fi
        done
    done
done

# 3. Disassembly check for all 8 syscall numbers in both ABIs.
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
        call_process_wait_for_child:2 \
        call_process_get_status:4 \
        call_process_detach_child:5 \
        call_process_kill:19 \
        call_process_wait_for_child2:23 \
        call_process_get_sdk_version:25 \
        call_event_port_connect_ipc:140 \
        call_overlay_get_sdk_version:456
    do
        fn="${pair%%:*}"
        want="${pair##*:}"
        got=$(r11_of "$obj" "$fn")
        if [ "$got" != "$want" ]; then
            echo "lv2-internal-1: FAIL $abi_label $fn r11=$got (want $want)"
            bad=1
        fi
    done
    if [ $bad -eq 0 ]; then
        echo "lv2-internal-1: ok   syscall numbers $abi_label (2, 4, 5, 19, 23, 25, 140, 456)"
    else
        status=1
    fi
}

for abi in "" -mlp64; do
    abi_label="${abi:-ilp32}"
    if "$cc" -x c -std=c11 -O2 $abi -I"$inc" -c "$src" -o "$work/n.o" 2>"$work/n.txt"; then
        check_syscalls "$work/n.o" "$abi_label"
    else
        echo "lv2-internal-1: FAIL syscall-number build $abi_label"
        status=1
    fi
done

# 4. Mutant self-checks across all three modified headers.
mkdir -p "$work/ov1/sys" "$work/ov2/sys" "$work/ov3/sys"

# 4a. Mutate <sys/process.h> (sys_process_kill: SYSCALL_PROCESS_KILL -> 20).
sed 's/lv2syscall1(SYSCALL_PROCESS_KILL,/lv2syscall1(20,/' \
    "$inc/sys/process.h" > "$work/ov1/sys/process.h"
if cmp -s "$inc/sys/process.h" "$work/ov1/sys/process.h"; then
    echo "lv2-internal-1: FAIL self-check could not mutate sys/process.h"
    status=1
elif "$cc" -x c -std=c11 -O2 -I"$work/ov1" -I"$inc" -c "$src" -o "$work/bad1.o" 2>/dev/null \
        && [ "$(r11_of "$work/bad1.o" call_process_kill)" = 20 ]; then
    echo "lv2-internal-1: ok   self-check: wrong process syscall number observed in disassembly"
else
    echo "lv2-internal-1: FAIL self-check: mutated sys/process.h not observed"
    status=1
fi

# 4b. Mutate <sys/overlay.h> (SYS_OVERLAY_GET_SDK_VERSION: 456 -> 457).
sed 's/^#define SYS_OVERLAY_GET_SDK_VERSION[[:space:]]*456$/#define SYS_OVERLAY_GET_SDK_VERSION 457/' \
    "$inc/sys/overlay.h" > "$work/ov2/sys/overlay.h"
if cmp -s "$inc/sys/overlay.h" "$work/ov2/sys/overlay.h"; then
    echo "lv2-internal-1: FAIL self-check could not mutate sys/overlay.h"
    status=1
elif "$cc" -x c -std=c11 -O2 -I"$work/ov2" -I"$inc" -c "$src" -o "$work/bad2.o" 2>/dev/null; then
    echo "lv2-internal-1: FAIL self-check: mutated SYS_OVERLAY_GET_SDK_VERSION passed asserts"
    status=1
else
    sed 's/SYS_OVERLAY_GET_SDK_VERSION == 456/SYS_OVERLAY_GET_SDK_VERSION == 457/' "$src" > "$work/noassert2.c"
    if "$cc" -x c -std=c11 -O2 -I"$work/ov2" -I"$inc" -c "$work/noassert2.c" -o "$work/bad2.o" 2>/dev/null \
            && [ "$(r11_of "$work/bad2.o" call_overlay_get_sdk_version)" = 457 ]; then
        echo "lv2-internal-1: ok   self-check: wrong overlay syscall number caught (assert + disassembly)"
    else
        echo "lv2-internal-1: FAIL self-check: mutated sys/overlay.h not observed"
        status=1
    fi
fi

# 4c. Mutate <sys/event.h> (SYS_EVENT_PORT_CONNECT_IPC: 140 -> 141).
sed 's/^#define SYS_EVENT_PORT_CONNECT_IPC[[:space:]]*140$/#define SYS_EVENT_PORT_CONNECT_IPC 141/' \
    "$inc/sys/event.h" > "$work/ov3/sys/event.h"
if cmp -s "$inc/sys/event.h" "$work/ov3/sys/event.h"; then
    echo "lv2-internal-1: FAIL self-check could not mutate sys/event.h"
    status=1
elif "$cc" -x c -std=c11 -O2 -I"$work/ov3" -I"$inc" -c "$src" -o "$work/bad3.o" 2>/dev/null; then
    echo "lv2-internal-1: FAIL self-check: mutated SYS_EVENT_PORT_CONNECT_IPC passed asserts"
    status=1
else
    sed 's/SYS_EVENT_PORT_CONNECT_IPC == 140/SYS_EVENT_PORT_CONNECT_IPC == 141/' "$src" > "$work/noassert3.c"
    if "$cc" -x c -std=c11 -O2 -I"$work/ov3" -I"$inc" -c "$work/noassert3.c" -o "$work/bad3.o" 2>/dev/null \
            && [ "$(r11_of "$work/bad3.o" call_event_port_connect_ipc)" = 141 ]; then
        echo "lv2-internal-1: ok   self-check: wrong event IPC syscall number caught (assert + disassembly)"
    else
        echo "lv2-internal-1: FAIL self-check: mutated sys/event.h not observed"
        status=1
    fi
fi

[ $status -eq 0 ] && echo "PASS: lv2-internal-1-test"
exit $status
