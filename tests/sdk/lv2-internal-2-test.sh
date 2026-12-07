#!/usr/bin/env bash
# Batch 2 internal LV2 syscalls (see lv2-internal-2-test.c):
#   1. Host judge unit test (lv2_internal_2_judge.h).
#   2. PPU compile matrix: gnu99, c11, c++17 in ILP32 and LP64 (-mlp64)
#      under -O2 -Wall -Wextra -Werror.
#   3. Disassembly check: all 8 wrappers load their documented syscall number
#      into r11 before `sc` in both ABIs (624-627, 67-69, 77).
#   4. Mutant self-checks across <sys/io_buffer.h> and <sys/trace.h>.
#
# usage: lv2-internal-2-test.sh [--ps3dev DIR] [--include DIR] [--host-cc CC]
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
            "$root/tests/sdk/lv2-internal-2-judge-host.c" -o "$work/judge" 2>&1) \
            && "$work/judge"; then
        echo "lv2-internal-2: ok   host judge test ($hostcc)"
    else
        echo "lv2-internal-2: FAIL host judge test ($hostcc)"
        printf '%s\n' "$out" | sed 's/^/    /' | head -12
        status=1
    fi
else
    echo "lv2-internal-2: SKIP host judge test (no cc/gcc/clang in PATH)"
fi

if [ -z "$ps3dev" ]; then
    echo "lv2-internal-2: SKIP PPU checks (set PS3DEV or --ps3dev)"
    [ $status -eq 0 ] && echo "PASS: lv2-internal-2-test (host only)"
    exit $status
fi

cc="$ps3dev/ppu/bin/powerpc64-ps3-elf-gcc"
{ [ -x "$cc" ] || [ -x "$cc.exe" ]; } || {
    echo "lv2-internal-2: FAIL: no PPU compiler under $ps3dev"
    exit 1
}
src="$root/tests/sdk/lv2-internal-2-test.c"

# 2. Compile matrix across standards and both PPU ABIs.
for lang in c c++; do
    stds="-std=gnu99 -std=c11"
    [ "$lang" = c++ ] && stds="-std=c++17"
    for std in $stds; do
        for abi in "" -mlp64; do
            label="$lang $std ${abi:-ilp32}"
            if out=$("$cc" -x "$lang" "$std" $abi -O2 -Wall -Wextra -Werror \
                    -I"$inc" -c "$src" -o "$work/p.o" 2>&1); then
                echo "lv2-internal-2: ok   compile $label"
            else
                echo "lv2-internal-2: FAIL compile $label"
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
        call_io_buffer_create:624 \
        call_io_buffer_destroy:625 \
        call_io_buffer_allocate:626 \
        call_io_buffer_free:627 \
        call_trace_allocate_buffer:67 \
        call_trace_free_buffer:68 \
        call_trace_create2:69 \
        call_trace_create2_in_cbepm:77
    do
        fn="${pair%%:*}"
        want="${pair##*:}"
        got=$(r11_of "$obj" "$fn")
        if [ "$got" != "$want" ]; then
            echo "lv2-internal-2: FAIL $abi_label $fn r11=$got (want $want)"
            bad=1
        fi
    done
    if [ $bad -eq 0 ]; then
        echo "lv2-internal-2: ok   syscall numbers $abi_label (624-627, 67-69, 77)"
    else
        status=1
    fi
}

for abi in "" -mlp64; do
    abi_label="${abi:-ilp32}"
    if "$cc" -x c -std=c11 -O2 $abi -I"$inc" -c "$src" -o "$work/n.o" 2>"$work/n.txt"; then
        check_syscalls "$work/n.o" "$abi_label"
    else
        echo "lv2-internal-2: FAIL syscall-number build $abi_label"
        status=1
    fi
done

# 4. Mutant self-checks for both <sys/io_buffer.h> and <sys/trace.h>.
mkdir -p "$work/ov1/sys" "$work/ov2/sys" "$work/ov3/sys"

# 4a. Mutate <sys/io_buffer.h> (SYS_IO_BUFFER_FREE: 627 -> 628).
sed 's/^#define SYS_IO_BUFFER_FREE[[:space:]]*627$/#define SYS_IO_BUFFER_FREE 628/' \
    "$inc/sys/io_buffer.h" > "$work/ov1/sys/io_buffer.h"
