#!/usr/bin/env bash
# Calls of libmstream from other threads while a period is planned, on the host: at fixed places of
# the planner and at any place, under the address and the thread sanitizer, with controls that must fail.
set -u
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
CC=${CC:-cc}
work=$(mktemp -d) || exit 1
trap 'rm -rf "$work"' EXIT
name=libmstream-threads-test
lib=$root/sdk/libmstream
command -v "$CC" > /dev/null 2>&1 || { echo "$name: FAIL no host C compiler ($CC)"; exit 1; }
wrap='-Wl,--wrap=__ps3dk_ms_stream_effective,--wrap=__ps3dk_ms_stream_finish,--wrap=__ps3dk_ms_lock'   # where the test holds the planner, and who asks for the lock
parts=(ms_api ms_env_api ms_core_api ms_dsp_api ms_route_api ms_priority_api ms_lock ms_core ms_dsp ms_mix ms_fx_plan ms_render ms_fft ms_adpcm host)
flags() { echo "-std=gnu11 -g -O1 -Wall -Wextra -Werror -fno-sanitize-recover=all -fsanitize=$1 -pthread"; }
one() {   # one SOURCE_DIR PART OUTPUT SANITIZER
    local src=$1/$2.c; [ "$2" = host ] && src=$root/tests/sdk/libmstream-threads-host.c
    # shellcheck disable=SC2046
    "$CC" $(flags "$4") -Wno-unused -I"$1" -I"$root/tests/sdk/libmstream-host-include" -idirafter "$root/sdk/include" -c "$src" -o "$3"
}
# shellcheck disable=SC2046
link() { local out=$1 san=$2; shift 2; "$CC" $(flags "$san") "$@" $wrap -lm -o "$out"; }
hang=15    # seconds: only a control that must hang is judged by this one
stop=300   # and this one ends a run that hangs by mistake; reaching it is a failure of its own
for san in address,undefined thread; do
    d=$work/${san%%,*}; mkdir "$d"
    for p in "${parts[@]}"; do one "$lib" "$p" "$d/$p.o" "$san" || { echo "$name: FAIL build"; exit 1; }; done
    link "$d/test" "$san" "$d"/*.o || { echo "$name: FAIL link"; exit 1; }
    for mode in between places batches starts pages close both free open; do
        echo "$name: ${san%%,*}, $mode"
        timeout $stop "$d/test" $mode > "$d/log" 2>&1; rc=$?; grep -a 'PASS\|FAIL' "$d/log"
        [ $rc -ne 124 ] || { echo "$name: FAIL host test (${san%%,*}, $mode) stopped after $stop seconds"; exit 1; }
        [ $rc -eq 0 ] || { echo "$name: FAIL host test (${san%%,*}, $mode, exit $rc)"; head -30 "$d/log"; exit 1; }
    done
done
# deliberate breaks: MODE@FILE@sed script@what must fail (a part of the message)
status=0; n=0
controls=(
    'places@ms_api.c@/^void cellMSStreamClose/,/^}/s/MS_LOCKED();//@Close while a stopped stream ends'
    'places@ms_api.c@/^void cellMSStreamPlay/,/^}/s/MS_LOCKED();//@Play while a stopped stream ends'
    'places@ms_core_api.c@/^void cellMSCoreSetPause/,/^}/s/MS_LOCKED();//@pause during a period'
    'both@ms_api.c@/^int cellMSStreamOpen/,/^}/s/MS_LOCKED();//@no Close and no Open is lost'
    'open@ms_api.c@/^int cellMSStreamOpen/,/^}/s/MS_LOCKED();//@four numbers'
    'free@ms_api.c@/^void cellMSStreamSetFirstRead(/,/^}/s/MS_LOCKED();//@data race'
    'places@ms_mix.c@s/^\t\tms_unlock();   .*//;s/^\t\tms_lock();$//@held over the work of the SPU'
    'places@ms_core.c@/^int ms_events_deliver/,/^}/s/^\t\tms_event e;/\t\tMS_LOCKED(); ms_event e;/@HANG'
    'batches@ms_mix.c@s/const float \*e = (const float \*)(const void \*)(sys->bus_bands.*/const float *e = sys->bus_eq_bands[b];/@null pointer'
    'batches@ms_mix.c@s/ms_planned != NOT_STARTED ? &span.st : st;/st;/@between two batches: cellMSCoreSetVolume64(0'
    'batches@ms_mix.c@s/^\tspan.st.eq_bands = span.bands;$//@heap-use-after-free'
    'batches@ms_mix.c@s/if (sys->now.paused)/if (sys->paused)/@between two batches: cellMSSystemSetPause'
    'batches@ms_mix.c@s/const int same_env = .*/const int same_env = 1;/@between two batches: (void)cellMSEnvSetup'
    'batches@ms_mix.c@s/if (as->fade_out || !st->paused) st->fade_out = 0;/st->fade_out = 0;/@between two batches: cellMSCoreSetPause(0'
    'starts@ms_core.c@s/^\tst->since |= MS_SINCE_PLAY;$//@batches: Play, PCM under an envelope'
    'starts@ms_mix.c@s/^\t\t\tif (!same_data) continue; .*/\t\t\tcontinue;/@batches: Play, VAG'
    'starts@ms_mix.c@s/const ms_stream \*const in = same_data ? as : st;/const ms_stream *const in = st;/@batches: Play, PCM'
    'starts@ms_mix.c@s/^\t\t\tms_stream_restart(st);$//@batches: Play, PCM with initialOffset'
    'starts@ms_mix.c@s/^\t\t\tms_stream_keep(st);$//@batches: Play, PCM'
    'starts@ms_mix.c@s/^\t\t\t\tif (ms_stream_queued(st)) (void)ms_stream_consume/\t\t\t\tif (0) (void)ms_stream_consume/@batches: Play, PCM whose buffer runs out'
    'starts@ms_mix.c@s/whole, ms_stream_queued(st));/whole, 0);/@batches: Play, VAG whose buffer runs out'
    'starts@ms_mix.c@s/st->adpcm_at = in->adpcm_at; st->frac = /st->frac = /;s/if (blocks) { blocks->stream = s; blocks->state = st->adpcm_state; /if (0) { /@batches: Play, VAG'
    'batches@ms_mix.c@s/same_data = again .*/same_data = again;/@heap-use-after-free'
    'starts@ms_mix.c@s/same_data = again .*/same_data = again \&\& as->buf[0] == st->buf[0] \&\& as->buf[1] == st->buf[1] \&\& as->size[0] == st->size[0];/@at the same address'
    'starts@ms_mix.c@s/^\tst->since = 0;$//@does not move on'
    'starts@ms_mix.c@s/blocks\[c + 1\] = MS_ADPCM_SAMPLES;/{ blocks[c] = 0x40; blocks[c + 1] = MS_ADPCM_SAMPLES; }/@silent groups'
    'pages@ms_dsp_api.c@s/MS_LOCKED_WHEN_FREE(&ms_sys.fx_busy);/MS_LOCKED();/@ResetPage while'
    'pages@ms_mix.c@s/sys->fx_busy = sys->fx_ready;/sys->fx_busy = sys->fx_ready \&\& n;/@ResetPage while'
    'pages@ms_mix.c@s/^\t\tsys->fx_busy = 0;$//@HANG'
    'places@ms_mix.c@s/^\tms_lock();$//;s/^\t\tms_lock();$//;s/ms_unlock();//@the planner holds the lock'
)
for c in "${controls[@]}"; do
    n=$((n + 1)); IFS=@ read -r mode file edit want <<< "$c"
    san=address,undefined; [ "$want" = 'data race' ] && san=thread   # whether it reads freed memory is luck, the race is not
    d=$work/c$n; mkdir "$d"; cp "$lib"/*.[ch] "$d/"; sed -i "$edit" "$d/$file"
    if cmp -s "$d/$file" "$lib/$file"; then echo "$name: FAIL control $n changed nothing"; status=1; continue; fi
    part=${file%.c}
    # shellcheck disable=SC2046
    if ! { one "$d" "$part" "$d/$part.o" $san &&
           link "$d/test" $san $(printf "$work/${san%%,*}/%s.o\n" "${parts[@]}" | grep -v "/$part\.o$") "$d/$part.o"; } 2> "$d/err"; then echo "$name: FAIL control $n did not build: $(grep -m1 error "$d/err")"; status=1; continue; fi
    limit=$stop; [ "$want" = HANG ] && limit=$hang
    timeout $limit "$d/test" "$mode" > "$d/log" 2>&1; rc=$?
    if [ "$want" != HANG ] && [ "$rc" -eq 124 ]; then echo "$name: FAIL control $n stopped after $limit seconds, it should end by itself ($want)"; status=1; continue; fi
    if [ "$want" = HANG ]; then [ "$rc" -eq 124 ]; else [ "$rc" -ne 0 ] && grep -a 'FAIL\|ERROR\|WARNING\|runtime error\|the lock is' "$d/log" | grep -qF "$want"; fi
    if [ $? -eq 0 ]; then echo "$name: ok control $n caught ($want)"
    else echo "$name: FAIL control $n not caught as expected ($want, exit $rc): $(grep -a FAIL "$d/log" | head -3 | tr '\n' ';')"; status=1; fi
done
[ "$status" -eq 0 ] && echo "$name: PASS (${#controls[@]} controls)" || echo "$name: FAIL"
exit "$status"
