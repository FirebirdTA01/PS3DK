#!/usr/bin/env bash
# Play and SetFirstRead on a stream that is playing, in libmstream on the host: the new sound against
# the measured rules for PCM and VAG, the crossing from the old one, and the pool of the old sounds,
# through the renderer, the SPU worker and the SPU worker with effects; with controls that must fail.
set -u
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
CC=${CC:-cc}
work=$(mktemp -d) || exit 1
trap 'rm -rf "$work"' EXIT
name=libmstream-play-test
lib=$root/sdk/libmstream
fake=$root/tests/sdk/libmstream-worker
command -v "$CC" > /dev/null 2>&1 || { echo "$name: FAIL no host C compiler ($CC)"; exit 1; }
flags=(-std=gnu11 -g -O1 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all)
wrap='-Wl,--wrap=__ps3dk_ms_stream_effective,--wrap=__ps3dk_ms_old_at'   # where the test holds the planner
parts=(ms_api ms_env_api ms_core_api ms_core ms_dsp ms_mix ms_fx_plan ms_fx_render ms_render ms_fft ms_adpcm worker plain effects host)
one() {   # one SOURCE_DIR PART OUTPUT FLAGS...: one object
    local dir=$1 part=$2 out=$3 src=$1/$2.c; shift 3
    case $part in
        host) src=$root/tests/sdk/libmstream-play-host.c ;;
        ms_fft) set -- "$@" -DMS_FX_WORKER ;;   # has the effects' transforms as well then
        worker) src=$fake/worker.c ;;
        plain) src=$dir/spu/ms_worker.c; set -- "$@" -Dmain=ms_plain_worker ;;
        effects) src=$dir/spu/ms_worker.c; set -- "$@" -Dmain=ms_effects_worker -DMS_FX_WORKER ;;
    esac
    "$CC" "${flags[@]}" "$@" -I"$dir" -I"$fake" -I"$root/tests/sdk/libmstream-host-include" -idirafter "$root/sdk/include" -c "$src" -o "$out"
}
mkdir "$work/good"
for p in "${parts[@]}"; do one "$lib" "$p" "$work/good/$p.o" || { echo "$name: FAIL build"; exit 1; }; done
"$CC" "${flags[@]}" "$work"/good/*.o $wrap -lm -pthread -o "$work/test" || { echo "$name: FAIL link"; exit 1; }
for who in renderer worker effects; do
    echo "$name: $who"
    timeout 60 "$work/test" "$who" || { echo "$name: FAIL host test ($who)"; exit 1; }
done
# deliberate breaks: FILE@sed script@what must fail (a part of the message)
status=0; n=0
controls=(
    'ms_core.c@s/if (st->buf\[0\]) st->offset = 0;//@PCM big: Play in the first buffer'
    'ms_core.c@s/if (st->buf\[0\]) st->offset = 0;/st->offset = 0; ms_adpcm_reset(st);/@VAG: Play in the first buffer'
    'ms_core.c@s/if (st->buf\[0\]) st->offset = 0;/st->offset = 0; st->adpcm_at = 0;/@VAG: Play in the first buffer'
    'ms_api.c@s/if (st->offset > bytes) st->offset = bytes;/st->offset = 0;/@SetFirstRead goes on at its place'
    'ms_api.c@s/if (st->offset > bytes) st->offset = bytes;/if (st->offset > bytes) st->offset = 0;/@a shorter buffer is over at once'
    'ms_api.c@s/^\tms_stream_keep(st);//@Play in the first buffer'
    'ms_api.c@s/^\t\tms_stream_keep(st);//@SetFirstRead goes on at its place'
    'ms_mix.c@s/__ATOMIC_RELEASE, __ATOMIC_RELAXED)) ms_old_give(what);/__ATOMIC_RELEASE, __ATOMIC_RELAXED)) return;/@eight threads'
    'ms_mix.c@s/^\tms_old_give(p->what);//@a full pool'
    'ms_core.c@s/^\tms_old_give(__atomic_exchange_n.*//@a thousand times'
    'ms_core.c@s/^\t__atomic_store_n(&old_taken, 0, .*//@a new system'
    'ms_core.c@s/n > MS_OLD_CHUNKS) return 0/n > 99u) return 1u/@too long\|AddressSanitizer\|runtime error'
    'ms_core.c@s/if (taken & run << at) { at++; continue; }//@HANG'
    'ms_mix.c@s/changed || what ? MS_FADE_IN/changed ? MS_FADE_IN/@Play in the first buffer'
    'ms_mix.c@s/^\t\t\t\t\tmemcpy(r->hist, st->adpcm_hist, sizeof r->hist);//@VAG: Play under way'
    'ms_mix.c@s/st->old.calls != p->calls ||/0 ||/@a call while the period is planned'
    'ms_mix.c@s/(old || !what)/1/@a full pool and another volume'
    'ms_mix.c@s/v->step = old->step;//@a change of pitch'
    'ms_mix.c@s/__atomic_exchange_n(&st->old.what, 0, __ATOMIC_ACQ_REL);/__atomic_load_n(\&st->old.what, __ATOMIC_ACQUIRE);/;s/^\tms_old_give(p->what);/\tif (p->what \&\& __atomic_compare_exchange_n(\&st->old.what, \&p->what, 0, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) ms_old_give(p->what);/@a call while the period is planned'
    'ms_mix.c@s/__atomic_exchange_n(&st->old.what, 0, __ATOMIC_ACQ_REL);/__atomic_load_n(\&st->old.what, __ATOMIC_ACQUIRE);/;s/^\tms_old_give(p->what);/\tif (p->what \&\& __atomic_compare_exchange_n(\&st->old.what, \&p->what, 0, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) ms_old_give(p->what);/@after the planner looked\|ERROR'
    'ms_mix.c@s/if (ms_old_planned.stream != s) old_begin/if (ms_planned == NOT_STARTED) old_begin/@comes in the next one'
    'ms_mix.c@s/if (sys->paused) { old_end(sys, 1);/if (sys->paused) {/@the system is paused between'
    'ms_mix.c@s/^\t\t\told_end(sys, 1); ms_planned = NOT_STARTED;$//@a batch fails between'
    'ms_core.c@s/^\tms_old_planned.stream = -1; ms_old_planned.what = 0;.*//@a new system between'
    'ms_mix.c@s/ms_old_planned.state != st->adpcm_state/0/@opened again\|Close, Open and Play\|used again'
    'ms_mix.c@s/return there > st->adpcm_at ? there - st->adpcm_at : 0;/return there - st->adpcm_at;/@nothing is left of a new buffer'
    'ms_core.c@s/^\tst->paused = 0; st->fade_out = 0; st->status &= ~MS_ST_PAUSE;$//@Play ends a pause'
    'ms_core.c@s/^\tst->paused = 0; st->fade_out = 0; st->status &= ~MS_ST_PAUSE;$/\tst->paused = 0; st->fade_out = 0;/@Play ends a pause'
    'ms_core.c@/^int ms_stream_play/,/^}/s/^\tst->stop_pending = 0;$//@Play cancels a Stop'
    'ms_core.c@s/^\t\tst->offset = 0; st->adpcm_at = 0; st->frac = 0; .*/\t\tst->frac = 0;/@Play after a finished Stop'
    'ms_core.c@s/^\t\tst->offset = 0; st->adpcm_at = 0; st->frac = 0; .*/\t\tst->offset = 0; st->adpcm_at = 0;/@carried out in a pause sounds like the first one'
    'ms_core.c@s/^\t\tif (st->input_type != MS_IN_ADPCM) { st->frac = 0; .*//@Play while it plays sounds like the first one'
    'ms_core.c@s/st->late = st->initial_offset != 0;/st->late = 0;/@exactly so many samples late'
    'ms_core.c@s/if (st->late) { st->adpcm_at = 0; st->frac = 0; }/if (st->late) st->frac = 0;/@VAG, 1 channels: Play while it plays waits again'
    'ms_core.c@s/if (st->late) { st->adpcm_at = 0; st->frac = 0; }/if (st->late) st->adpcm_at = 0;/@VAG, 1 channels: Play while it plays waits again, 44100 Hz'
    'ms_mix.c@s/^\t\tst->late = 0;$//@and only once'
    'ms_mix.c@s/(lead << 16) - wait \* step/0/@exactly so many samples late'
    'ms_mix.c@s/(uint32_t)(end >> 16) - lead;/(uint32_t)(end >> 16);/@the place counts what has played'
    'ms_mix.c@s/if (wait) memset(staging + at, 0, (lead + 1u) \* fb);/if (0) ;/@PCM, 1 channels: Play while it plays waits again'
    'ms_mix.c@s/keep = silent + keep;/keep = keep;/@VAG, 1 channels: exactly so many'
    'ms_mix.c@s/st->initial_offset >= (int32_t)frames/0/@outside a period\|ERROR'
    'ms_mix.c@s/st->initial_offset < 0 ||/0 ||/@outside a period\|ERROR'
    'ms_core_api.c@s/st->release_value = 1.0f;/st->release_value = st->env_value;/@KEYOFF in the middle of the rise'
    'ms_mix.c@s/e \*= left;/e = left;/@right after Play: the envelope goes on'
    'ms_env_api.c@s/^\tst->release_value = 1.0f;.*//@EnvSetup during it'
    'ms_mix.c@s/^\t\tif (pause_fade \&\& !stopping) continue;/\t\tst->release_value = release_after; if (pause_fade \&\& !stopping) continue;/@a pause holds the release'
    'ms_core.c@s/st->env_time = 0; st->releasing = 0;/st->releasing = 0;/@Play without a release: the same'
    'ms_core.c@s/st->env_time = 0; st->releasing = 0;/st->env_time = 0;/@Play during it: the same without EnvSetup'
    'ms_mix.c@s/^\t\t\t\tmemcpy(v->gain, old->gain, sizeof old->gain);$//@the sound of that period, as measured'
    'ms_mix.c@s/memcpy(st->env_next, gain + MS_ENV_BLOCKS,/memcpy(st->env_next, gain,/@the sound of that period, as measured'
)
for c in "${controls[@]}"; do
    n=$((n + 1)); file=${c%%@*}; want=${c##*@}; edit=${c#*@}; edit=${edit%@*}
    d=$work/c$n; mkdir "$d"; cp "$lib"/*.[ch] "$d/"; sed -i "$edit" "$d/$file"
    if cmp -s "$d/$file" "$lib/$file"; then echo "$name: FAIL control $n changed nothing"; status=1; continue; fi
    part=${file%.c}
    if ! { one "$d" "$part" "$d/$part.o" -Wno-unused &&
           "$CC" "${flags[@]}" $(printf "$work/good/%s.o\n" "${parts[@]}" | grep -v "/$part\.o$") "$d/$part.o" $wrap -lm -pthread -o "$d/test"; } 2> "$d/err"; then echo "$name: FAIL control $n did not build: $(grep -m1 error "$d/err")"; status=1; continue; fi
    timeout 15 "$d/test" > "$d/log" 2>&1; rc=$?
    if [ "$want" = HANG ]; then [ "$rc" -ne 0 ]; else [ "$rc" -ne 0 ] && grep 'FAIL\|ERROR\|runtime error' "$d/log" | grep -q "$want"; fi
    if [ $? -eq 0 ]; then echo "$name: ok control $n caught ($want)"
    else echo "$name: FAIL control $n not caught as expected ($want, exit $rc): $(grep FAIL "$d/log" | head -3 | tr '\n' ';')"; status=1; fi
done
[ "$status" -eq 0 ] && echo "$name: PASS (${#controls[@]} controls)" || echo "$name: FAIL"
exit "$status"
