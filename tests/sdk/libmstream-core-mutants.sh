#!/usr/bin/env bash
# Mutation controls for libmstream-core-test.sh: each mutant breaks one
# load-bearing line of sdk/libmstream/ms_core.c or ms_mix.c in a private copy; the host
# test built from that copy must exit 1.  Prints one line per mutant and
# "libmstream-core-mutants: PASS" when every mutant is caught.
set -u
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
CC=${CC:-cc}
command -v "$CC" > /dev/null 2>&1 || { echo "libmstream-core-mutants: FAIL no host C compiler ($CC)"; exit 1; }
work=$(mktemp -d) || exit 1
trap 'rm -rf "$work"' EXIT
status=0

# name@pattern (sed BRE)@replacement; a name prefixed 'mix:' mutates ms_mix.c, 'render:' ms_render.c, others ms_core.c
mutants=(
  'formula-step@149161 + 3530 \* c->streams@149161 + 3531 * c->streams'
  'autoclose-moredata@^		ms_stream_finish(sys, s);@		ms_event_push(sys, s, MS_CB_MOREDATA, 0, 0); st->status = MS_ST_CLOSED;'
  'buffers-do-not-take-turns@st->buf\[1\] = finished; st->size\[1\] = size;@st->buf[1] = 0; st->size[1] = 0;'
  'end-reports-playing-buffer@MS_CB_FINISHSTREAM, st->buf\[1\], (int)st->size\[1\]);@MS_CB_FINISHSTREAM, st->buf[0], (int)st->size[0]);'
  'end-ignores-autoclose@const int closes = st->flags \& MS_STREAM_AUTOCLOSE;@const int closes = 0;'
  'end-keeps-position@st->offset = 0;   .\* Play@;   /* Play'
  'play-no-pending@st->status |= MS_ST_ON | MS_ST_PENDING;@st->status |= MS_ST_ON;'
  'event-lost@put(sys->needed\[stream\], 1);@(void)0;'
  'event-twice@e->read = e->seq;@(void)0;'
  'event-survives-open@__atomic_store_n(&sys->needed\[i\], 0, __ATOMIC_RELAXED);@(void)0;'
  'open-highest@for (int i = 0; i < sys->config.streams; i++) {@for (int i = sys->config.streams - 1; i >= 0; i--) {'
  'route-no-cycle-check@if (mode == MS_ROUTE_ON \&\& reaches(sys, d, s, \&seen)) return MS_ROUTE_ERR_CIRCULAR;@(void)seen;'
  'route-default-off@r->on = 1; r->volume = 1.0f;@r->on = 0; r->volume = 1.0f;'
  'no-buffer-swap@st->buf\[0\] = st->buf\[1\]; st->size\[0\] = st->size\[1\];@(void)0;'
  'mix:batch-clears@		batch = MS_BATCH_MORE;@		batch = MS_BATCH_FIRST;'
  'mix:frac-dropped@if (st->status \& MS_ST_ON) st->frac = (uint32_t)(end \& 0xFFFFu);@if (st->status & MS_ST_ON) st->frac = 0;'
  'mix:bypass-freezes@|| pause_fade) \&\& (st->buf\[0\] || st->fx_tail) \&\& fb@|| pause_fade) && !st->bypass_dry && (st->buf[0] || st->fx_tail) && fb'
  'event-handler-not-captured@if (!out->fn) {@if (1) {'
  'mix:batch-failure-ignored@^\t\t\treturn -1;@(void)0;'
  'mix:pitch-ceiling-dropped@as->pitch <= MS_MAX_PITCH;@1;'
  'mix:no-interpolation-frame@>> 16) + 2u;@>> 16) + 1u;'
  'resample:nearest-frame@if (!p->cubic) return a + (b - a) \* t;@if (!p->cubic) return a;'
  'prio-threshold-ignored@int keep = !judged || st->prio_level <= sys->bank_threshold\[b\];@int keep = 1;'
  'prio-tie-to-later@(x->prio_level == st->prio_level \&\& o < s)@(x->prio_level == st->prio_level && o > s)'
  'prio-higher-wins@if (x->prio_level < st->prio_level ||@if (x->prio_level > st->prio_level ||'
  'prio-limit-ignored-under@ \&\& count\[b\] > sys->bank_limit\[b\];@;'
  'prio-off-ranked@return (st->status \& MS_ST_ON) \&\& st->prio_level != MS_PRIORITY_OFF;@return (st->status & MS_ST_ON);'
  'mix:prio-mute-sounds@ \&\& !(as->status \& MS_ST_PRIO_MUTE);@;'
  'render:fade-ignored@if (fade) {@if (0) {'
  'fade-not-set-on-play@st->fade_in = 1;@(void)0;'
  'mix:fade-every-period@st->fade_in = 0;@st->fade_in = 1;'
  'resample:cubic-never@p->cubic = v->step > 0x8000u;@p->cubic = 0;'
  'resample:cubic-always@p->cubic = v->step > 0x8000u;@p->cubic = 1;'
  'mix:pause-fade-advances@if (pause_fade \&\& !stopping) continue;@(void)0;'
  'mix:stop-without-fade@const int ending = falling || pause_fade;@const int ending = pause_fade;'
  'mix:release-never-ends@const int released = st->releasing \&\& st->release_value <= 0.0f;@const int released = 0;'
  'mix:history-not-kept@if (whole \&\& !adpcm) copy_ahead(st, (whole - 1u) \* fb, st->hist, fb);@(void)0;'
  'mix:history-wrong-frame@if (whole \&\& !adpcm) copy_ahead(st, (whole - 1u) \* fb, st->hist, fb);@if (whole) copy_ahead(st, whole * fb, st->hist, fb);'
  'mix:look-ahead-stops-at-second@for (int b = 0; done < bytes \&\& st->buf\[b\]; b = !b) {@for (int b = 0, n = 0; n < 2 && done < bytes && st->buf[b]; b = !b, n++) {'
  'mix:release-forgets-autoclose@if (ends) { ms_stream_finish(sys, s);@if (ends) { if (released) st->flags = 0; ms_stream_finish(sys, s);'
  'mix:last-period-raises-moredata@} else if (ends) {@} else if (ends) { for (uint32_t n = whole; n-- && (st->status & MS_ST_ON);) ms_stream_consume(sys, s, fb); whole = 0;'
  'render:fade-out-not-mirrored@1.0f - fc : 1.0f + fc@1.0f - fc : 1.0f - fc'
  'mix:stop-finishes-at-once@const int falling = (as->stop_pending || let_go) \&\& (st->status \& MS_ST_ON), stopping = falling \&\& !again;@const int falling = 0, stopping = 0; if (st->stop_pending && (st->status & MS_ST_ON)) { st->stop_pending = 0; ms_event_push(sys, s, MS_CB_FINISHSTREAM, 0, 0); st->status = MS_ST_OFF; continue; }'
  'render:env-gain-ignored@resample(v, in, &p, ch) \* g);@resample(v, in, &p, ch));'
  'mix:env-time-frozen@if (st->env_on \&\& same_env) st->env_time += frames;@(void)0;'
  'mix:env-bypass-still-mutes@gain\[k\] = st->env_on \&\& !st->env_bypass ? e : 1.0f;@gain[k] = st->env_on ? e : 1.0f;'
  'env-exp-ignored@if (st->env_exp) p \*= p;@(void)0;'
  'env-loop-ignored@time = start + (time - last) % (last - start);@(void)start;'
  'env-holds-first-after-end@if (time >= last) return st->env_y\[n - 1\];@if (time >= last) return st->env_y[0];'
  'bus-route-volume-ignored@const float g = in_gain \* route_at(sys, b, d, way)->volume;@const float g = in_gain;'
  'bus-route-off-counted@return d != b \&\& rt->on \&\& rt->volume != 0.0f;@return d != b && rt->volume != 0.0f;'
  'bus-volume-skipped@const float f = g \* v\[i\]\[k\];@const float f = i == k ? g : 0.0f;'
  'stream-route-gain-ignored@s\[i\]\[j\] += g \* paths\[p\].m\[i\]\[j\];@s[i][j] += paths[p].m[i][j];'
)

