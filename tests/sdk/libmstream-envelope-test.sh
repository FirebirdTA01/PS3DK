#!/usr/bin/env bash
# cellMSEnvSetup, KEYOFF and the bypass on a stream that is playing, in libmstream on the host: against the
# platform's samples and the rule that explains them, for PCM, VAG and equalised streams and between two batches
# of a period, through the renderer and the SPU worker; with controls that must fail.
set -u
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
CC=${CC:-cc}
work=$(mktemp -d) || exit 1
trap 'rm -rf "$work"' EXIT
name=libmstream-envelope-test
lib=$root/sdk/libmstream
fake=$root/tests/sdk/libmstream-worker
command -v "$CC" > /dev/null 2>&1 || { echo "$name: FAIL no host C compiler ($CC)"; exit 1; }
# "undefined" does not look for a floating-point division by zero
flags=(-std=gnu11 -g -O1 -Wall -Wextra -Werror -fsanitize=address,undefined,float-divide-by-zero -fno-sanitize-recover=all)
parts=(ms_api ms_env_api ms_core_api ms_route_api ms_lock ms_core ms_dsp ms_mix ms_fx_plan ms_fx_render ms_render ms_fft ms_adpcm worker plain effects host)
one() {   # one SOURCE_DIR PART OUTPUT FLAGS...: one object
    local dir=$1 part=$2 out=$3 src=$1/$2.c; shift 3
    case $part in
        host) src=$root/tests/sdk/libmstream-envelope-host.c ;;
        ms_fft) set -- "$@" -DMS_FX_WORKER ;;   # has the effects' transforms as well then
        worker) src=$fake/worker.c ;;
        plain) src=$dir/spu/ms_worker.c; set -- "$@" -Dmain=ms_plain_worker ;;
        effects) src=$dir/spu/ms_worker.c; set -- "$@" -Dmain=ms_effects_worker -DMS_FX_WORKER ;;
    esac
    "$CC" "${flags[@]}" "$@" -I"$dir" -I"$fake" -I"$root/tests/sdk/libmstream-host-include" -idirafter "$root/sdk/include" -c "$src" -o "$out"
}
mkdir "$work/good"
for p in "${parts[@]}"; do one "$lib" "$p" "$work/good/$p.o" || { echo "$name: FAIL build"; exit 1; }; done
"$CC" "${flags[@]}" "$work"/good/*.o -lm -pthread -o "$work/test" || { echo "$name: FAIL link"; exit 1; }
stop=300   # seconds: ends a run that hangs by mistake; reaching it is a failure
for who in renderer worker; do
    echo "$name: $who"
    timeout $stop "$work/test" "$who" || { echo "$name: FAIL host test ($who)"; exit 1; }
done
# deliberate breaks: FILE@sed script@what must fail (a part of the message)
status=0; n=0
controls=(
    'ms_mix.c@s/const int turned = as->dry_known.*/const int turned = 0;/@a level: 0Y3N '
    'ms_mix.c@s/const int turned = as->dry_known.*/const int turned = 1;/@two voices only where'
    'ms_mix.c@s/old ? old->gain : st->env_next, /gain, /@a level: 0Y3N '
    'ms_mix.c@s/changed || turned || what ? MS_FADE_IN/changed || what ? MS_FADE_IN/@a level: 0Y3N '
    'ms_mix.c@s/(changed || turned || old) \&\& any(was)/(changed || old) \&\& any(was)/@a level: 0Y3B6b'
    'ms_mix.c@s/st->env_release_ms ? \(left - .*\) : 0.0f;/\1;/@division by zero'
    'ms_mix.c@s/st->env_release_ms ? \(left - .*\) : 0.0f;/st->env_release_ms ? \1 : left;/@a level: 0Y8K10Z '
    'ms_mix.c@s/memcpy(st->env_next, gain + MS_ENV_BLOCKS,/memcpy(st->env_next, gain,/@a level: 0Y3N '
    'ms_mix.c@s/const int same_env = !(since & MS_SINCE_ENV);/const int same_env = !(since \& MS_SINCE_ENV) \&\& as->releasing == st->releasing;/@between two batches: K'
    'ms_mix.c@s/const int same_env = !(since & MS_SINCE_ENV);/const int same_env = 1;/@between two batches: N'
    'ms_mix.c@s/if (as->releasing == st->releasing) st->release_value/st->release_value/@after a release that Play has ended: K'
    'ms_mix.c@s/memcpy(v->gain, old ? old->gain : st->env_next, sizeof st->env_next);/& v->gain[1] = __builtin_nanf("");/@not a number'
    'ms_mix.c@s/st->releasing = 0; st->env_value = 0.0f; }/st->releasing = 0; }/@a level: 0Y3NS'
    'ms_core.c@s/^\tst->status = closes ? MS_ST_CLOSED : MS_ST_OFF;$/& st->env_value = 0.0f;/@the last value stays'
    'ms_core.c@s/^\tst->status = closes ? MS_ST_CLOSED : MS_ST_OFF;$/& st->env_value = 0.0f;/@a level: 0Y3P6S'
    'ms_env_api.c@s/ms_sys.streams\[streamNo\].status == MS_ST_CLOSED/0/@after AUTOCLOSE'
    'ms_env_api.c@s/was->channels ? 1.0f : 0.0f/1.0f/@never opened'
    'ms_env_api.c@s/was->channels ? 1.0f : 0.0f/0.0f/@closed, and it never had'
    'ms_mix.c@s/(as->stop_pending || let_go) \&\&/as->stop_pending \&\&/@a level: 0Y3K5B '
    'ms_mix.c@s/as->env_bypass \&\& !as->paused;/as->env_bypass;/@a level: 0Y3B5P7K10U'
    'ms_mix.c@s/const int let_go = as->releasing \&\& as->env_bypass/const int let_go = st->releasing \&\& st->env_bypass/@between two batches: KB'
    'ms_env_api.c@s/^\tst->release_value = 1.0f;.*//@a level: 0Y8K10N '
    'ms_env_api.c@s/^\tst->env_time = 0;$//@a level: 0Y12N '
)
for c in "${controls[@]}"; do
    n=$((n + 1)); file=${c%%@*}; want=${c##*@}; edit=${c#*@}; edit=${edit%@*}
    d=$work/c$n; mkdir "$d"; cp "$lib"/*.[ch] "$d/"; sed -i "$edit" "$d/$file"
    if cmp -s "$d/$file" "$lib/$file"; then echo "$name: FAIL control $n changed nothing"; status=1; continue; fi
    part=${file%.c}
    if ! { one "$d" "$part" "$d/$part.o" -Wno-unused &&
           "$CC" "${flags[@]}" $(printf "$work/good/%s.o\n" "${parts[@]}" | grep -v "/$part\.o$") "$d/$part.o" -lm -pthread -o "$d/test"; } 2> "$d/err"; then echo "$name: FAIL control $n did not build: $(grep -m1 error "$d/err")"; status=1; continue; fi
    timeout $stop "$d/test" renderer > "$d/log" 2>&1; rc=$?
    if [ "$rc" -eq 124 ]; then echo "$name: FAIL control $n stopped after $stop seconds"; status=1; continue; fi
    if [ "$rc" -ne 0 ] && grep 'FAIL\|ERROR\|runtime error' "$d/log" | grep -q "$want"; then echo "$name: ok control $n caught ($want)"
    else echo "$name: FAIL control $n not caught as expected ($want, exit $rc): $(grep FAIL "$d/log" | head -3 | tr '\n' ';')"; status=1; fi
done
[ "$status" -eq 0 ] && echo "$name: PASS (${#controls[@]} controls)" || echo "$name: FAIL"
exit "$status"
