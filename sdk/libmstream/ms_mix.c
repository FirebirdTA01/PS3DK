/* libmstream mixer (see ms_mix.h). */
#include <string.h>
#include "ms_fft.h"
#include "ms_fx_plan.h"
#include "ms_mix.h"
#include "ms_lock.h"
#include "ms_adpcm.h"

/* ---- plan (PPU) ------------------------------------------------------------ */

/* Copy `bytes` of the stream's input, `skip` bytes after its cursor, to dst.  The playing and the
 * queued buffer take turns (measured); without a queued one silence follows.  Does not consume. */
static void copy_ahead(const ms_stream *st, uint32_t skip, uint8_t *dst, uint32_t bytes)
{
	uint32_t done = 0, at = st->offset;
	const int more = ms_stream_queued(st);
	for (int b = 0; done < bytes && st->buf[b]; b = !b) {
		const uint32_t left = st->size[b] > at ? st->size[b] - at : 0;
		const uint32_t over = skip < left ? skip : left;
		const uint32_t take = bytes - done < left - over ? bytes - done : left - over;
		memcpy(dst + done, st->buf[b] + at + over, take);
		skip -= over; done += take; at = 0;
		if (!more) break;
	}
	if (done < bytes) memset(dst + done, 0, bytes - done);
}

/* The samples a CELL_MS_ADPCM stream has left in its playing buffer. */
uint64_t ms_adpcm_left(const ms_stream *st)
{
	const uint32_t unit = (uint32_t)st->channels * MS_ADPCM_BLOCK, bytes = st->size[0] > st->offset ? st->size[0] - st->offset : 0;
	const uint64_t there = st->size[0] < MS_ADPCM_BLOCK ? 0 : (uint64_t)(bytes / unit) * MS_ADPCM_SAMPLES + ms_adpcm_samples(bytes % unit);
	return there > st->adpcm_at ? there - st->adpcm_at : 0;   /* a new buffer can end before the place inside the block */
}

/* Copies the blocks of a CELL_MS_ADPCM stream from its cursor on, in the order copy_ahead has, each with the number
 * of its samples (ms_adpcm.h): `groups` of them to dst, or, without dst, as many as `frames` need.  Returns the
 * number of groups.  Never reads behind the end of a buffer. */
static uint32_t copy_blocks(const ms_stream *st, uint32_t frames, uint8_t *dst, uint32_t groups)
{
	const uint8_t *const buf[2] = { st->buf[0], st->buf[1] };
	const uint32_t size[2] = { st->size[0], st->size[1] }, unit = (uint32_t)st->channels * MS_ADPCM_BLOCK;
	const int more = buf[1] && size[1];
	uint32_t at = st->offset, count = 0, got = 0;
	int b = 0, empty = 0, data = buf[0] != 0;
	while (dst ? count < groups : got < frames) {
		const uint32_t n = data ? ms_adpcm_group(size[b], at) : MS_ADPCM_SAMPLES;
		if (!n) {
			data = more && ++empty < 3;
			b = !b; at = 0;
			continue;
		}
		empty = 0;
		const uint32_t left = data ? size[b] - at : 0, there = left < unit ? left : unit;
		if (dst) {
			memset(dst, 0, unit);
			if (there) memcpy(dst, buf[b] + at, there);
			for (uint32_t c = 0; c < unit; c += MS_ADPCM_BLOCK)
				dst[c + 1] = (uint8_t)(data ? ms_adpcm_samples(there > c ? there - c : 0) : MS_ADPCM_SAMPLES);
			dst += unit;
		}
		at += there; got += n; count++;
	}
	return count;
}

static uint32_t step_of(const ms_stream *st)   /* input frames per output frame, 16.16 */
{
	const uint32_t rate = (uint32_t)(st->input_type == MS_IN_ADPCM && st->pitch > MS_ADPCM_MAX_PITCH ? MS_ADPCM_MAX_PITCH : st->pitch);
	return (uint32_t)(((uint64_t)rate << 16) / MS_OUTPUT_RATE);
}
/* the input frames that `frames` output frames from `phase` on touch, plus the next one the last frame interpolates toward */
static uint32_t frames_read(uint32_t phase, uint32_t step, uint32_t frames)
{
	return (uint32_t)(((uint64_t)phase + (uint64_t)step * (frames - 1u)) >> 16) + 2u;
}
/* The record of a CELL_MS_ADPCM stream for `groups` groups, `silent` ones and then those from its cursor on. */
static void stage_blocks(const ms_stream *st, ms_adpcm *r, uint32_t groups, uint32_t silent)
{
	memset(r, 0, sizeof *r);
	memcpy(r->hist, st->adpcm_hist, sizeof r->hist);
	r->groups = groups; r->channels = (uint32_t)st->channels;
	r->stream = -1;
	uint8_t *const blocks = (uint8_t *)(r + 1);
	const uint32_t zeros = silent * r->channels * MS_ADPCM_BLOCK;
	memset(blocks, 0, zeros);   /* no filter: the first real block follows an empty history */
	for (uint32_t c = 0; c < zeros; c += MS_ADPCM_BLOCK) blocks[c + 1] = MS_ADPCM_SAMPLES;
	(void)copy_blocks(st, 0, blocks + zeros, groups - silent);
}

