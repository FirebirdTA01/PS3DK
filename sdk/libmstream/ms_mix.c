/* libmstream mixer (see ms_mix.h). */
#include <string.h>
#include "ms_fft.h"
#include "ms_mix.h"

/* ---- plan (PPU) ------------------------------------------------------------ */

/* Frame `k` ahead of the stream's cursor (crossing into the queued buffer), or
 * silence past its data. */
static void peek_frame(const ms_stream *st, uint32_t k, uint8_t *dst, uint32_t fb)
{
	uint32_t at = st->offset + k * fb;
	if (st->buf[0] && at + fb <= st->size[0]) { memcpy(dst, st->buf[0] + at, fb); return; }
	at -= st->buf[0] ? st->size[0] : 0;
	if (st->buf[1] && at + fb <= st->size[1]) { memcpy(dst, st->buf[1] + at, fb); return; }
	memset(dst, 0, fb);
}

/* Copy `bytes` of the stream's input from its cursor (crossing into the queued
 * buffer) to dst, zero-filling past the end of its data; does not consume. */
static void copy_ahead(const ms_stream *st, uint8_t *dst, uint32_t bytes)
{
	uint32_t done = 0;
	const uint8_t *b = st->buf[0];
	uint32_t at = st->offset, size = st->size[0];
	int second = 0;
	while (done < bytes && b) {
		const uint32_t avail = size > at ? size - at : 0;
		const uint32_t take = bytes - done < avail ? bytes - done : avail;
		memcpy(dst + done, b + at, take);
		done += take;
		if (done < bytes) {
			if (second || !st->buf[1]) break;
			b = st->buf[1]; size = st->size[1]; at = 0; second = 1;
		}
	}
	if (done < bytes) memset(dst + done, 0, bytes - done);
}

/* the buses' paths for the period being planned (computed by its first batch) */
static ms_path ms_paths[MS_MAX_PATHS];
static int ms_path_count;

/* A stream's filtered parts may go on in the next batch: the last set of equalised buses
 * already planned for it (-1: only its plain part). */
#define NOT_STARTED (-2)
static int64_t ms_planned = NOT_STARTED;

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
		const float *e = sys->bus_eq_bands[b];
		if (first) memcpy(dst, e, MS_EQ_BANDS * sizeof(float));
		else for (int i = 0; i < MS_EQ_BANDS; i++) dst[i] *= e[i];
		first = 0;
	}
}