# A broken line counts as caught only when the unbroken code passes.
bash "$root/tests/sdk/libmstream-core-test.sh" > "$work/base.out" 2>&1 || { tail -5 "$work/base.out"; echo "libmstream-core-mutants: FAIL: the unbroken code does not pass"; exit 1; }

one() {   # one MUTANT: prints its line
  local name from to file d before rc
  IFS='@' read -r name from to <<< "$1"
  file=ms_core.c
  case $name in mix:*) file=ms_mix.c; name=${name#mix:} ;; render:*) file=ms_render.c; name=${name#render:} ;; resample:*) file=ms_resample.h; name=${name#resample:} ;; esac
  d="$work/$name"
  mkdir -p "$d/sdk/libmstream" "$d/tests/sdk"
  cp "$root"/sdk/libmstream/*.[ch] "$d/sdk/libmstream/"
  cp "$root/tests/sdk/libmstream-core-host.c" "$d/tests/sdk/"
  before=$(md5sum < "$d/sdk/libmstream/$file")
  sed -i "0,/$from/s//$(printf '%s' "$to" | sed 's/[&/\]/\\&/g')/" "$d/sdk/libmstream/$file"
  if [ "$before" = "$(md5sum < "$d/sdk/libmstream/$file")" ]; then
    echo "  FAIL $name: the mutation changed nothing"; return
  fi
  if ! "$CC" -std=c11 -O1 -w -I"$root/tests/sdk/libmstream-host-include" -o "$d/core" "$d/tests/sdk/libmstream-core-host.c" \
       "$d/sdk/libmstream/ms_lock.c" "$d/sdk/libmstream/ms_core.c" "$d/sdk/libmstream/ms_dsp.c" "$d/sdk/libmstream/ms_mix.c" "$d/sdk/libmstream/ms_adpcm.c" "$d/sdk/libmstream/ms_fx_plan.c" "$d/sdk/libmstream/ms_render.c" "$d/sdk/libmstream/ms_fft.c" -lm 2> "$d/build.err"; then
    echo "  FAIL $name: did not build"; return
  fi
  "$d/core" > "$d/run.out" 2>&1
  rc=$?
  if [ "$rc" -eq 1 ]; then
    echo "  PASS $name: caught by '$(grep -m1 '  FAIL ' "$d/run.out" | sed 's/^  FAIL //')' (exit 1)"
  else
    echo "  FAIL $name: survived (exit $rc)"
  fi
}
n=0
for m in "${mutants[@]}"; do
  n=$((n + 1)); one "$m" > "$work/out$n" &
  [ $((n % 4)) -eq 0 ] && wait
done
wait
for ((i = 1; i <= n; i++)); do cat "$work/out$i"; grep -q '^  PASS ' "$work/out$i" || status=1; done
[ "$status" -eq 0 ] && echo "libmstream-core-mutants: PASS" || echo "libmstream-core-mutants: FAIL"
exit "$status"