void ms_stream_keep(ms_stream *st)
{
	st->old.calls++;
	if (!(st->status & MS_ST_ON) || st->fade_in || (st->paused && !st->fade_out)) return;   /* it does not sound yet, or any more */
	if (__atomic_load_n(&st->old.what, __ATOMIC_ACQUIRE)) return;
	const int adpcm = st->input_type == MS_IN_ADPCM;
	const uint32_t fb = adpcm ? 0 : ms_frame_bytes(st->input_type, st->channels);
	uint32_t what = 0;
	if (st->buf[0] && st->pitch > 0 && st->pitch <= MS_MAX_PITCH && (fb || (adpcm && st->channels <= MS_ADPCM_CHANNELS))) {
		const uint32_t step = step_of(st), read = frames_read(st->frac, step, MS_PERIOD_FRAMES);
		const uint32_t groups = adpcm ? copy_blocks(st, st->adpcm_at + read + 1u, 0, 0) : 0;
		const uint32_t bytes = adpcm ? ms_adpcm_pcm_at(groups, st->channels) : (read + 2u) * fb;
		what = ms_old_take((uint32_t)sizeof(ms_old) + bytes);
		if (what) {
			ms_old *const head = (ms_old *)(void *)ms_old_at(what);
			uint8_t *const data = (uint8_t *)(head + 1);
			*head = (ms_old){ .state = st->adpcm_state, .frames = read + 2u + (adpcm ? st->adpcm_at : 0),
			                  .phase = st->frac + (adpcm ? st->adpcm_at << 16 : 0), .step = step, .groups = groups, .bytes = bytes,
			                  .channels = st->channels, .input_type = st->input_type };
			memcpy(head->gain, st->env_next, sizeof head->gain);
			if (adpcm) stage_blocks(st, (ms_adpcm *)(void *)data, groups, 0);
			else { memcpy(data, st->hist, fb); copy_ahead(st, 0, data + fb, bytes - fb); }
		}
	}
	uint32_t none = 0;
	/* under the lock of the system nobody else can have published one meanwhile, so this always succeeds */
	if (!__atomic_compare_exchange_n(&st->old.what, &none, what | MS_OLD_CUT, 0, __ATOMIC_RELEASE, __ATOMIC_RELAXED)) ms_old_give(what);
}

/* The envelope's gain for `n` blocks from now on, and what it and the release have reached after one period.  Measured: the
 * release is a factor from 1 to 0, and the envelope goes on under it.  Bypassed, both advance without effect. */
static void env_gains(const ms_stream *st, float *gain, int n, float *env, float *release)
{
	*env = st->env_value; *release = st->release_value;
	float left = *release;
	for (int k = 0; k < n; k++) {
		float e = st->env_on ? ms_env_value(st, st->env_time + (uint32_t)k * MS_ENV_BLOCK) : 1.0f;
		if (st->releasing) {   /* by full scale in env_release_ms, stepped once per block */
			/* measured: an envelope without a release, set during one, ends the stream in the next period */
			left = st->env_release_ms ? left - (float)MS_ENV_BLOCK * 1000.0f / (float)MS_OUTPUT_RATE / (float)st->env_release_ms : 0.0f;
			if (left < 0.0f) left = 0.0f;
			e *= left;
		}
		gain[k] = st->env_on && !st->env_bypass ? e : 1.0f;
		if (k == MS_ENV_BLOCKS - 1) { *release = left; if (st->env_on) *env = e; }
	}
}

/* the buses' paths for the period being planned (computed by its first batch) */
static ms_path ms_paths[MS_MAX_PATHS];
static int ms_path_count;

/* A stream's filtered parts may go on in the next batch: the last set of equalisers already
 * planned for it (0: only its plain part). */
