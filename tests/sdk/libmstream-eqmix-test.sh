#!/usr/bin/env bash
# The equaliser in the libmstream mixer, on the host: the block filter against its
# definition, whole streams against measured samples, and controls that must fail.
set -u
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
CC=${CC:-cc}
work=$(mktemp -d) || exit 1
trap 'rm -rf "$work"' EXIT
name=libmstream-eqmix-test
src=$root/sdk/libmstream
build() {   # build SOURCE_DIR OUTPUT_PREFIX
    "$CC" -std=gnu11 -O2 -Wall -Wextra -Werror -I"$1" -o "$2-fft" "$root/tests/sdk/libmstream-fft-host.c" "$1/ms_fft.c" -lm &&
    "$CC" -std=gnu11 -O2 -Wall -Wextra -Werror -I"$1" -I"$root/tests/sdk/libmstream-host-include" -o "$2-mix" "$root/tests/sdk/libmstream-eqmix-host.c" \
        "$1/ms_lock.c" "$1/ms_core.c" "$1/ms_dsp.c" "$1/ms_mix.c" "$1/ms_adpcm.c" "$1/ms_fx_plan.c" "$1/ms_render.c" "$1/ms_fft.c" -lm
}
status=0
build "$src" "$work/good" || { echo "$name: FAIL build"; exit 1; }
"$work/good-fft" || { echo "$name: FAIL filter test"; status=1; }
"$work/good-mix" || { echo "$name: FAIL mixer test"; status=1; }

# which program must fail, file, sed expression
controls=(
    'fft ms_fft.c s/k <= N \/ 2 ? k : N - k/k < N \/ 2 ? k : N - k - 1/'
    'fft ms_fft.c s/: 0.0f;$/: bands[511] * (1.0f \/ (float)N);/'
    'fft ms_fft.c s/wi = -tw_im/wi = tw_im/'
    'fft ms_fft.c s/6.28318531f/6.2831f/'
    'mix ms_fft.c s/0.5f - 0.46f \* c/0.5f - 0.5f * c/'
    'mix ms_render.c s/kept\[n \* MS_CHANNELS + sp\] += blocks/(void)kept; out[n * MS_CHANNELS + sp] += 0.0f * blocks/'
    'mix ms_core.c s/if (g == 0.0f || ((paths\[p\].time ? 0 : own) | paths/if (g == 0.0f || ((uint32_t)eq | paths/;s/paths\[p\].eq) != eq) continue;/paths[p].eq) != (uint32_t)eq) continue;/'
    'mix ms_core.c s/\tms_render_reset();//'
    'mix ms_mix.c s/changed || turned || what ? MS_FADE_IN : 0/0/'
    'mix ms_mix.c s/was = as->fade_in ? silence : /was = /'
    'mix ms_mix.c s/if (changed || as->fade_in || !as->dry_known) memcpy/if (changed || !as->dry_known) memcpy/'
    'mix ms_mix.c s/memcpy(v->dry, was, sizeof/memcpy(v->dry, dry, sizeof/'
    'mix ms_mix.c s/dst\[i\] \*= e\[i\]/dst[i] = e[i]/'
    'mix ms_mix.c s/if (own || (eqs \&\& shared != eqs))/if (own || (eqs \&\& shared < 0))/'
    'mix ms_mix.c s/failed ? MS_BATCH_RESTART : MS_BATCH_FIRST/failed ? MS_BATCH_FIRST : MS_BATCH_FIRST/'
    'mix ms_render.c s/if (batch == MS_BATCH_RESTART) ms_render_reset();//'
    'mix ms_mix.c s/{ span_keep(st, as); ms_planned = planned; break; }/{ span_keep(st, as); }/'
    'mix ms_mix.c s/\&env_after, \&release_after);/\&env_after, \&release_after); st->release_value = release_after;/'
    'mix ms_core.c s/next->eq | own/own/'
    'mix ms_core.c s/paths\[p\].eq) != eq) continue;/(uint32_t)eq) != eq) continue;/'
    'mix ms_core.c s/if (first \&\& t->count + t->later >= t->room) return first;/if (t->count >= t->room) return first ? first : \&t->paths[t->room - 1];/'
    'mix ms_mix.c s/if (pause_fade \&\& !stopping) continue;/if (pause_fade) continue;/'
    'mix ms_mix.c s/set >= 0 || chain ? frames + MS_EQ_LOOKAHEAD : frames/frames/'
    'mix ms_voice.h s/(132u \* 1024u)/(128u * 1024u)/'
    'mix ms_core.c s/	if (sys->time_buses >> b \& 1u) return 0;//'
    'mix ms_core.c s/(paths\[p\].time ? 0 : own) | paths\[p\].eq/own | paths[p].eq/g'
    'mix ms_core.c s/(way == MS_PATH_DRY ? sys->bus_eq_dry : sys->bus_eq_wet)/(way == 9 ? sys->bus_eq_wet : sys->bus_eq_dry)/'
    'mix ms_core.c s/const float gain\[2\] = { 1.0f, sys->bus_wet_in_gain\[b\] };/const float gain[2] = { 1.0f, 1.0f };/'
    'mix ms_core.c s/r->m\[i\]\[j\] += in_gain \* v/r->m[i][j] += v/'
    'mix ms_core.c s/r->m\[i\]\[j\] += in_gain \* v\[i\]\[j\];/r->m[i][j] += i == j ? in_gain : 0.0f;/'
    'mix ms_core.c s/const float g = in_gain \* route_at/const float g = route_at/'
    'mix ms_core.c s/const float (\*v)\[MS_CHANNELS\] = sys->bus_vol\[way\]\[b\]/const float (*v)[MS_CHANNELS] = sys->bus_vol[0][b]/'
    'mix ms_core.c s/ || (!closed\[1\] \&\& feeds(sys, b, d, MS_PATH_WET))//'
    'mix ms_core.c s/if (st->bypass_wet || st->fx_on) return -1;/if (st->fx_on) return -1;/'
    'mix ms_core.c s/return st->eq_wet \&\& st->eq_bands/return st->eq_dry \&\& st->eq_bands/'
    'mix ms_core.c s/mono += st->wet\[0\]\[k\]/mono += st->wet[1][k]/'
    'mix ms_core.c s/+= st->wet_in_gains\[i\] \* mono/+= mono/'
    'mix ms_core.c s/+= st->wet_in_gains\[i\] \* mono/+= st->wet_in_gains[0] * mono/'
)
# the old order: the stop request was taken before the stream was known to fit
controls+=('mix ms_mix.c /No room: continue/i\		if (stopping) st->stop_pending = 0;')
one() {   # one NUMBER CONTROL: prints its line
    local n=$1 which file edit d=$work/c$1 rc
    read -r which file edit <<< "$2"
    mkdir "$d"; cp "$src"/*.[ch] "$d/"
    sed -i "$edit" "$d/$file"
    if cmp -s "$d/$file" "$src/$file"; then echo "$name: FAIL control $n changed nothing"; return; fi
    if ! build "$d" "$work/c$n-bin" 2> "$d/err"; then echo "$name: FAIL control $n did not build: $(head -c 300 "$d/err")"; return; fi
    timeout 60 "$work/c$n-bin-$which" > "$d/log" 2>&1; rc=$?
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
