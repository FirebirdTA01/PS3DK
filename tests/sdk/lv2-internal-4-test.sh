#!/usr/bin/env bash
# Batch 4 internal LV2 syscalls (see lv2-internal-4-test.c):
#   1. Host judge unit test (lv2_internal_4_judge.h).
#   2. PPU compile matrix: gnu99, c11, c++17 in ILP32 and LP64 (-mlp64)
#      under -O2 -Wall -Wextra -Werror.
#   3. Disassembly check: all 34 wrappers load their documented syscall number
#      into r11 before `sc` in both ABIs (600-619, 622-623, 621, 699).
#   4. Mutant self-checks across <sys/storage.h>, <sys/gamepad_ycon.h>, and
#      <sys/bdemu.h>.
#
# usage: lv2-internal-4-test.sh [--ps3dev DIR] [--include DIR] [--host-cc CC]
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
            "$root/tests/sdk/lv2-internal-4-judge-host.c" -o "$work/judge" 2>&1) \
            && "$work/judge"; then
        echo "lv2-internal-4: ok   host judge test ($hostcc)"
    else
        echo "lv2-internal-4: FAIL host judge test ($hostcc)"
        printf '%s\n' "$out" | sed 's/^/    /' | head -12
        status=1
    fi
else
    echo "lv2-internal-4: SKIP host judge test (no cc/gcc/clang in PATH)"
fi

if [ -z "$ps3dev" ]; then
    echo "lv2-internal-4: SKIP PPU checks (set PS3DEV or --ps3dev)"
    [ $status -eq 0 ] && echo "PASS: lv2-internal-4-test (host only)"
    exit $status
fi

cc="$ps3dev/ppu/bin/powerpc64-ps3-elf-gcc"
{ [ -x "$cc" ] || [ -x "$cc.exe" ]; } || {
    echo "lv2-internal-4: FAIL: no PPU compiler under $ps3dev"
    exit 1
}
src="$root/tests/sdk/lv2-internal-4-test.c"

# 2. Compile matrix across standards and both PPU ABIs.
for lang in c c++; do
    stds="-std=gnu99 -std=c11"
    [ "$lang" = c++ ] && stds="-std=c++17"
    for std in $stds; do
        for abi in "" -mlp64; do
            label="$lang $std ${abi:-ilp32}"
            if out=$("$cc" -x "$lang" "$std" $abi -O2 -Wall -Wextra -Werror \
                    -I"$inc" -c "$src" -o "$work/p.o" 2>&1); then
                echo "lv2-internal-4: ok   compile $label"
            else
                echo "lv2-internal-4: FAIL compile $label"
                printf '%s\n' "$out" | grep -E "error|warning" | sed 's/^/    /' | head -12
                status=1
            fi
        done
    done
done

# 3. Disassembly check for all 34 wrappers in both ABIs.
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
        call_storage_open:600 \
        call_storage_close:601 \
        call_storage_read:602 \
        call_storage_write:603 \
        call_storage_send_device_command:604 \
        call_storage_async_configure:605 \
        call_storage_async_read:606 \
        call_storage_async_write:607 \
        call_storage_async_cancel:608 \
        call_storage_get_device_info:609 \
        call_storage_get_device_config:610 \
        call_storage_report_devices:611 \
        call_storage_configure_medium_event:612 \
        call_storage_set_medium_polling_interval:613 \
        call_storage_create_region:614 \
        call_storage_delete_region:615 \
        call_storage_execute_device_command:616 \
        call_storage_get_region_acl:617 \
        call_storage_set_region_acl:618 \
        call_storage_async_send_device_command:619 \
        call_storage_get_region_offset:622 \
        call_storage_set_emulated_speed:623 \
        call_ycon_if:621 \
        call_ycon_initialize:621 \
        call_ycon_finalize:621 \
        call_ycon_has_input_ownership:621 \
        call_ycon_enumerate_device:621 \
        call_ycon_get_device_info:621 \
        call_ycon_read_raw_report:621 \
        call_ycon_write_raw_report:621 \
        call_ycon_get_feature:621 \
        call_ycon_set_feature:621 \
        call_ycon_is_gem:621 \
        call_bdemu_send_command:699
    do
        fn="${pair%%:*}"
        want="${pair##*:}"
        got=$(r11_of "$obj" "$fn")
        if [ "$got" != "$want" ]; then
            echo "lv2-internal-4: FAIL $abi_label $fn r11=$got (want $want)"
            bad=1
        fi
    done
    if [ $bad -eq 0 ]; then
        echo "lv2-internal-4: ok   syscall numbers $abi_label (34 wrappers: 600-619/622-623, 621x11, 699)"
    else
        status=1
    fi
}

for abi in "" -mlp64; do
    abi_label="${abi:-ilp32}"
    if "$cc" -x c -std=c11 -O2 $abi -I"$inc" -c "$src" -o "$work/n.o" 2>"$work/n.txt"; then
        check_syscalls "$work/n.o" "$abi_label"
    else
        echo "lv2-internal-4: FAIL syscall-number build $abi_label"
        status=1
    fi
done