#define NOT_STARTED (-2)
static int64_t ms_planned = NOT_STARTED;

/* Such a stream as it was in its first batch, with a copy of its factors: its parts belong together, so a volume, a pitch,
 * a pause, a stop or an equaliser that is set between two batches is for the next period. */
static struct { ms_stream st; float bands[MS_EQ_BANDS]; } span;
static void span_keep(ms_stream *st, const ms_stream *as)
{
	if (as == &span.st) return;
	st->since = 0;
	span.st = *as;
	if (!as->eq_bands || !(as->eq_dry || as->eq_wet)) return;
	memcpy(span.bands, as->eq_bands, sizeof span.bands);
	span.st.eq_bands = span.bands;
}

/* What all batches of a period have in common (see `now` in ms_core.h).  No pointer of the application is kept: it may
 * take an equaliser away between two batches. */
static void period_begin(ms_system *sys)
{
	_Static_assert(MS_FX_BANDS_BYTES == MS_EQ_BANDS * sizeof(float), "one set of factors for each bus");
	sys->now.paused = sys->paused;
	sys->now.time_buses = sys->time_buses;
	sys->now.eq_wet = 0;
	memcpy(sys->now.wet_in_gain, sys->bus_wet_in_gain, sizeof sys->now.wet_in_gain);
	for (int b = 0; b <= sys->config.subs; b++) {
		if (!sys->bus_eq_bands[b] || !(sys->bus_eq_dry[b] || sys->bus_eq_wet[b])) continue;
		if (sys->bus_eq_wet[b]) sys->now.eq_wet |= 1u << b;
		memcpy(sys->bus_bands + (size_t)b * MS_FX_BANDS_BYTES, sys->bus_eq_bands[b], MS_FX_BANDS_BYTES);
	}
}

typedef float matrix_row[MS_CHANNELS];
static const matrix_row silence[MS_CHANNELS];

static int any(const matrix_row *m)
{
	for (int i = 0; i < MS_CHANNELS; i++)
		for (int j = 0; j < MS_CHANNELS; j++) if (m[i][j] != 0.0f) return 1;
	return 0;
}

/* measured: the factors of every equaliser on the way multiply */
static void stage_bands(const ms_system *sys, float *dst, const float *own, uint32_t eq)
{
	if (own) memcpy(dst, own, MS_EQ_BANDS * sizeof(float));
	for (int b = 0, first = !own; eq; b++, eq >>= 1) {
		if (!(eq & 1u)) continue;
		const float *e = (const float *)(const void *)(sys->bus_bands + (size_t)b * MS_FX_BANDS_BYTES);
		if (first) memcpy(dst, e, MS_EQ_BANDS * sizeof(float));
		else for (int i = 0; i < MS_EQ_BANDS; i++) dst[i] *= e[i];
		first = 0;
	}
}

/* The planner takes the stream's copy out of it, once for each period. */
static void old_begin(ms_stream *st, int s)
{
	ms_old_plan *const p = &ms_old_planned;
	p->stream = s; p->state = st->adpcm_state; p->calls = st->old.calls;
	p->what = __atomic_exchange_n(&st->old.what, 0, __ATOMIC_ACQ_REL);
}
/* The one place where the planner gives it back: the period is planned, or its plan is given up.  After a call in the
 * meantime the next period fades in what is new, because a copy that such a call has made is of the period that has just
 * been planned; so it does when the plan is given up.  Not when the stream was closed or started again since. */
static void old_end(ms_system *sys, int given_up)
{
	ms_old_plan *const p = &ms_old_planned;
	if (p->stream < 0 || p->stream >= sys->config.streams) return;
	ms_stream *st = &sys->streams[p->stream];
	if ((st->status & MS_ST_ON) && st->adpcm_state == p->state && (st->old.calls != p->calls || (given_up && p->what)))
		ms_old_give(__atomic_exchange_n(&st->old.what, MS_OLD_CUT, __ATOMIC_ACQ_REL));
	ms_old_give(p->what);
	p->what = 0; p->stream = -1;
}