uint32_t ms_plan_period(ms_system *sys, uint32_t frames, int *next, ms_voice *voices, uint32_t max_voices,
                        uint8_t *staging, uint32_t staging_cap, uint32_t *staging_used)
{
	uint32_t count = 0, used = 0, shared_at = 0;
	int64_t shared = -1;   /* the buses' set whose factors are staged at shared_at in this batch */
	*staging_used = 0;
	if (sys->paused) { *next = sys->config.streams; return 0; }
	int s = *next;
	if (s == 0 && ms_planned == NOT_STARTED) {
		ms_path_count = ms_bus_paths(sys, ms_paths);
		ms_priority_update(sys);
	}
	for (; s < sys->config.streams; s++) {
		ms_stream *st = &sys->streams[s];
		/* measured: after STOP the stream sounds one more period, fading out and advancing,
		 * then raises FINISHSTREAM with its buffer size and reads OFF */
		const int stopping = st->stop_pending && (st->status & MS_ST_ON);
		/* measured: the first period after pause sounds, fading out, without advancing */
		const int pause_fade = st->paused && st->fade_out && (st->status & MS_ST_ON);
		const uint32_t fb = ms_frame_bytes(st->input_type, st->channels);
		const int plays = (st->status & MS_ST_ON) && (!st->paused || pause_fade) && st->buf[0] && fb && st->pitch > 0 &&
		                  st->pitch <= MS_MAX_PITCH;   /* a pitch of 0 or above 4x stalls, as measured */
		if (!plays) {
			st->fade_out = 0;
			if (stopping) {
				st->stop_pending = 0;
				ms_event_push(sys, s, MS_CB_FINISHSTREAM, st->buf[0], (int)st->size[0]);
				st->status = MS_ST_OFF;
			}
			ms_planned = NOT_STARTED;
			continue;
		}
		/* resampling by Pitch / output rate, 16.16: linear up to half rate, Catmull-Rom above
		 * (measured); the position below one input frame is carried across periods (measured) */
		const uint32_t step = (uint32_t)(((uint64_t)(uint32_t)st->pitch << 16) / MS_OUTPUT_RATE);
		/* Measured: whatever changes (start, stop, pause, mute, bypass, any volume on the way
		 * to the output, the equaliser) crosses over within one period: the sound as it was
		 * falls while the sound as it is rises.  `fade_in` means that it was silent before.
		 * An equalised sound brings both halves with it (the window of its blocks; the
		 * renderer kept the falling one), so only the plain part is compared here. */
		const int ending = stopping || pause_fade;
		const int audible = !ending && !st->bypass_dry && !(st->status & MS_ST_PRIO_MUTE);
		const float *own = audible && st->eq_dry ? st->eq_bands : 0;
		float mixed[MS_CHANNELS][MS_CHANNELS];
		if (audible && !own) ms_stream_effective_dry(st, ms_paths, ms_path_count, 0, mixed);
		const matrix_row *dry = audible && !own ? (const matrix_row *)mixed : silence;
		const matrix_row *was = st->fade_in ? silence : st->dry_known ? (const matrix_row *)st->dry_played : dry;
		const int changed = dry != was && memcmp(dry, was, sizeof mixed) != 0;
		const int falls = changed && any(was), sounds = any(dry);
		/* A bypassed or muted stream plays on (position, callbacks, status; measured): once it
		 * is silent it takes no voice and no staging. */
		const uint32_t plain = ms_planned == NOT_STARTED ? (uint32_t)(falls + sounds) : 0;
		int64_t planned = ms_planned != NOT_STARTED ? ms_planned : own ? -1 : 0;
		int64_t set = audible ? ms_stream_next_eq(st, ms_paths, ms_path_count, planned) : -1;
		const uint32_t voices_needed = plain ? plain : set >= 0;
		/* the frames the period touches, plus the next one the last frame interpolates toward */
		const uint32_t played = set >= 0 ? frames + MS_EQ_LOOKAHEAD : frames;
		const uint32_t read_frames = (uint32_t)(((uint64_t)st->frac + (uint64_t)step * (played - 1u)) >> 16) + 2u;
		/* staged: the previous frame (history), those frames, and one more for the cubic */
		const uint32_t bytes = (read_frames + 2u) * fb;
		const uint32_t at = (used + 15u) & ~15u;
		const uint32_t stage_end = plain ? at + bytes : ((at + bytes + 15u) & ~15u) + MS_EQ_BANDS * (uint32_t)sizeof(float);
		const int fits = count + voices_needed <= max_voices && stage_end <= staging_cap;
		/* No room: continue from this stream in the next batch.  Nothing of it has changed yet. */
		if (voices_needed && !fits && count) break;

		/* the envelope: one value per 128-frame block; bypassed, it advances without effect */
		float gain[2 * MS_ENV_BLOCKS];   /* the second half: what the equaliser reads ahead */
		float release = st->release_value, release_after = release, env_after = st->env_value;
		for (int k = 0; k < 2 * MS_ENV_BLOCKS; k++) {
			float e;
			if (st->releasing) {
				/* full scale per ReleaseRate ms, stepped once per block (held while paused) */
				if (!pause_fade) release -= (float)MS_ENV_BLOCK * 1000.0f / (float)MS_OUTPUT_RATE / (float)st->env_release_ms;
				if (release < 0.0f) release = 0.0f;
				e = release;
				if (k < MS_ENV_BLOCKS) release_after = release;
			} else {
				e = st->env_on ? ms_env_value(st, st->env_time + (uint32_t)k * MS_ENV_BLOCK) : 1.0f;
			}
			gain[k] = st->env_on && !st->env_bypass ? e : 1.0f;
			if (st->env_on && k < MS_ENV_BLOCKS) env_after = e;
		}
		const uint64_t end = (uint64_t)st->frac + (uint64_t)step * frames;   /* phase after the period */
		if (voices_needed && fits) {   /* a voice larger than the whole area cannot be mixed (the caller sizes it for one) */
			memcpy(staging + at, st->hist, fb);
			copy_ahead(st, staging + at + fb, bytes - fb);
			used = at + bytes;
			ms_voice *base = &voices[count];   /* the stream's first voice here; its others are copies */
			base->in_offset = at; base->in_frames = read_frames + 2u; base->phase = st->frac; base->step = step;
			base->input_type = st->input_type; base->channels = st->channels;
			memcpy(base->gain, gain, sizeof base->gain);
			if (plain && falls) {   /* the sound as it was */
				memcpy(base->dry, was, sizeof base->dry); base->fade = MS_FADE_OUT; base->eq_offset = 0;
				count++;
			}
			if (plain && sounds) {   /* and as it is */
				ms_voice *v = &voices[count++];
				if (v != base) *v = *base;
				memcpy(v->dry, dry, sizeof v->dry); v->fade = changed ? MS_FADE_IN : 0; v->eq_offset = 0;
			}
			for (; set >= 0; planned = set, set = ms_stream_next_eq(st, ms_paths, ms_path_count, planned)) {
				uint32_t bands_at = shared_at;
				if (count >= max_voices) break;
				if (own || shared != set) {
					bands_at = (used + 15u) & ~15u;
					if (bands_at + MS_EQ_BANDS * (uint32_t)sizeof(float) > staging_cap) break;
					stage_bands(sys, (float *)(void *)(staging + bands_at), own, (uint32_t)set);
					used = bands_at + MS_EQ_BANDS * (uint32_t)sizeof(float);
					if (!own) { shared = set; shared_at = bands_at; }
				}
				ms_voice *v = &voices[count++];
				if (v != base) *v = *base;
				v->fade = 0; v->eq_offset = bands_at;
				ms_stream_effective_dry(st, ms_paths, ms_path_count, (uint32_t)set, v->dry);
			}
			if (set >= 0) { ms_planned = planned; break; }   /* the rest in the next batch; nothing of the stream has changed yet */
		}
		ms_planned = NOT_STARTED;
		if (stopping) st->stop_pending = 0;
		st->fade_out = 0;
		st->release_value = release_after;
		st->env_value = env_after;
		if (changed || st->fade_in || !st->dry_known) memcpy(st->dry_played, dry, sizeof st->dry_played);
		st->dry_known = 1;
		st->fade_in = 0;
		if (pause_fade && !stopping) continue;   /* paused: the position and the envelope stay where they are */
		/* advance the cursor by the whole frames this period moved past */
		uint32_t whole = (uint32_t)(end >> 16);
		if (whole) peek_frame(st, whole - 1u, st->hist, fb);   /* the last frame this period consumes */
		while (whole-- && st->buf[0]) ms_stream_consume(sys, s, fb);
		st->frac = (uint32_t)(end & 0xFFFFu);
		if (st->env_on) st->env_time += frames;
		/* measured: a release that reaches 0 stops the stream in that period */
		if (st->releasing && st->release_value <= 0.0f && (st->status & MS_ST_ON)) {
			ms_event_push(sys, s, MS_CB_FINISHSTREAM, st->buf[0], (int)st->size[0]);
			st->status = MS_ST_OFF;
			st->releasing = 0;
		}
		if (stopping && (st->status & MS_ST_ON)) {
			ms_event_push(sys, s, MS_CB_FINISHSTREAM, st->buf[0], (int)st->size[0]);
			st->status = MS_ST_OFF;
		}
		if (st->status != MS_ST_CLOSED) ms_stream_mixed(sys, s);
	}
	*next = s;
	*staging_used = used;
	return count;
}

