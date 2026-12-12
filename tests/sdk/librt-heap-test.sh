#!/usr/bin/env bash
set -euo pipefail
root=$(cd "$(dirname "$0")/../.." && pwd -P)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
source_file=${SBRK_SOURCE:-$root/runtime/lv2/librt/sbrk.c}
cc=${CC:-cc}
failed=0
# run_case NAME REQUEST CAPACITY RESERVE PAGE AVAILABLE FAILURE REASON RESERVE_CALLS ADDR_ERROR MAP_ERROR
#   REQUEST: "default" (no PS3TC_HEAP_SIZE) or the byte limit an app defines;
#   PAGE: 1048576, or 65536 (the app's process parameters ask for 64K pages);
#   AVAILABLE: bytes of memory the mocked system hands out before refusing.
run_case() {
    local name=$1 request=$2 capacity=$3 reserve=$4 page=$5 available=$6 failure=$7 reason=$8 calls=$9 addr_error=${10} map_error=${11}
    local extra=()
    : > "$work/app.c"
    if [[ $request != default ]]; then
        printf '#include <stdint.h>\nconst uint64_t __ps3tc_heap_size = %s;\n' "$request" >> "$work/app.c"
    fi
    if [[ $page == 65536 ]]; then
        printf '#include "heap-host.h"\nconst sys_process_param_t __sys_process_param = { .size = 36, .malloc_pagesize = 0x10000 };\n' >> "$work/app.c"
    fi
    [[ -s $work/app.c ]] && extra+=("$work/app.c")
    "$cc" -std=c11 -O2 -Wall -Wextra -Werror -Wno-unused-function \
        -I"$root/tests/sdk/heap-fixture" -I"$root/sdk/include" \
        "-DSBRK_SOURCE=\"$source_file\"" -DEXPECT_CAPACITY="$capacity" \
        -DEXPECT_RESERVE="$reserve" -DPAGE="$page" -DAVAILABLE="$available" \
        -DEXPECT_FAILURE="$failure" "-DEXPECT_REASON=\"$reason\"" \
        -DEXPECT_RESERVE_CALLS="$calls" -DADDR_ERROR="$addr_error" -DMAP_ERROR="$map_error" \
        "$root/tests/sdk/librt-heap-test.c" "${extra[@]}" -o "$work/test"
    if "$work/test"; then echo "heap case $name: PASS"; else failed=1; echo "heap case $name: FAIL"; fi
}
MIB=1048576
# grows on demand: no limit, the system runs out first
run_case default default 268435456 268435456 $MIB $((220 * MIB)) 0 - 1 0 0
# PS3TC_HEAP_SIZE is an upper limit; the limit is reached first
run_case limit 134217728 134217728 268435456 $MIB $((256 * MIB)) 0 - 1 0 0
run_case round-up $((9 * MIB + 1)) $((10 * MIB)) 268435456 $MIB $((256 * MIB)) 0 - 1 0 0
run_case limit-over-256MiB $((300 * MIB)) $((300 * MIB)) 536870912 $MIB $((512 * MIB)) 0 - 1 0 0
# the app's process parameters choose 64K pages
run_case page-64k default 268435456 268435456 65536 $((220 * MIB)) 0 - 1 0 0
# a refused mapping frees its memory object
run_case map-failure default 268435456 268435456 $MIB $((220 * MIB)) 0 - 1 0 -2147418110
# startup refusals
run_case zero 0 0 0 $MIB $((256 * MIB)) 1 invalid-size 0 0 0
run_case round-overflow 'UINT64_MAX - 1' 0 0 $MIB $((256 * MIB)) 1 invalid-size 0 0 0
run_case size-out-of-range 'UINT64_C(4294967296)' 0 0 $MIB $((256 * MIB)) 1 size-out-of-range 0 0 0
run_case reservation-failure default 0 0 $MIB $((256 * MIB)) 1 address-reservation 1 -12 0
# Weak detection: with no definition linked, a weak declaration reads null.
cat > "$work/weak.c" <<'SRC'
#include <stdint.h>
#include <stdio.h>
extern uint64_t __ps3tc_heap_capacity(void) __attribute__((weak));
int main(void)
{
    puts(&__ps3tc_heap_capacity ? "present" : "absent");
    return &__ps3tc_heap_capacity != 0;
}
SRC
if "$cc" -std=c11 -O2 -Wall -Wextra -Werror "$work/weak.c" -o "$work/weak" && "$work/weak" > /dev/null; then
    echo "heap capacity weak control: PASS"
else
    failed=1; echo "heap capacity weak control: FAIL"
fi
# Exercise the public macro in both languages, with both sides built with LTO.
cxx=${CXX:-c++}
ar=${AR:-ar}
for language in c c++; do
    compiler=$cc
    standard=c11
    if [[ $language == c++ ]]; then compiler=$cxx; standard=c++17; fi
    printf '#include <sys/heap_config.h>\nPS3TC_HEAP_SIZE(UINT64_C(128) * 1024 * 1024);\n' > "$work/config.c"
    for lto in off on; do
        flags=()
        [[ $lto == off ]] || flags+=(-flto)
        "$compiler" -x "$language" -std="$standard" -O2 -Wall -Wextra -Werror \
            "${flags[@]}" -I"$root/sdk/include" -c "$work/config.c" -o "$work/config.o"
        "$ar" rcs "$work/config.a" "$work/config.o"
        "$cc" -std=c11 -O2 -Wall -Wextra -Werror -Wno-unused-function \
            "${flags[@]}" -I"$root/tests/sdk/heap-fixture" -I"$root/sdk/include" \
            "-DSBRK_SOURCE=\"$source_file\"" -DEXPECT_CAPACITY=134217728 \
            -DEXPECT_RESERVE=268435456 -DPAGE=1048576 -DAVAILABLE=268435456 \
            -DEXPECT_FAILURE=0 '-DEXPECT_REASON="-"' -DEXPECT_RESERVE_CALLS=1 \
            -DADDR_ERROR=0 -DMAP_ERROR=0 \
            -c "$root/tests/sdk/librt-heap-test.c" -o "$work/allocator.o"
        for mode in object archive; do
            inputs=("$work/config.o")
            [[ $mode == object ]] || inputs=(-Wl,-u,__ps3tc_heap_config_anchor "$work/config.a")
            "$cc" "${flags[@]}" "$work/allocator.o" "${inputs[@]}" -o "$work/link-test"
            if "$work/link-test"; then
                echo "heap linkage $language LTO=$lto $mode: PASS"
            else
                failed=1
                echo "heap linkage $language LTO=$lto $mode: FAIL"
            fi
        done
        cp "$work/config.o" "$work/duplicate.o"
        if "$cc" "${flags[@]}" "$work/allocator.o" "$work/config.o" \
            "$work/duplicate.o" -o "$work/duplicate" > "$work/duplicate.log" 2>&1; then
            echo "heap duplicate definition unexpectedly linked" >&2
            failed=1
        elif ! grep -Eq 'multiple definition|duplicate symbol' "$work/duplicate.log"; then
            cat "$work/duplicate.log" >&2
            failed=1
        fi
    done
done
exit "$failed"