uint32_t ms_plan_period(ms_system *sys, uint32_t frames, int *next, ms_voice *voices, uint32_t max_voices,
                        uint8_t *staging, uint32_t staging_cap, uint32_t *staging_used)
{
	uint32_t count = 0, used = 0, shared_at = 0;
	int64_t shared = -1;   /* the buses' set whose factors are staged at shared_at in this batch */
	*staging_used = 0;
	if (sys->fx_ready) ms_fx_batch();
	int s = *next;
	const int begins = s == 0 && ms_planned == NOT_STARTED;
	if (begins) period_begin(sys);
	if (sys->now.paused) { old_end(sys, 1); ms_planned = NOT_STARTED; *next = sys->config.streams; return 0; }
	if (begins) {
		ms_path_count = sys->fx_ready ? ms_fx_begin(sys, ms_paths) : ms_bus_paths(sys, ms_paths);
		ms_priority_update(sys);
	}
	for (; s < sys->config.streams; s++) {
		ms_stream *st = &sys->streams[s];
		if (ms_old_planned.stream == s && ms_old_planned.state != st->adpcm_state) {   /* started anew between two batches */
			old_end(sys, 0); ms_planned = NOT_STARTED;
		}
		/* how it is to sound: as in its first batch.  Its data, its status and what the period changes are in *st */
		const ms_stream *const as = ms_planned != NOT_STARTED ? &span.st : st;
		/* Play came between two of its batches: this period goes on as planned, with the data it began with unless a buffer
		 * was set as well (then the application may have the old one back), and then the stream starts again */
		const uint32_t since = as != st ? st->since : 0;
		const int again = since & MS_SINCE_PLAY, same_data = again && !(since & MS_SINCE_DATA);
		const ms_stream *const in = same_data ? as : st;
		/* measured: after STOP the stream sounds one more period, fading out and advancing,
		 * then raises FINISHSTREAM and reads OFF, unless a Play takes the STOP back in time */
		/* measured: a release that runs while the envelope is bypassed is a STOP; a pause holds it */
		const int let_go = as->releasing && as->env_bypass && !as->paused;
		const int falling = (as->stop_pending || let_go) && (st->status & MS_ST_ON), stopping = falling && !again;
		/* measured: the first period after pause sounds, fading out, without advancing */
		const int pause_fade = as->paused && as->fade_out && (st->status & MS_ST_ON);
		const int adpcm = st->input_type == MS_IN_ADPCM;   /* staged as blocks; its voices read the decoded samples */
		const uint32_t fb = !adpcm ? ms_frame_bytes(st->input_type, st->channels) :
		                    st->channels > MS_ADPCM_CHANNELS ? 0 :
		                    ms_frame_bytes(MS_IN_PCM16_BE, st->channels);
		const int plays = (st->status & MS_ST_ON) && (!as->paused || pause_fade) && (st->buf[0] || st->fx_tail) && fb && as->pitch > 0 &&
		                  as->pitch <= MS_MAX_PITCH;   /* a pitch of 0 or above 4x stalls, as measured */
		if (ms_old_planned.stream != s) old_begin(st, s);
		/* measured: a PCM stream whose delay is not inside the period ends at once and silent */
		const int refused = plays && in->late && !pause_fade && (st->initial_offset < 0 || st->initial_offset >= (int32_t)frames);
		if (!plays || refused) {
			old_end(sys, 0);
			st->fade_out = 0;
			if (stopping || refused) {
				st->late = 0;
				st->stop_pending = 0;
				ms_stream_finish(sys, s);
			}
			ms_planned = NOT_STARTED;
			continue;
		}
		/* resampling by Pitch / output rate, 16.16: linear up to half rate, Catmull-Rom above
		 * (measured); the position below one input frame is carried across periods (measured) */
		const uint32_t step = step_of(as);
		/* The first period after Play begins with `wait` silent output samples: `lead` silent input frames are staged
		 * before the data, whole groups of them for CELL_MS_ADPCM, and the voice starts so far inside them that the
		 * first frame of the data is reached after exactly `wait` samples */
		const uint32_t wait = in->late && !pause_fade ? (uint32_t)st->initial_offset : 0;
		const uint32_t silent = adpcm ? (((wait * step + 0xFFFFu) >> 16) + MS_ADPCM_SAMPLES - 1u) / MS_ADPCM_SAMPLES : 0;
		const uint32_t lead = adpcm ? silent * MS_ADPCM_SAMPLES : (wait * step + 0xFFFFu) >> 16;
		const uint32_t phase = in->frac + (lead << 16) - wait * step;
		/* Measured: whatever changes (start, stop, pause, mute, bypass, any volume on the way
		 * to the output, the equaliser) crosses over within one period: the sound as it was
		 * falls while the sound as it is rises.  `fade_in` means that it was silent before.
		 * An equalised sound brings both halves with it (the window of its blocks; the
		 * renderer kept the falling one), so only the plain part is compared here. */
		const int ending = falling || pause_fade;
		const int audible = !ending && !(as->status & MS_ST_PRIO_MUTE);
		float mixed[MS_CHANNELS][MS_CHANNELS];
		const matrix_row *dry = audible && ms_stream_effective(as, ms_paths, ms_path_count, 0, mixed) ? (const matrix_row *)mixed : silence;
		const matrix_row *was = as->fade_in ? silence : as->dry_known ? (const matrix_row *)as->dry_played : dry;
		const int changed = dry != was && memcmp(dry, was, sizeof mixed) != 0;
		/* another sound since the last period (Play, SetFirstRead): it crosses over with equal volumes too, and what
		 * falls is the copy that the call has made; without one the old sound is cut */
		const uint32_t what = ms_old_planned.what;
		const ms_old *old = what & ~MS_OLD_CUT ? (const ms_old *)(const void *)ms_old_at(what & ~MS_OLD_CUT) : 0;
		if (old && (old->state != st->adpcm_state || old->channels != st->channels || old->input_type != st->input_type)) old = 0;
		/* the envelope: one value per 128-frame block */
		float gain[2 * MS_ENV_BLOCKS];   /* the second half: what the equaliser reads ahead */
		float release_after, env_after;
		env_gains(as, gain, 2 * MS_ENV_BLOCKS, &env_after, &release_after);
		/* measured: so does another envelope, a release that begins and the bypass.  The last period has left the gains
		 * that would have come now: when they are not these, the sound falls with them, whatever has changed them */
		_Static_assert(sizeof st->env_next == MS_ENV_BLOCKS * sizeof(float), "one gain for each block of a period");
		const int turned = as->dry_known && memcmp(gain, st->env_next, sizeof st->env_next) != 0;
		int falls = (changed || turned || old) && any(was) && (old || !what);
		const int sounds = any(dry);
		/* A bypassed or muted stream plays on (position, callbacks, status; measured): once it
		 * is silent it takes no voice and no staging. */
		const int chain = st->fx_on && !pause_fade;   /* its effects run, also when it is silent */
		const int chain_eq = chain && as->eq_wet && as->eq_bands && !ms_stream_time(sys, as);
		uint32_t plain = ms_planned == NOT_STARTED ? (uint32_t)(falls + sounds) : 0;
		int64_t planned = ms_planned != NOT_STARTED ? ms_planned : 0;
		int64_t set = audible ? ms_stream_next_eq(as, ms_paths, ms_path_count, planned) : -1;
		uint32_t voices_needed = plain ? plain : set >= 0 || chain || adpcm;   /* a silent one is decoded too: it needs its history */
		/* the frames the period touches, plus the next one the last frame interpolates toward */
		const uint32_t played = set >= 0 || chain ? frames + MS_EQ_LOOKAHEAD : frames;
		const uint32_t read_frames = frames_read(phase, step, played);
		/* staged: the previous frame (history), those frames, and one more for the cubic */
		const uint32_t groups = adpcm ? silent + copy_blocks(in, in->adpcm_at + read_frames + 1u - lead, 0, 0) : 0;
		const uint32_t bytes = adpcm ? ms_adpcm_bytes(groups, st->channels) : (read_frames + 2u) * fb;
		const uint32_t at = (used + 15u) & ~15u;
		const uint32_t old_at = (at + bytes + 15u) & ~15u;
		const uint32_t old_bytes = !old || !plain || !falls ? 0 : adpcm ? ms_adpcm_bytes(old->groups, old->channels) : old->bytes;
		uint32_t stage_end = old_bytes ? old_at + old_bytes : plain ? at + bytes : old_at + MS_EQ_BANDS * (uint32_t)sizeof(float);
		int fits = count + voices_needed <= max_voices && stage_end <= staging_cap;
		if (old_bytes && !fits && !count) {   /* not even alone: without the old sound */
			old = 0; falls = 0; plain = (uint32_t)sounds; voices_needed = plain ? plain : 1u;
			stage_end = plain ? at + bytes : old_at + MS_EQ_BANDS * (uint32_t)sizeof(float); fits = voices_needed <= max_voices && stage_end <= staging_cap;
		}
		/* No room: continue from this stream in the next batch.  Nothing of it has changed yet. */
		if (voices_needed && !fits && count) break;

		const uint64_t end = (uint64_t)phase + (uint64_t)step * frames;   /* phase after the period */
		uint32_t whole = (uint32_t)(end >> 16) - lead;   /* the frames of the data that it moves past */
		ms_adpcm *blocks = 0;
		ms_voice fresh;   /* what the stream's other voices are copied from when the first one is the old sound */
		if (voices_needed && fits) {   /* a voice larger than the whole area cannot be mixed (the caller sizes it for one) */
			if (adpcm) {
				blocks = (ms_adpcm *)(void *)(staging + at);
				stage_blocks(in, blocks, groups, silent);
			} else {
				if (wait) memset(staging + at, 0, (lead + 1u) * fb);
				else memcpy(staging + at, in->hist, fb);
				copy_ahead(in, 0, staging + at + (lead + 1u) * fb, bytes - (lead + 1u) * fb);
			}
			used = at + bytes;
			ms_voice *base = &voices[count];   /* the stream's first voice here; its others are copies */
			base->in_offset = at; base->in_frames = read_frames + 2u; base->phase = phase; base->step = step;
			base->input_type = st->input_type; base->channels = st->channels; base->adpcm = 0;
			if (adpcm) {   /* it starts inside the first group; the frame before that is there as well */
				base->adpcm = at + 1u; base->in_offset = at + ms_adpcm_pcm_at(groups, st->channels);
				base->in_frames += in->adpcm_at; base->phase += in->adpcm_at << 16;
				base->input_type = MS_IN_PCM16_BE;
			}
			base->target = MS_TARGET_OUTPUT; base->raw = 0;
			memcpy(base->gain, gain, sizeof base->gain);
			if (!plain && set < 0 && !chain) {   /* only decoded */
				memset(base->dry, 0, sizeof base->dry); base->in_frames = 0; base->fade = 0; base->eq_offset = 0;
				count++;
			}
			if (plain && falls) {   /* the sound as it was: from the copy when it is another one */
				fresh = *base; base = &fresh;
				ms_voice *v = &voices[count++];
				memcpy(v->gain, old ? old->gain : st->env_next, sizeof st->env_next);
				memcpy(v->dry, was, sizeof v->dry); v->fade = MS_FADE_OUT; v->eq_offset = 0;
				if (old) {
					memcpy(staging + old_at, old + 1, old->bytes);
					/* the history stays over the call, and may have come back from the worker only after it */
					if (adpcm) {
						ms_adpcm *const r = (ms_adpcm *)(void *)(staging + old_at);
						memcpy(r->hist, st->adpcm_hist, sizeof r->hist);
						r->groups = old->groups; r->channels = (uint32_t)old->channels;   /* what the room was measured for */
					}
					used = old_at + old_bytes;
					v->in_offset = old_at; v->in_frames = old->frames; v->phase = old->phase; v->step = old->step;
					if (adpcm) { v->adpcm = old_at + 1u; v->in_offset = old_at + ms_adpcm_pcm_at(old->groups, old->channels); }
				}
			}
			if (plain && sounds) {   /* and as it is */
				ms_voice *v = &voices[count++];
				if (v != base) *v = *base;
				memcpy(v->dry, dry, sizeof v->dry); v->fade = changed || turned || what ? MS_FADE_IN : 0; v->eq_offset = 0;
			}
			for (; set >= 0; planned = set, set = ms_stream_next_eq(as, ms_paths, ms_path_count, planned)) {
				const float *own = set & MS_EQ_OWN ? as->eq_bands : 0;
				const uint32_t eqs = MS_SET_EQS(set);
				uint32_t bands_at = eqs ? shared_at : 0;
				if (count >= max_voices) break;
				if (own || (eqs && shared != eqs)) {
					bands_at = (used + 15u) & ~15u;
					if (bands_at + MS_EQ_BANDS * (uint32_t)sizeof(float) > staging_cap) break;
					stage_bands(sys, (float *)(void *)(staging + bands_at), own, eqs);
					used = bands_at + MS_EQ_BANDS * (uint32_t)sizeof(float);
					if (!own) { shared = eqs; shared_at = bands_at; }
				}
				ms_voice *v = &voices[count++];
				if (v != base) *v = *base;
				v->target = MS_SET_TARGET(set); v->raw = v->target != MS_TARGET_OUTPUT && (sys->now.time_buses >> (v->target - 1) & 1u);
				v->fade = 0; v->eq_offset = bands_at;
				(void)ms_stream_effective(as, ms_paths, ms_path_count, set, v->dry);
			}
			if (set >= 0) { span_keep(st, as); ms_planned = planned; break; }   /* the rest in the next batch; nothing of the stream has changed yet */
			/* its effects come with its last piece, when the input is used up: if an earlier batch
			 * fails, they have not run and the stream is where it was */
			if (chain) {
				const uint32_t end_at = chain_eq ? ((used + 15u) & ~15u) + MS_EQ_BANDS * (uint32_t)sizeof(float) : used;
				if (count >= max_voices || end_at > staging_cap || !ms_fx_room()) { span_keep(st, as); ms_planned = planned; break; }
				const uint64_t left = st->fx_tail ? 0 : adpcm ? ms_adpcm_left(in) * fb : in->size[0] - in->offset;
				/* measured: 1 in the block whose first half has the last of the data, then 2, 3, ... */
				const int state = st->fx_tail ? st->fx_tail++ :
				                  (st->flags & MS_STREAM_AUTOCLOSE) && !ms_stream_queued(st) && left <= (uint64_t)whole * fb;
				ms_voice *v = &voices[count];
				if (v != base) *v = *base;
				v->target = MS_TARGET_CHAIN; v->fade = 0; v->eq_offset = 0;
				/* measured: the effects get silence in the period of the STOP, and what they make is still heard */
				if (falling) memset(v->gain, 0, sizeof v->gain);
				if (chain_eq) {
					v->eq_offset = (used + 15u) & ~15u;
					memcpy(staging + v->eq_offset, as->eq_bands, MS_EQ_BANDS * sizeof(float));
					used = v->eq_offset + MS_EQ_BANDS * (uint32_t)sizeof(float);
				}
				ms_fx_stream(sys, s, as, (int)count++, state, !(as->status & MS_ST_PRIO_MUTE), ms_paths, ms_path_count);
			}
		}
		ms_planned = NOT_STARTED;
		old_end(sys, 0);
		if (stopping) st->stop_pending = 0;
		if (as->fade_out || !st->paused) st->fade_out = 0;   /* a pause between two batches fades out in the next period */
		if (changed || as->fade_in || !as->dry_known) memcpy(st->dry_played, dry, sizeof st->dry_played);
		st->dry_known = 1;
		if (as->fade_in || !st->fade_in) st->fade_in = 0;    /* and what goes on again rises in it */
		if (pause_fade && !stopping) continue;   /* paused: the position and the envelope stay where they are */
		if (again) {
			memcpy(st->env_next, gain + MS_ENV_BLOCKS, sizeof st->env_next);
			if (!same_data) continue;   /* it starts at the new place, and only rises */
			/* the end of the period first, except that Play leaves no end to be told, then the place where Play begins */
			st->offset = in->offset; st->adpcm_at = in->adpcm_at; st->frac = (uint32_t)(end & 0xFFFFu);
			if (adpcm) {
				const uint32_t keep = ms_adpcm_consume(sys, s, whole, ms_stream_queued(st));
				if (blocks) { blocks->stream = s; blocks->state = st->adpcm_state; blocks->keep = silent + keep; }
			} else if (whole) {
				if (wait) memset(st->hist, 0, sizeof st->hist);
				copy_ahead(in, (whole - 1u) * fb, st->hist, fb);
				if (ms_stream_queued(st)) (void)ms_stream_consume(sys, s, whole * fb);
				else st->offset += whole * fb < st->size[0] - st->offset ? whole * fb : st->size[0] - st->offset;
			}
			ms_old_give(__atomic_exchange_n(&st->old.what, 0, __ATOMIC_ACQ_REL));   /* the old sound is that of the next period */
			ms_stream_keep(st);
			ms_stream_restart(st);
			continue;
		}
		const int same_env = !(since & MS_SINCE_ENV);   /* another one begins in the next period, and so does a release */
		if (same_env) { if (as->releasing == st->releasing) st->release_value = release_after; st->env_value = env_after; }
		memcpy(st->env_next, gain + MS_ENV_BLOCKS, sizeof st->env_next);
		/* advance the cursor by the whole frames this period moved past */
		st->late = 0;
		if (wait) memset(st->hist, 0, sizeof st->hist);
		if (whole && !adpcm) copy_ahead(st, (whole - 1u) * fb, st->hist, fb);   /* the last frame this period consumes */
		/* measured: STOP, or a release that reaches 0, ends the stream in this period.  Its sound goes
		 * on into the queued buffer, but a buffer that runs out in it raises no MOREDATA. */
		const int released = st->releasing && st->release_value <= 0.0f;
		const int ends = stopping || released;
		if (adpcm) {
			const uint32_t state = st->adpcm_state, keep = ms_adpcm_consume(sys, s, whole, !ends);
			if (blocks) { blocks->stream = s; blocks->state = state; blocks->keep = silent + keep; }
		} else if (ends) {
			const uint32_t left = st->size[0] > st->offset ? st->size[0] - st->offset : 0;
			st->offset += whole * fb < left ? whole * fb : left;
		} else {
			(void)ms_stream_consume(sys, s, whole * fb);
		}
		if (ends) { ms_stream_finish(sys, s); st->releasing = 0; st->env_value = 0.0f; }   /* measured: the last value stays when the data runs out */
		if (st->status & MS_ST_ON) st->frac = (uint32_t)(end & 0xFFFFu);
		else { st->frac = 0; memset(st->hist, 0, sizeof st->hist); }   /* at its end: Play starts it again (measured) */
		if (st->env_on && same_env) st->env_time += frames;
		if (st->status != MS_ST_CLOSED) ms_stream_mixed(sys, s);
	}
	*next = s;
	*staging_used = used;
	return count;
}

