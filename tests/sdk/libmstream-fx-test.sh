#!/usr/bin/env bash
# The libmstream mixer with loaded effects, on the host: planning, the renderer of the SPU worker,
# and random scenes against the mixer without effects; with controls that must fail.
set -u
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
CC=${CC:-cc}
work=$(mktemp -d) || exit 1
trap 'rm -rf "$work"' EXIT
name=libmstream-fx-test
src=$root/sdk/libmstream
build() {   # build SOURCE_DIR OUTPUT FLAGS
    # shellcheck disable=SC2086
    "$CC" -std=gnu11 -Wall -Wextra -Werror $3 -DMS_FX_WORKER -I"$1" -I"$root/tests/sdk/libmstream-host-include" -o "$2" "$root/tests/sdk/libmstream-fx-host.c" \
        "$1/ms_lock.c" "$1/ms_core.c" "$1/ms_dsp.c" "$1/ms_mix.c" "$1/ms_adpcm.c" "$1/ms_render.c" "$1/ms_fft.c" "$1/ms_fx_plan.c" "$root/tests/sdk/libmstream-worker/spoil.c" -lm
}
build "$src" "$work/good" "-O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all" || { echo "$name: FAIL build"; exit 1; }
timeout 120 "$work/good" || { echo "$name: FAIL host test"; exit 1; }
status=0
controls=(
    'ms_mix.c s/memcpy(base->gain, gain, sizeof base->gain);/for (int k = 0; k < 2 * MS_ENV_BLOCKS; k++) base->gain[k] = gain[k % MS_ENV_BLOCKS];/'
    'ms_mix.c s/if (falling) memset(v->gain, 0, sizeof v->gain);//'
    'ms_mix.c s/ \&\& !ms_stream_queued(st) \&\& left <=/ \&\& left <=/'
    'ms_mix.c s/st->fx_tail ? st->fx_tail++ :/st->fx_tail ? 0 :/'
    'ms_mix.c s/ms_fx_failed(sys); ms_fx_end(sys);/ms_fx_failed(sys);/'
    'ms_mix.c s/ms_fx_failed(sys); ms_fx_end(sys);/ms_fx_end(sys);/'
    'ms_core.c s/(!fx \&\& gain\[1\] == 0.0f)/gain[1] == 0.0f/'
    'ms_fx_plan.c s/if (st->fx_on \&\& !st->fx_ran) continue;.*//'
    'ms_fx_render.c s/if (v->raw) { unwindow(a); unwindow(b); }.*//'
    'ms_fx_render.c s/if (way.raw \&\& windowed) { unwindow(x); unwindow(y); }//'
    'ms_fx_render.c s/if (way.raw) { unwindow(a); unwindow(b); }//'
    'ms_fx_render.c s/if (way.raw) unwindow(x);//'
    'ms_mix.c s/const int chain = st->fx_on \&\& !pause_fade/const int chain = st->fx_on \&\& audible \&\& !pause_fade/'
    'ms_mix.c s/ || !ms_fx_room())/)/'
    'ms_mix.c s/const int chain = st->fx_on \&\& !pause_fade/const int chain = st->fx_on \&\& ms_planned == NOT_STARTED \&\& !pause_fade/'
    'ms_mix.c s/if (count >= max_voices || end_at/if (end_at/'
    'ms_core.c s/if (st->fx_on \&\& (st->flags \& MS_STREAM_AUTOCLOSE))/if (0)/'
    'ms_fx_plan.c s/ || (s->flags \& MS_SLOT_BYPASS)) return 0;/) return 0;/'
    'ms_fx_plan.c s/^\t\tif (c->slot\[i\].page >= 0) slots\[i\].flags \&= ~MS_SLOT_START;$//'
    'ms_fx_plan.c s/slots\[n\].flags |= MS_SLOT_START;/(void)slots;/'
    'ms_fx_plan.c s/(sys->now.eq_wet >> b \& 1u)/(sys->bus_eq_wet[b] \&\& sys->bus_eq_bands[b])/'
    'ms_fx_plan.c s/(int)(sys->now.time_buses >> b/(int)(sys->time_buses >> b/'
    'ms_fx_plan.c s/sys->now.time_buses >> (target - 1)/sys->time_buses >> (target - 1)/'
    'ms_fx_plan.h s/sys->now.time_buses/sys->time_buses/'
    'ms_fx_plan.c s/!sys->now.paused/!sys->paused/'
    'ms_mix.c s/, stopping = falling \&\& !again;/, stopping = falling;/;s/^\t\tif (again) {/\t\tif (again \&\& !stopping) {/'
    'ms_fx_plan.c s/sys->now.wet_in_gain/sys->bus_wet_in_gain/'
    'ms_mix.c s/sys->now.time_buses >> (v->target/sys->time_buses >> (v->target/'
    'ms_fx_plan.c /^void ms_fx_done/,/^}/s/fx_ran = 1;/fx_ran = 1; ms_stream_slots(sys, fx_stream[i])[0].flags \&= ~MS_SLOT_START;/'
    'ms_fx_plan.c s/(slots\[i\].flags \& MS_SLOT_START) != 0;/0;/'
    'ms_fx_plan.c s/	if (!audible || st->bypass_wet) return; .*/	if (!audible) return;/'
    'ms_fx_plan.c s/memcpy(c->gain, st->wet_in_gains, sizeof c->gain);/for (int k = 0; k < MS_CHANNELS; k++) c->gain[k] = 1.0f;/'
    'ms_fx_plan.c s/c->gain\[0\] = sys->now.wet_in_gain\[b\];/c->gain[0] = 1.0f;/'
    'ms_fx_plan.c s/fx_outs\[i\].target == paths\[p\].target \&\& //'
    'ms_fx_plan.c s/final \&\& !sys->now.paused \&\& i < bus_count/final \&\& i < 0 * bus_count/'
    'ms_fx_plan.c s/		} else if (!st->fx_told) {.*/		} else {/'
    'ms_fx_plan.c s/if (!st->fx_on || !st->fx_alive) {/if (!st->fx_alive) {/'
    'ms_core.c s/order\[i\] = order\[j\]; order\[j\] = o;/(void)o;/'
    'ms_fx_render.c s/if (chain.time \&\& windowed) { window(x); window(y); }//'
    'ms_fx_render.c s/	if (eq) ms_eq_filter(x, y, eq);//'
    'ms_fx_render.c s/if (plug.domain == chain.time \&\& plug.apply)/if (plug.apply)/'
    'ms_fx_render.c s/if (sl->start \&\& plug.init)/if (plug.init)/'
    'ms_fx_render.c s/memcpy(one, b, sizeof b);/(void)b;/'
    'ms_fx_render.c s/if (out >> ch \& 1u) memcpy/if (in >> ch \& 1u) memcpy/'
    'ms_fx_render.c s/info.call = -1;//'
    'ms_fx_render.c s/		window(one);//'
    'ms_fx_render.c s/else if (started >> t \& 1u) ms_fx_get(store/else if (0) ms_fx_get(store/'
    'ms_fx_render.c s/if (batch == MS_BATCH_RESTART) kept = 0;//'
    'ms_fx_render.c s/	started |= (uint64_t)1 << t;//'
    'ms_fx_render.c s/bands\[i\] \*= more\[i\]/bands[i] = more[i]/'
    'ms_fx_render.c s/		ms_fx_put_params(param\[s\].*//'
    'ms_fx_render.c s/	leave();   .*the effects write over the block.*//'
    'ms_mix.c s/adpcm ? ms_adpcm_left(in) \* fb : in->size/in->size/'
    'ms_mix.c s/ || chain || adpcm;/ || chain;/'
    'ms_fx_render.c s/^	decode(voices, count, staging_ea);//'
    'ms_mix.c s/state, !(as->status \& MS_ST_PRIO_MUTE), ms_paths/state, audible, ms_paths/'
    'ms_mix.c s/state, !(as->status \& MS_ST_PRIO_MUTE), ms_paths/state, 1, ms_paths/'
)
flags="-O1 -Wno-unused"   # of the controls; the unchanged library must pass with them too
build "$src" "$work/plain" "$flags" && timeout 60 "$work/plain" > "$work/plain.log" 2>&1 \
    || { echo "$name: FAIL without the sanitizers"; head -20 "$work/plain.log"; exit 1; }
