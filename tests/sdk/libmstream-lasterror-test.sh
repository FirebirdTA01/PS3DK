#!/usr/bin/env bash
# The last error of libmstream: every call that succeeds clears it (measured), with three exceptions.
# Runs tests/sdk/libmstream-lasterror-host.c against the library, checks that the test and the
# library name the same calls, and runs two controls that must fail for exactly the changed calls.
set -u
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
lib="$root/sdk/libmstream"
name=libmstream-lasterror-test
CC="${CC:-cc}"
command -v "$CC" > /dev/null 2>&1 || { echo "$name: no host C compiler: skipped"; exit 0; }
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
status=0
fail() { echo "$name: FAIL $*"; status=1; }

mkdir -p "$work/include/sys" "$work/include/cell"
cat > "$work/include/cell/audio.h" << 'H'
#ifndef HOST_AUDIO_H
#define HOST_AUDIO_H
#include <stdint.h>
#define CELL_AUDIO_BLOCK_SAMPLES 256
#define CELL_AUDIO_PORT_8CH 8
typedef struct CellAudioPortParam { uint64_t nChannel, nBlock, attr; float level; } CellAudioPortParam;
typedef struct CellAudioPortConfig { uintptr_t readIndexAddr; uint32_t status; uint64_t nChannel, nBlock; uint32_t portSize; uintptr_t portAddr; } CellAudioPortConfig;
#endif
H
echo 'static inline int sys_timer_usleep(unsigned long us) { (void)us; return 0; }' > "$work/include/sys/timer.h"
echo 'static inline void sys_ppu_thread_yield(void) { }' > "$work/include/sys/ppu_thread.h"

sources=(ms_api ms_core_api ms_core ms_dsp ms_dsp_api ms_env_api ms_eq_api ms_fft ms_fx_plan ms_fxlib_api ms_mix ms_adpcm ms_port ms_ppu_dev
         ms_priority_api ms_render ms_route_api)
build() { # <library directory> <output>
    local files=() f
    for f in "${sources[@]}"; do files+=("$1/$f.c"); done
    "$CC" -std=gnu11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined \
        -DMS_PPU_DEV_BACKEND -I"$1" -I"$work/include" -I"$root/tests/sdk/libmstream-host-include" -idirafter "$root/sdk/include" \
        "${files[@]}" "$root/tests/sdk/libmstream-lasterror-host.c" -lm -o "$2"
}
build "$lib" "$work/good" || { echo "$name: FAIL build"; exit 1; }
timeout 20 "$work/good" || { echo "$name: FAIL host test"; exit 1; }

python3 -I - "$lib" "$root/tests/sdk/libmstream-lasterror-host.c" "$work" << 'PY' || status=1
import re, sys
from pathlib import Path
lib, test, work = Path(sys.argv[1]), Path(sys.argv[2]).read_text(encoding='utf-8'), Path(sys.argv[3])
CLEAR = 'ms_set_error(0);'
define = re.compile(r'^[A-Za-z_][^\n;={}]*\b(cellMS[A-Za-z0-9]+)\s*\([^;{}]*\)\s*\{', re.M)
keeps = {'cellMSCoreGetVolume1', 'cellMSStreamSetPriorityBankMaxLimit', 'cellMSFXEQInit'}
other = {'cellMSSystemGetLastError'}
# the calls with more than one version: this test links ms_ppu_dev.c, the console library the others
versions = {'ms_sched_spu.c': {'cellMSSystemSignalSPU', 'cellMSSystemClose'},
            'ms_sched_thread.c': {'cellMSSystemInitSPUThread'}, 'ms_sched_spurs.c': {'cellMSSystemInitSPURS'}}
versions['ms_ppu_dev.c'] = set().union(*versions.values())
bad, clears = [], set()
(work / 'none').mkdir()
(work / 'all').mkdir()
for path in sorted(lib.glob('*.[ch]')):
    text = path.read_text(encoding='utf-8')
    none = every = text
    found = {m[1] for m in define.finditer(text)}
    if path.name in versions and found != versions[path.name]:
        bad.append(f'{path.name} defines {sorted(found)}, not {sorted(versions[path.name])}')
    for m in define.finditer(text):
        call = m[1]
        if path.name == 'ms_sulpha_api.c' or call in other:   # the recorder calls are not measured
            continue
        first = text[m.end():].lstrip().startswith(CLEAR)
        if first == (call in keeps):
            bad.append(f'{path.name}: {call} must {"not clear" if first else "start by clearing"} the last error')
        if first:
            clears.add(call)
    none = text.replace(CLEAR, '')
    every = define.sub(lambda m: m[0] + (' ' + CLEAR if m[1] in keeps else ''), text)
    (work / 'none' / path.name).write_text(none, encoding='utf-8')
    (work / 'all' / path.name).write_text(every, encoding='utf-8')
tested = {kind: set(re.findall(r'^\t' + kind + r'\((cellMS\w+),', test, re.M)) for kind in 'TKN'}
if tested['T'] | tested['N'] != clears:
    bad.append('not the same calls in the test and the library: ' + ' '.join(sorted((tested['T'] | tested['N']) ^ clears)))
header = re.sub(r'/\*.*?\*/', '', (lib.parent / 'include/cell/mstream.h').read_text(encoding='utf-8'), flags=re.S)
public = {c for c in re.findall(r'\b(cellMS\w+)\s*\(', header) if not c.startswith('cellMSSulpha')}
if public != clears | keeps | other:
    bad.append('not the same calls in the header and the library: ' + ' '.join(sorted(public ^ (clears | keeps | other))))
if tested['K'] != keeps:
    bad.append('the calls that keep the error are not the tested ones')
# the two start-up calls set up the whole system record, so the error goes with it in any case
start = {'cellMSSystemInitSPUThread', 'cellMSSystemInitSPURS'}
(work / 'none.want').write_text(''.join(sorted(f'KEPT {c}\n' for c in tested['T'] - start)))
(work / 'all.want').write_text(''.join(sorted(f'CHANGED {c}\n' for c in keeps)))
for line in bad:
    print('libmstream-lasterror-test: FAIL', line)
print(f'libmstream-lasterror-test: {len(clears)} calls clear, {len(keeps)} keep')
sys.exit(bool(bad))
PY

for c in none all; do
    if ! build "$work/$c" "$work/$c.bin" 2> "$work/$c.log"; then fail "control $c does not build"; head -5 "$work/$c.log"; continue; fi
    timeout 20 "$work/$c.bin" > "$work/$c.run" 2>&1; rc=$?
    grep -E '^(KEPT|CHANGED) ' "$work/$c.run" | cut -d' ' -f1,2 | LC_ALL=C sort -u > "$work/$c.got"
    LC_ALL=C sort -o "$work/$c.want" "$work/$c.want"
    if [ $rc -ne 1 ]; then fail "control $c: exit $rc"
    elif ! cmp -s "$work/$c.got" "$work/$c.want"; then fail "control $c names other calls:"; diff "$work/$c.got" "$work/$c.want" | head -12
    else echo "$name: ok control $c caught for $(wc -l < "$work/$c.got") calls"; fi
done
[ $status -eq 0 ] && echo "$name: PASS"
exit $status