# 4. Mutant self-checks across all three new headers.
mkdir -p "$work/ov1/sys" "$work/ov2/sys" "$work/ov3/sys"

# 4a. Mutate <sys/storage.h> (SYS_STORAGE_SET_EMULATED_SPEED: 623 -> 624).
sed 's/^#define SYS_STORAGE_SET_EMULATED_SPEED[[:space:]]*623$/#define SYS_STORAGE_SET_EMULATED_SPEED 624/' \
    "$inc/sys/storage.h" > "$work/ov1/sys/storage.h"
if cmp -s "$inc/sys/storage.h" "$work/ov1/sys/storage.h"; then
    echo "lv2-internal-4: FAIL self-check could not mutate sys/storage.h"
    status=1
elif "$cc" -x c -std=c11 -O2 -I"$work/ov1" -I"$inc" -c "$src" -o "$work/bad1.o" 2>/dev/null; then
    echo "lv2-internal-4: FAIL self-check: mutated SYS_STORAGE_SET_EMULATED_SPEED passed asserts"
    status=1
else
    sed 's/SYS_STORAGE_SET_EMULATED_SPEED == 623/SYS_STORAGE_SET_EMULATED_SPEED == 624/' "$src" > "$work/noassert1.c"
    if "$cc" -x c -std=c11 -O2 -I"$work/ov1" -I"$inc" -c "$work/noassert1.c" -o "$work/bad1.o" 2>/dev/null \
            && [ "$(r11_of "$work/bad1.o" call_storage_set_emulated_speed)" = 624 ]; then
        echo "lv2-internal-4: ok   self-check: wrong storage syscall number caught (assert + disassembly)"
    else
        echo "lv2-internal-4: FAIL self-check: mutated sys/storage.h not observed"
        status=1
    fi
fi

# 4b. Mutate <sys/gamepad_ycon.h> (SYS_GAMEPAD_YCON_IF: 621 -> 620).
sed 's/^#define SYS_GAMEPAD_YCON_IF[[:space:]]*621$/#define SYS_GAMEPAD_YCON_IF 620/' \
    "$inc/sys/gamepad_ycon.h" > "$work/ov2/sys/gamepad_ycon.h"
if cmp -s "$inc/sys/gamepad_ycon.h" "$work/ov2/sys/gamepad_ycon.h"; then
    echo "lv2-internal-4: FAIL self-check could not mutate sys/gamepad_ycon.h"
    status=1
elif "$cc" -x c -std=c11 -O2 -I"$work/ov2" -I"$inc" -c "$src" -o "$work/bad2.o" 2>/dev/null; then
    echo "lv2-internal-4: FAIL self-check: mutated SYS_GAMEPAD_YCON_IF passed asserts"
    status=1
else
    sed 's/SYS_GAMEPAD_YCON_IF == 621/SYS_GAMEPAD_YCON_IF == 620/' "$src" > "$work/noassert2.c"
    if "$cc" -x c -std=c11 -O2 -I"$work/ov2" -I"$inc" -c "$work/noassert2.c" -o "$work/bad2.o" 2>/dev/null \
            && [ "$(r11_of "$work/bad2.o" call_ycon_is_gem)" = 620 ]; then
        echo "lv2-internal-4: ok   self-check: wrong gamepad_ycon syscall number caught (assert + disassembly)"
    else
        echo "lv2-internal-4: FAIL self-check: mutated sys/gamepad_ycon.h not observed"
        status=1
    fi
fi

# 4c. Mutate <sys/bdemu.h> (SYS_BDEMU_SEND_COMMAND: 699 -> 700).
sed 's/^#define SYS_BDEMU_SEND_COMMAND[[:space:]]*699$/#define SYS_BDEMU_SEND_COMMAND 700/' \
    "$inc/sys/bdemu.h" > "$work/ov3/sys/bdemu.h"
if cmp -s "$inc/sys/bdemu.h" "$work/ov3/sys/bdemu.h"; then
    echo "lv2-internal-4: FAIL self-check could not mutate sys/bdemu.h"
    status=1
elif "$cc" -x c -std=c11 -O2 -I"$work/ov3" -I"$inc" -c "$src" -o "$work/bad3.o" 2>/dev/null; then
    echo "lv2-internal-4: FAIL self-check: mutated SYS_BDEMU_SEND_COMMAND passed asserts"
    status=1
else
    sed 's/SYS_BDEMU_SEND_COMMAND == 699/SYS_BDEMU_SEND_COMMAND == 700/' "$src" > "$work/noassert3.c"
    if "$cc" -x c -std=c11 -O2 -I"$work/ov3" -I"$inc" -c "$work/noassert3.c" -o "$work/bad3.o" 2>/dev/null \
            && [ "$(r11_of "$work/bad3.o" call_bdemu_send_command)" = 700 ]; then
        echo "lv2-internal-4: ok   self-check: wrong bdemu syscall number caught (assert + disassembly)"
    else
        echo "lv2-internal-4: FAIL self-check: mutated sys/bdemu.h not observed"
        status=1
    fi
fi

[ $status -eq 0 ] && echo "PASS: lv2-internal-4-test"
exit $status
