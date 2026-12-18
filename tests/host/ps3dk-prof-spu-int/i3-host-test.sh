#!/usr/bin/env bash
# The SPU writer's own checks on the host (i3_host_test.c): attach validation, the atomic
# status table, descriptor indices and the refusal of enabled events, with controls that
# each break one rule of the event refusal and must fail.
set -u
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd -P)
CC=${CC:-cc}
work=$(mktemp -d) || exit 1
trap 'rm -rf "$work"' EXIT
name=i3-host-test
src=$root/sdk/libps3dkprof/src/spu
build() {   # build SOURCE_DIR OUTPUT [FLAGS]: 32-bit style section bounds need a low address, hence -no-pie
    "$CC" -std=gnu11 -O1 -g -Wall -Wextra -no-pie -fno-pie -DPS3DK_PROF=1 -DPS3DK_PROF_SPU_HOST_TEST -DPSP_PORT_HOSTRAW ${3:-} \
        -I"$1" "$root/tests/host/ps3dk-prof-spu-int/i3_host_test.c" "$1/prof_spu_writer.c" "$1/psp_spu.c" -o "$2"
}
status=0
build "$src" "$work/good" 2> "$work/err" || { head -20 "$work/err"; echo "$name: FAIL build"; exit 1; }
"$work/good" all > "$work/log" 2>&1 || { grep FAIL "$work/log" | head; echo "$name: FAIL"; status=1; }
tail -1 "$work/log"
controls=(
    'psp_spu.c s/ & ~s->allowed_events//'
    'psp_spu.c s/? PSP_EV_LLR_LOST : 0/? -1 : 0/'
    'psp_spu.c s/options \& PSP_INIT_SPURS_JOB ? PSP_EV_LLR_LOST : 0/PSP_EV_LLR_LOST/'
    'prof_spu_writer.c s/(int)flags);/(int)(flags \& PS3DK_PROF_SPU_OWN_DEC));/'
    'prof_spu_writer.c s/ || (flags \& ~(PS3DK_PROF_SPU_OWN_DEC | PS3DK_PROF_SPU_SPURS_JOB))//'
)
n=0
for c in "${controls[@]}"; do
    n=$((n + 1)); read -r file edit <<< "$c"
    d=$work/c$n; mkdir "$d"; cp "$src"/*.[ch] "$d/"; sed -i "$edit" "$d/$file"
    if cmp -s "$d/$file" "$src/$file"; then echo "$name: FAIL control $n changed nothing"; status=1; continue; fi
    if ! build "$d" "$work/b$n" 2> "$work/err"; then echo "$name: FAIL control $n did not build: $(head -c 300 "$work/err")"; status=1; continue; fi
    "$work/b$n" all > "$work/log" 2>&1; rc=$?
    if [ "$rc" -eq 1 ]; then echo "$name: ok control $n caught ($(grep -c 'I3H FAIL' "$work/log") failing checks)"
    else echo "$name: FAIL control $n not caught (exit $rc)"; status=1; fi
done
[ "$status" -eq 0 ] && echo "$name: PASS (${#controls[@]} controls)" || echo "$name: FAIL"
exit "$status"