if cmp -s "$inc/sys/io_buffer.h" "$work/ov1/sys/io_buffer.h"; then
    echo "lv2-internal-2: FAIL self-check could not mutate sys/io_buffer.h"
    status=1
elif "$cc" -x c -std=c11 -O2 -I"$work/ov1" -I"$inc" -c "$src" -o "$work/bad1.o" 2>/dev/null; then
    echo "lv2-internal-2: FAIL self-check: mutated SYS_IO_BUFFER_FREE passed asserts"
    status=1
else
    sed 's/SYS_IO_BUFFER_FREE == 627/SYS_IO_BUFFER_FREE == 628/' "$src" > "$work/noassert1.c"
    if "$cc" -x c -std=c11 -O2 -I"$work/ov1" -I"$inc" -c "$work/noassert1.c" -o "$work/bad1.o" 2>/dev/null \
            && [ "$(r11_of "$work/bad1.o" call_io_buffer_free)" = 628 ]; then
        echo "lv2-internal-2: ok   self-check: wrong io_buffer syscall number caught (assert + disassembly)"
    else
        echo "lv2-internal-2: FAIL self-check: mutated sys/io_buffer.h not observed"
        status=1
    fi
fi

# 4b. Mutate <sys/trace.h> (SYS_TRACE_CREATE2_IN_CBEPM: 77 -> 78).
sed 's/^#define SYS_TRACE_CREATE2_IN_CBEPM[[:space:]]*77$/#define SYS_TRACE_CREATE2_IN_CBEPM 78/' \
    "$inc/sys/trace.h" > "$work/ov2/sys/trace.h"
if cmp -s "$inc/sys/trace.h" "$work/ov2/sys/trace.h"; then
    echo "lv2-internal-2: FAIL self-check could not mutate sys/trace.h"
    status=1
elif "$cc" -x c -std=c11 -O2 -I"$work/ov2" -I"$inc" -c "$src" -o "$work/bad2.o" 2>/dev/null; then
    echo "lv2-internal-2: FAIL self-check: mutated SYS_TRACE_CREATE2_IN_CBEPM passed asserts"
    status=1
else
    sed 's/SYS_TRACE_CREATE2_IN_CBEPM == 77/SYS_TRACE_CREATE2_IN_CBEPM == 78/' "$src" > "$work/noassert2.c"
    if "$cc" -x c -std=c11 -O2 -I"$work/ov2" -I"$inc" -c "$work/noassert2.c" -o "$work/bad2.o" 2>/dev/null \
            && [ "$(r11_of "$work/bad2.o" call_trace_create2_in_cbepm)" = 78 ]; then
        echo "lv2-internal-2: ok   self-check: wrong trace syscall number caught (assert + disassembly)"
    else
        echo "lv2-internal-2: FAIL self-check: mutated sys/trace.h not observed"
        status=1
    fi
fi

# 4c. Mutate <sys/io_buffer.h> (sys_io_buffer_create arg 4: uint32_t unk -> uint64_t unk).
sed 's/uint32_t unk,/uint64_t unk,/' \
    "$inc/sys/io_buffer.h" > "$work/ov3/sys/io_buffer.h"
if cmp -s "$inc/sys/io_buffer.h" "$work/ov3/sys/io_buffer.h"; then
    echo "lv2-internal-2: FAIL self-check could not mutate sys_io_buffer_create arg 4"
    status=1
else
    for abi in "" -mlp64; do
        abi_label="${abi:-ilp32}"
        if "$cc" -x c -std=c11 $abi -O2 -Wall -Wextra -Werror \
                -I"$work/ov3" -I"$inc" -c "$src" -o "$work/bad3-$abi_label.o" 2>/dev/null; then
            echo "lv2-internal-2: FAIL self-check: uint64_t arg 4 mutant passed in $abi_label"
            status=1
        else
            echo "lv2-internal-2: ok   self-check: uint64_t arg 4 mutant caught ($abi_label)"
        fi
    done
fi

[ $status -eq 0 ] && echo "PASS: lv2-internal-2-test"
exit $status