/* ---- both ------------------------------------------------------------------ */

static ms_voice ms_voices[64];
static uint8_t ms_stage[MS_STAGE_BYTES] __attribute__((aligned(16)));

int ms_signal_period(ms_system *sys, uint32_t frames, ms_voice *voices, uint32_t max_voices, uint8_t *staging,
                     uint32_t staging_cap, ms_batch_fn render, void *ctx)
{
	static int failed;   /* the last period stopped at a batch */
	int next = 0, batch = failed ? MS_BATCH_RESTART : MS_BATCH_FIRST, final;
	ms_planned = NOT_STARTED;
	do {
		uint32_t used = 0;
		const uint32_t n = ms_plan_period(sys, frames, &next, voices, max_voices, staging, staging_cap, &used);
		final = next >= sys->config.streams;
		failed = 1;
		if (render(ctx, n, used, batch, final) != 0) return -1;
		failed = 0;
		batch = MS_BATCH_MORE;
	} while (!final);
	return 0;
}

struct ms_ppu_render { float *out; uint32_t frames; };

static int ppu_render(void *ctx, uint32_t count, uint32_t staged, int batch, int final)
{
	const struct ms_ppu_render *r = ctx;
	(void)staged; (void)final;
	ms_render_period(ms_voices, count, ms_stage, r->out, r->frames, batch);
	return 0;
}

void ms_mix_period(ms_system *sys, float *out, uint32_t frames)
{
	struct ms_ppu_render r = { out, frames };
	(void)ms_signal_period(sys, frames, ms_voices, sizeof ms_voices / sizeof ms_voices[0], ms_stage, sizeof ms_stage,
	                       ppu_render, &r);
}