/* The histories that a decoded batch brings back, for the streams that are still as they were planned. */
static void take_histories(ms_system *sys, const ms_voice *voices, uint32_t count, const uint8_t *staging)
{
	for (uint32_t i = 0; i < count; i++) {
		if (!voices[i].adpcm) continue;
		const ms_adpcm *r = (const ms_adpcm *)(const void *)(staging + MS_ADPCM_AT(&voices[i]));
		if (r->stream < 0 || r->stream >= sys->config.streams) continue;
		ms_stream *st = &sys->streams[r->stream];
		if (st->adpcm_state == r->state) memcpy(st->adpcm_hist, r->next, sizeof st->adpcm_hist);
	}
}

/* ---- both ------------------------------------------------------------------ */

static ms_voice ms_voices[64];
static uint8_t ms_stage[MS_STAGE_BYTES] __attribute__((aligned(16)));

int ms_signal_period(ms_system *sys, uint32_t frames, ms_voice *voices, uint32_t max_voices, uint8_t *staging,
                     uint32_t staging_cap, ms_batch_fn render, void *ctx)
{
	static int failed;   /* the last period stopped at a batch */
	int next = 0, batch = failed ? MS_BATCH_RESTART : MS_BATCH_FIRST, final;
	ms_lock();
	old_end(sys, 1); ms_planned = NOT_STARTED;   /* a plan that a failed batch left */
	do {
		uint32_t used = 0;
		const uint32_t n = ms_plan_period(sys, frames, &next, voices, max_voices, staging, staging_cap, &used);
		final = next >= sys->config.streams;
		if (sys->fx_ready) ms_fx_close(sys, final);
		failed = 1;
		sys->fx_busy = sys->fx_ready;   /* also without a chain: the worker fetches the pages first */
		ms_unlock();   /* the calls of other threads need not wait for the SPU */
		const int rc = render(ctx, n, used, batch, final);
		ms_lock();
		sys->fx_busy = 0;
		if (rc != 0) {
			/* its streams have moved on, and nobody has decoded what they passed */
			ms_adpcm_batch(voices, n, staging);
			take_histories(sys, voices, n, staging);
			old_end(sys, 1); ms_planned = NOT_STARTED;
			if (sys->fx_ready) { ms_fx_failed(sys); ms_fx_end(sys); }
			ms_unlock();
			return -1;
		}
		failed = 0;
		take_histories(sys, voices, n, staging);
		if (sys->fx_ready) ms_fx_done(sys, sys->fx_alive);
		batch = MS_BATCH_MORE;
	} while (!final);
	if (sys->fx_ready) ms_fx_end(sys);
	ms_unlock();
	return 0;
}

struct ms_ppu_render { float *out; uint32_t frames; };

static int ppu_render(void *ctx, uint32_t count, uint32_t staged, int batch, int final)
{
	const struct ms_ppu_render *r = ctx;
	(void)staged; (void)final;
	ms_adpcm_batch(ms_voices, count, ms_stage);
	ms_render_period(ms_voices, count, ms_stage, r->out, r->frames, batch);
	return 0;
}

void ms_mix_period(ms_system *sys, float *out, uint32_t frames)
{
	struct ms_ppu_render r = { out, frames };
	(void)ms_signal_period(sys, frames, ms_voices, sizeof ms_voices / sizeof ms_voices[0], ms_stage, sizeof ms_stage,
	                       ppu_render, &r);
}