one() {   # one NUMBER CONTROL: prints its line
    local n=$1 file edit d=$work/c$1 rc
    read -r file edit <<< "$2"
    mkdir "$d"; cp "$src"/*.[ch] "$d/"
    sed -i "$edit" "$d/$file"
    if cmp -s "$d/$file" "$src/$file"; then echo "$name: FAIL control $n changed nothing"; return; fi
    if ! build "$d" "$d/test" "$flags" 2> "$d/err"; then echo "$name: FAIL control $n did not build: $(head -c 300 "$d/err")"; return; fi
    timeout 60 "$d/test" > "$d/log" 2>&1; rc=$?
    if [ "$rc" -eq 1 ]; then echo "$name: ok control $n caught ($(grep -c '^FAIL' "$d/log") failing checks)"
    else echo "$name: FAIL control $n not caught (exit $rc)"; fi
}
n=0
for c in "${controls[@]}"; do
    n=$((n + 1)); one "$n" "$c" > "$work/out$n" &
    [ $((n % 4)) -eq 0 ] && wait
done
wait
for ((i = 1; i <= n; i++)); do cat "$work/out$i"; grep -q ': ok control' "$work/out$i" || status=1; done
[ "$status" -eq 0 ] && echo "$name: PASS (${#controls[@]} controls)" || echo "$name: FAIL"
exit "$status"
