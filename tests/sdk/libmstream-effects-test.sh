#!/usr/bin/env bash
# The ready-made effects of libmstream (sdk/libmstream/effects) on the host: the calls that set them
# up and the SPU sources against references in double precision; with controls that must fail.
set -u
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
CC=${CC:-cc}
work=$(mktemp -d) || exit 1
trap 'rm -rf "$work"' EXIT
name=libmstream-effects-test
src=$root/sdk/libmstream
effects="distortion softclip ringmod filter delay reverb compressor multi_compressor multi_compressor_TD para_eq eq meter aux_send aux_return"
build() {   # build SOURCE_DIR OUTPUT_DIR FLAGS
    local e flags="-std=gnu11 -Wall -Wextra -Werror -Wno-pointer-to-int-cast -Wno-int-to-pointer-cast $3 -I$1 -I$root/tests/sdk/libmstream-host-include -idirafter $root/sdk/include"
    mkdir -p "$2"
    for e in $effects; do
        # shellcheck disable=SC2086
        "$CC" $flags -DDSPPlugInSetup=setup_$e -c "$1/effects/mstream_dsp_$e.c" -o "$2/$e.o" || return 1
    done
    # shellcheck disable=SC2086
    "$CC" $flags -o "$2/test" "$root/tests/sdk/libmstream-effects-host.c" "$1/ms_fxlib_api.c" "$2"/*.o -lm
}
build "$src" "$work/good" "-O1 -g -fsanitize=address,undefined,float-cast-overflow -fno-sanitize-recover=all" || { echo "$name: FAIL build"; exit 1; }
timeout 120 "$work/good/test" || { echo "$name: FAIL host test"; exit 1; }
# of the controls; the unchanged sources must pass with them too.  A host hides a conversion that is out of range.
flags="-O1 -Wno-unused -fsanitize=float-cast-overflow -fno-sanitize-recover=all"
build "$src" "$work/plain" "$flags" && timeout 60 "$work/plain/test" > "$work/plain.log" 2>&1 \
    || { echo "$name: FAIL without the sanitizers"; head -20 "$work/plain.log"; exit 1; }
controls=(
    'effects/mstream_dsp_distortion.c s/fx_abs(p) < gate/level < gate/'
    'effects/mstream_dsp_distortion.c s/fx_pick(p < limit, zero - p, zero)/zero - fx_min(p, limit)/'
    'effects/mstream_dsp_distortion.c s/fx_unit(shaped \* wet + v \* dry)/shaped * wet + v * dry/'
    'effects/mstream_dsp_softclip.c s/ + fx_channel(info)//'
    'effects/mstream_dsp_softclip.c s/(three - r \* r)/(three - r)/'
    'effects/mstream_dsp_ringmod.c s/512u \* step/1024u * step/'
    'effects/mstream_dsp_ringmod.c s/fx_unit(\(.*\));/\1;/'
    'effects/mstream_dsp_ringmod.c s/phase\[c\] = 0/phase[c] = 1u << 30/'
    'effects/fx_dsp.h s/f->leaves\[3 - i\]/f->leaves[i]/'
    'effects/fx_dsp.h s/return f->low \* b + f->high \* c/return f->high * b + f->low * c/'
    'effects/fx_dsp.h s/b = b + deep \* d;/b = b + 1.001f * deep * d;/'
    'effects/fx_dsp.h s/fx_abs(b) > fx_abs(c)/fx_abs(b) < fx_abs(c)/'
    'effects/fx_dsp.h s/p->c \* p->g \* f->per_g/p->c/'
    'effects/mstream_dsp_delay.c s/fx_past(&hin\[k\]/fx_past(\&hin[0]/'
    'ms_fxlib_api.c s/to->first = (float)(b0 \/ a0)/to->first = (float)b0/'
    'ms_fxlib_api.c s/(b0 + b1 + b2) \/ at_0/(b0 + b1 + b2) \/ a0/'
    'effects/mstream_dsp_filter.c s/	fx_put(.*//'
    'effects/mstream_dsp_filter.c s/i < HALF_QUADS; i++) y/i < HALF_QUADS - 1; i++) y/;s/i = HALF_QUADS;/i = HALF_QUADS - 1;/'
    'effects/mstream_dsp_delay.c s/w->tap\[t\]\[to + i\] = l\[i\]/(void)l/'
    'effects/mstream_dsp_delay.c s/% MS_FX_LINE;/% (MS_FX_LINE + 512);/'
    'effects/mstream_dsp_delay.c s/	if (first < 512) fx_put.*//'
    'effects/mstream_dsp_delay.c s/	if (count > first) fx_get.*//'
    'effects/mstream_dsp_delay.c s/past->tap\[t\] = fx_past.*/(void)0;/'
    'effects/mstream_dsp_delay.c s/	return 1;/	return 0;/'
    'effects/mstream_dsp_delay.c s/if (s->in\[k\].on) past/past/'
    'effects/mstream_dsp_delay.c s/if (s->tap\[t\].on) past/past/'
    'effects/fx_level.h s/(band <= last)/(band < last)/'
    'effects/fx_level.h s/target < r->current ? r->attack : r->release/r->attack/'
    'effects/fx_level.h s/(knee + knee);/knee;/'
    'effects/fx_level.h s/if (time > STEP)/if (time > 2.0f * STEP)/'
    'effects/fx_level.h s/current), 2 \* sizeof r->current/current), sizeof r->current/'
    'effects/mstream_dsp_compressor.c s/	fx_put(&r->power, p->record, sizeof r->power);/	fx_put(r, p->record, sizeof *r);/'
    'effects/fx_level.h s/(0.5770780164f + q \* 0.4121985831f)/0.0f/'
    'effects/mstream_dsp_aux_return.c s/fx_put(w->sum, ea, MS_FX_AUX_BUFFER_BYTES)/fx_put(w->sum, ea, (uint32_t)quads * 16)/'
    'effects/mstream_dsp_aux_return.c s/i < quads; i++) y\[i\] = x\[i\];/i < QUADS; i++) y[i] = x[i];/'
    'effects/mstream_dsp_aux_send.c s/i < quads; i++) y\[i\]/i < QUADS; i++) y[i]/'
    'effects/mstream_dsp_multi_compressor.c s/const int quads = fx_quads(info);/const int quads = QUADS;/'
    'ms_fxlib_api.c s/buffer->CompressorCur = 1.0f; .*/(void)0;/'
    'ms_fxlib_api.c s/ || !bands_ok(buffer)//'
    'ms_fxlib_api.c s/	if (p) p->record = 0; .*//'
    'ms_fxlib_api.c s/if (!bands_ok(&records\[c\])) return fail();/(void)0;/'
    'ms_fxlib_api.c s/r->firstBand <= r->lastBand \&\& //'
    'ms_fxlib_api.c s/if (!((a0 + a1 + a2) \/ a0 >= CLOSEST .*/if (0) {/'
    'ms_fxlib_api.c s/#define CLOSEST 2e-6/#define CLOSEST 2e-8/'
    'ms_fxlib_api.c s/if (db > 200.0) db = 200.0;//'
    'effects/fx_level.h s/current), 2 \* sizeof r->current/current), 4 * sizeof r->current/'
    'ms_fxlib_api.c s/w < TWO_PI \/ 4.0 ?/w > TWO_PI \/ 4.0 ?/'
    'effects/mstream_dsp_ringmod.c s/fabsf_(s->hz) < HIGHEST ? \(.*\) : 0.0f;/\1;/'
    'ms_fxlib_api.c s/(uint32_t)n \& ~3u/(uint32_t)n/'
    'ms_fxlib_api.c s/#define DELAY_SHORTEST_MS 5.4f/#define DELAY_SHORTEST_MS 5.3f/'
    'ms_fxlib_api.c s/pow(0.7 \/ q, 0.25)/pow(0.7 \/ q, 0.5)/'
    'ms_fxlib_api.c s/const double wide = sn \/ (2.0 \* amp)/const double wide = a/;s/b0 = amp \* amp \* wide/b0 = wide/'
    'ms_fxlib_api.c s/LOWSHELF ? 1.0 : -1.0/HIGHSHELF ? 1.0 : -1.0/'
    'ms_fxlib_api.c s/return slot == ALL ? count : slot + 1/return slot == ALL ? 1 : slot + 1/'
    'ms_fxlib_api.c s/ || nSlot >= (int)h->channels//'
    'ms_fxlib_api.c s/	if (p) p->channels = 0; .*//'
    'ms_fxlib_api.c s/ \&\& (a0 - a2) \/ a0 >= CLOSEST//'
    'ms_fxlib_api.c s/(maxChannel + 1) \/ 2/maxChannel/'
    'ms_fxlib_api.c s/slot < (int)p->channels ?/slot < 8 ?/'
    'ms_fxlib_api.c s/double \*d = eight ? lfe8\[k\] : lfe6\[k\]/double *d = eight ? lfe8[k] : lfe8[k]/'
    'ms_fxlib_api.c s/eight \&\& !k ? LFE8_LEVEL : 1.0/1.0/'
    'effects/mstream_dsp_para_eq.c s/	*fx_put(.*//'
    'effects/mstream_dsp_para_eq.c s/		x = y;//'
    'effects/mstream_dsp_para_eq.c s/channel < p->channels/1/'
    'effects/mstream_dsp_eq.c s/(vi){ 2, 2, 3, 3 }/(vi){ 2, 3, 2, 3 }/'
    'effects/mstream_dsp_meter.c s/i < HALF_QUADS/i < QUADS/'
    'effects/mstream_dsp_meter.c s/0.0510126f/0.05f/'
    'effects/mstream_dsp_meter.c s/	fx_put(&r->peak, ea + 4, 4);/	fx_put(r, ea, 16);/'
    'effects/mstream_dsp_meter.c s/if (r->rms > r->max_rms) //'
    'effects/fx_level.h s/k < 3; k++/k < 1; k++/'
    'effects/mstream_dsp_multi_compressor.c s/channel >= channels/channel >= MS_FX_CHANNELS/'
    'effects/mstream_dsp_multi_compressor.c s/while (inputs >> records) records++;//'
    'effects/mstream_dsp_multi_compressor.c s/r->flags \& MS_FX_COMPRESSOR_PEAK/0/'
    'effects/mstream_dsp_multi_compressor.c s/r->flags \& MS_FX_COMPRESSOR_MAX/0/'
    'effects/mstream_dsp_multi_compressor.c s/sum \/ (float)count/sum/'
    'effects/mstream_dsp_multi_compressor.c s/(float)(4 \* quads)/1024.0f/'
    'effects/mstream_dsp_multi_compressor.c s/fx_put(\&r->power, mine, sizeof r->power);/fx_put(r, mine, sizeof *r);/'
    'effects/mstream_dsp_multi_compressor.c s/p->calc || !channels ? x/p->calc ? x/'
    'effects/mstream_dsp_multi_compressor.c s/: fx_splat(0.0f);$/: x[q];/'
    'effects/mstream_dsp_multi_compressor.c s/if (quads < QUADS) {/if (0) {/'
    'ms_fxlib_api.c s/	memset(p->inputs, 0, sizeof p->inputs);//'
    'effects/mstream_dsp_aux_send.c s/w->sum\[i\] += /w->sum[i] = /'
    'effects/mstream_dsp_aux_send.c s/channel \* p->sends + s/s/'
    'effects/mstream_dsp_aux_send.c s/w->head.mark != MS_FX_AUX_MARK || //'
    'effects/mstream_dsp_aux_send.c s/ || buffer >= w->head.channels//'
    'effects/mstream_dsp_aux_send.c s/	if (channel >= p->channels) return 0;//'
    'effects/mstream_dsp_aux_return.c s/w->sum\[i\] = fx_splat(0.0f);//'
    'effects/mstream_dsp_aux_return.c s/x\[i\] \* thru/x[i]/'
    'effects/mstream_dsp_aux_return.c s/ || channel >= w->head.channels//'
    'ms_fxlib_api.c s/ || misaligned(pAuxReturnMemory)) return/) return/'
    'ms_fxlib_api.c s/	if (p) p->memory = 0;//'
    'ms_fxlib_api.c s/	p->inputs\[nApplyChannel\] = 0;//'
    'ms_fxlib_api.c s/records\[c\].CompressorCur = 1.0f;//'
    'effects/mstream_dsp_reverb.c s/shift_of(length\[k\])/shift_of(0)/'
    'effects/mstream_dsp_reverb.c s/shift_of(s->tap_at\[t\])/shift_of(0)/'
    'effects/mstream_dsp_reverb.c s/		if (part) break;//'
    'effects/mstream_dsp_reverb.c s/now->low\[i\] = low\[i\]\[3\];/now->low[i] = 0;/'
    'effects/mstream_dsp_reverb.c s/	if (first < quads \* 4) fx_get.*//'
    'effects/mstream_dsp_reverb.c s/	if (first < PART_QUADS \* 4) fx_put.*//'
    'effects/mstream_dsp_reverb.c s/fx_put(pass\[k\], to, .*/(void)to;/'
    'effects/mstream_dsp_reverb.c s/ago + 3) \& ~3u/ago) \& ~3u/'
    'effects/mstream_dsp_reverb.c s/l1 = { 0.0f, 1.0f, d, d2 }/l1 = { 0.0f, 1.0f, d, d }/'
    'effects/mstream_dsp_reverb.c s/{ more, more, less, less,/{ more, less, less, less,/'
    'effects/mstream_dsp_reverb.c s/quarter = fx_splat(0.25f)/quarter = fx_splat(0.24f)/'
    'effects/mstream_dsp_reverb.c s/c >= p->channels/c >= 8/'
    'effects/mstream_dsp_reverb.c s/now->in\[k\] = fx_past.*/(void)0;/'
    'ms_fxlib_api.c s/corner(s->fHighPassHz, 1)/corner(s->fHighPassHz, 0)/'
    'ms_fxlib_api.c s/wet = volume_of(s->fWetVolume)/wet = s->fWetVolume/'
    'ms_fxlib_api.c s/to.dry = volume_of(s->fDryVolume)/to.dry = s->fDryVolume/'
    'ms_fxlib_api.c s/hz > 1.0f ? hz < 23900.0f/hz > 1.0f ? hz < 24900.0f/'
    'ms_fxlib_api.c s/1.333 - 1.254 \* (double)room/1.333 - 1.2 * (double)room/'
    'ms_fxlib_api.c s/: MS_FX_REVERB_PRE;/: 7000;/'
    'ms_fxlib_api.c s/(0.5f - unit(s->fLeftRight)) \* 6.0f/(unit(s->fLeftRight) - 0.5f) * 6.0f/'
    'ms_fxlib_api.c s/return v > 0.0f ? v < 1.0f ? v : 1.0f : 0.0f;/return v < 1.0f ? v : 1.0f;/'
    'ms_fxlib_api.c s/	if (slot >= count) return fail();//'
    'ms_fxlib_api.c s/(1.387f \* v - 0.533f)/(1.387f * v - 0.6f)/'
    'ms_fxlib_api.c s/(double)over) \* length/0.0) * length/'
)
one() {   # one NUMBER CONTROL: prints its line
    local n=$1 file edit d=$work/c$1 rc
    read -r file edit <<< "$2"
    mkdir -p "$d/effects"; cp "$src"/*.[ch] "$d/"; cp "$src"/effects/*.[ch] "$d/effects/"
    sed -i "$edit" "$d/$file"
    if cmp -s "$d/$file" "$src/$file"; then echo "$name: FAIL control $n changed nothing"; return; fi
    if ! build "$d" "$d/o" "$flags" 2> "$d/err"; then echo "$name: FAIL control $n did not build: $(head -c 300 "$d/err")"; return; fi
    timeout 60 "$d/o/test" > "$d/log" 2>&1; rc=$?
    if [ "$rc" -eq 1 ]; then echo "$name: ok control $n caught ($(grep -c '^FAIL' "$d/log") failing checks)"
    else echo "$name: FAIL control $n not caught (exit $rc)"; fi
}
n=0; status=0
for c in "${controls[@]}"; do
    n=$((n + 1)); one "$n" "$c" > "$work/out$n" &
    [ $((n % 4)) -eq 0 ] && wait
done
wait
for ((i = 1; i <= n; i++)); do cat "$work/out$i"; grep -q ': ok control' "$work/out$i" || status=1; done
[ "$status" -eq 0 ] && echo "$name: PASS (${#controls[@]} controls)" || echo "$name: FAIL"
exit "$status"
