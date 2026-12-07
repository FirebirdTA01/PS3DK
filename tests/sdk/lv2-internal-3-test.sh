#!/usr/bin/env bash
# Batch 3 internal LV2 syscalls (see lv2-internal-3-test.c):
#   1. Host judge unit test (lv2_internal_3_judge.h).
#   2. PPU compile matrix: gnu99, c11, c++17 in ILP32 and LP64 (-mlp64)
#      under -O2 -Wall -Wextra -Werror.
#   3. Disassembly check: all 18 wrappers load their documented syscall number
#      into r11 before `sc` in both ABIs (485, 488-490, 498-499, 666-677).
#   4. Mutant self-checks across <sys/prx.h> and <sys/rsx.h>.
#
# usage: lv2-internal-3-test.sh [--ps3dev DIR] [--include DIR] [--host-cc CC]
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
            "$root/tests/sdk/lv2-internal-3-judge-host.c" -o "$work/judge" 2>&1) \
            && "$work/judge"; then
        echo "lv2-internal-3: ok   host judge test ($hostcc)"
    else
        echo "lv2-internal-3: FAIL host judge test ($hostcc)"
        printf '%s\n' "$out" | sed 's/^/    /' | head -12
        status=1
    fi
else
    echo "lv2-internal-3: SKIP host judge test (no cc/gcc/clang in PATH)"
fi

if [ -z "$ps3dev" ]; then
    echo "lv2-internal-3: SKIP PPU checks (set PS3DEV or --ps3dev)"
    [ $status -eq 0 ] && echo "PASS: lv2-internal-3-test (host only)"
    exit $status
fi

cc="$ps3dev/ppu/bin/powerpc64-ps3-elf-gcc"
{ [ -x "$cc" ] || [ -x "$cc.exe" ]; } || {
    echo "lv2-internal-3: FAIL: no PPU compiler under $ps3dev"
    exit 1
}
src="$root/tests/sdk/lv2-internal-3-test.c"

# 2. Compile matrix across standards and both PPU ABIs.
for lang in c c++; do
    stds="-std=gnu99 -std=c11"
    [ "$lang" = c++ ] && stds="-std=c++17"
    for std in $stds; do
        for abi in "" -mlp64; do
            label="$lang $std ${abi:-ilp32}"
            if out=$("$cc" -x "$lang" "$std" $abi -O2 -Wall -Wextra -Werror \
                    -I"$inc" -c "$src" -o "$work/p.o" 2>&1); then
                echo "lv2-internal-3: ok   compile $label"
            else
                echo "lv2-internal-3: FAIL compile $label"
                printf '%s\n' "$out" | grep -E "error|warning" | sed 's/^/    /' | head -12
                status=1
            fi
        done
    done
done

# 3. Disassembly check for all 18 syscall numbers in both ABIs.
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
        call_prx_query_module:485 \
        call_prx_link_library:488 \
        call_prx_unlink_library:489 \
        call_prx_query_library:490 \
        call_prx_start:498 \
        call_prx_stop:499 \
        call_rsx_device_open:666 \
        call_rsx_device_close:667 \
        call_rsx_memory_allocate:668 \
        call_rsx_memory_free:669 \
        call_rsx_context_allocate:670 \
        call_rsx_context_free:671 \
        call_rsx_context_iomap:672 \
        call_rsx_context_iounmap:673 \
        call_rsx_context_attribute:674 \
        call_rsx_device_map:675 \
        call_rsx_device_unmap:676 \
        call_rsx_attribute:677
    do
        fn="${pair%%:*}"
        want="${pair##*:}"
        got=$(r11_of "$obj" "$fn")
        if [ "$got" != "$want" ]; then
            echo "lv2-internal-3: FAIL $abi_label $fn r11=$got (want $want)"
            bad=1
        fi
    done
    if [ $bad -eq 0 ]; then
        echo "lv2-internal-3: ok   syscall numbers $abi_label (18 calls: 485/488-490/498-499, 666-677)"
    else
        status=1
    fi
}

for abi in "" -mlp64; do
    abi_label="${abi:-ilp32}"
    if "$cc" -x c -std=c11 -O2 $abi -I"$inc" -c "$src" -o "$work/n.o" 2>"$work/n.txt"; then
        check_syscalls "$work/n.o" "$abi_label"
    else
        echo "lv2-internal-3: FAIL syscall-number build $abi_label"
        status=1
    fi
done

# 4. Mutant self-checks across <sys/prx.h> and <sys/rsx.h>.
mkdir -p "$work/ov1/sys" "$work/ov2/sys"

# 4a. Mutate <sys/prx.h> (SYS_PRX_STOP: 499 -> 500).
sed 's/^#define SYS_PRX_STOP[[:space:]]*499$/#define SYS_PRX_STOP 500/' \
    "$inc/sys/prx.h" > "$work/ov1/sys/prx.h"
if cmp -s "$inc/sys/prx.h" "$work/ov1/sys/prx.h"; then
    echo "lv2-internal-3: FAIL self-check could not mutate sys/prx.h"
    status=1
elif "$cc" -x c -std=c11 -O2 -I"$work/ov1" -I"$inc" -c "$src" -o "$work/bad1.o" 2>/dev/null; then
    echo "lv2-internal-3: FAIL self-check: mutated SYS_PRX_STOP passed asserts"
    status=1
else
    sed 's/SYS_PRX_STOP == 499/SYS_PRX_STOP == 500/' "$src" > "$work/noassert1.c"
    if "$cc" -x c -std=c11 -O2 -I"$work/ov1" -I"$inc" -c "$work/noassert1.c" -o "$work/bad1.o" 2>/dev/null \
            && [ "$(r11_of "$work/bad1.o" call_prx_stop)" = 500 ]; then
        echo "lv2-internal-3: ok   self-check: wrong PRX syscall number caught (assert + disassembly)"
    else
        echo "lv2-internal-3: FAIL self-check: mutated sys/prx.h not observed"
        status=1
    fi
fi

# 4b. Mutate <sys/rsx.h> (SYS_RSX_ATTRIBUTE: 677 -> 678).
sed 's/^#define SYS_RSX_ATTRIBUTE[[:space:]]*677$/#define SYS_RSX_ATTRIBUTE 678/' \
    "$inc/sys/rsx.h" > "$work/ov2/sys/rsx.h"
if cmp -s "$inc/sys/rsx.h" "$work/ov2/sys/rsx.h"; then
    echo "lv2-internal-3: FAIL self-check could not mutate sys/rsx.h"
    status=1
elif "$cc" -x c -std=c11 -O2 -I"$work/ov2" -I"$inc" -c "$src" -o "$work/bad2.o" 2>/dev/null; then
    echo "lv2-internal-3: FAIL self-check: mutated SYS_RSX_ATTRIBUTE passed asserts"
    status=1
else
    sed 's/SYS_RSX_ATTRIBUTE == 677/SYS_RSX_ATTRIBUTE == 678/' "$src" > "$work/noassert2.c"
    if "$cc" -x c -std=c11 -O2 -I"$work/ov2" -I"$inc" -c "$work/noassert2.c" -o "$work/bad2.o" 2>/dev/null \
            && [ "$(r11_of "$work/bad2.o" call_rsx_attribute)" = 678 ]; then
        echo "lv2-internal-3: ok   self-check: wrong RSX syscall number caught (assert + disassembly)"
    else
        echo "lv2-internal-3: FAIL self-check: mutated sys/rsx.h not observed"
        status=1
    fi
fi

[ $status -eq 0 ] && echo "PASS: lv2-internal-3-test"
exit $status
