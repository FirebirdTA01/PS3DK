#!/usr/bin/env bash
# The audio port binding of libmstream on the host: accepted rings, the order of the
# block pairs and the wait for a pair that is playing, with controls that must fail.
set -u
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
CC=${CC:-cc}
work=$(mktemp -d) || exit 1
trap 'rm -rf "$work"' EXIT
name=libmstream-port-test
lib=$root/sdk/libmstream
mkdir -p "$work/inc/cell" "$work/inc/sys"
cat > "$work/inc/cell/audio.h" <<'H'
#pragma once
#include <stdint.h>
#define CELL_AUDIO_PORT_8CH 8
#define CELL_AUDIO_BLOCK_SAMPLES 256
typedef struct CellAudioPortParam { uint64_t nChannel, nBlock, attr; float level; } CellAudioPortParam;
typedef struct CellAudioPortConfig { uintptr_t readIndexAddr; uint32_t status; uint64_t nChannel, nBlock; uint32_t portSize; uintptr_t portAddr; } CellAudioPortConfig;
H
cat > "$work/inc/sys/timer.h" <<'H'
int host_usleep(unsigned us);
#define sys_timer_usleep host_usleep
H
echo "static inline void sys_ppu_thread_yield(void) { }" > "$work/inc/sys/ppu_thread.h"
cp "$root/tests/sdk/libmstream-host-include/cell/spurs.h" "$work/inc/cell/"
cp "$root/tests/sdk/libmstream-host-include/sys/synchronization.h" "$work/inc/sys/"
build() { "$CC" -std=gnu11 -O1 -Wall -Wextra -Werror -ffunction-sections -Wl,--gc-sections -I"$work/inc" -I"$lib" -idirafter "$root/sdk/include" "$1" "$lib/ms_lock.c" "$root/tests/sdk/libmstream-port-host.c" -lm -o "$2"; }
status=0
build "$lib/ms_port.c" "$work/good" || { echo "$name: FAIL build"; exit 1; }
timeout 20 "$work/good" || { echo "$name: FAIL host test"; status=1; }
controls=(
    's/ || portConfig->nBlock < 4//'
    's/ || portConfig->nBlock % 2//'
    's/ || portConfig->nBlock > UINT32_MAX//'
    's/!portConfig->readIndexAddr || //'
    's/const ms_port_state p = ms_port;/ms_port.next_block = (uint32_t)((*ms_port.read_index + 1u) % ms_port.blocks); const ms_port_state p = ms_port;/'
    's/(p.next_block + 2u) % p.blocks/p.next_block + 2u/'
    's/\& ~1u) == p.next_block/\& ~1u) == p.next_block + 99u/'
    's/^\tif (!p.bound) return;$//'
)
n=0
for c in "${controls[@]}"; do
    n=$((n + 1)); sed "$c" "$lib/ms_port.c" > "$work/c$n.c"
    if cmp -s "$work/c$n.c" "$lib/ms_port.c"; then echo "$name: FAIL control $n changed nothing"; status=1; continue; fi
    if ! build "$work/c$n.c" "$work/c$n" 2> "$work/err"; then echo "$name: FAIL control $n did not build: $(head -c 300 "$work/err")"; status=1; continue; fi
    timeout 20 "$work/c$n" > "$work/log" 2>&1; rc=$?
    if [ "$rc" -eq 1 ]; then echo "$name: ok control $n caught ($(grep -c '^FAIL' "$work/log") failing checks)"
    else echo "$name: FAIL control $n not caught (exit $rc)"; status=1; fi
done
[ "$status" -eq 0 ] && echo "$name: PASS (${#controls[@]} controls)" || echo "$name: FAIL"
exit "$status"
