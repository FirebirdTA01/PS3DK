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

/* the buses' transfers for the period being planned (computed by its first batch) */
static float ms_transfer[MS_MAX_SUBS + 1][MS_CHANNELS][MS_CHANNELS];

uint32_t ms_plan_period(ms_system *sys, uint32_t frames, int *next, ms_voice *voices, uint32_t max_voices,
                        uint8_t *staging, uint32_t staging_cap, uint32_t *staging_used)
{
	uint32_t count = 0, used = 0;
	*staging_used = 0;
	if (sys->paused) { *next = sys->config.streams; return 0; }
	int s = *next;
	if (s == 0) {
		ms_bus_transfer(sys, ms_transfer);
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
		/* resampling by Pitch / output rate, 16.16: linear up to half rate, Catmull-Rom above
		 * (measured); the position below one input frame is carried across periods (measured) */
		const uint32_t step = plays ? (uint32_t)(((uint64_t)(uint32_t)st->pitch << 16) / MS_OUTPUT_RATE) : 0;
		/* The equaliser works on overlapping blocks whose window is the same curve as the
		 * fades.  An equalised stream therefore starts without a fade of its own and ends
		 * with the half block the renderer kept; switching crosses over between the two. */
		const int ending = stopping || pause_fade;
		const int eq_before = st->eq_playing && !st->fade_in;
		const int eq_now = st->eq_dry && st->eq_bands && !ending;
		/* A dry-bypassed stream plays on (position, callbacks, status) without a dry
		 * contribution, and a priority-muted one advances (measured): they take no voice and
		 * no staging.  Nor does an equalised stream that ends: the kept half block is its end. */
		const int voiced = plays && !st->bypass_dry && !(st->status & MS_ST_PRIO_MUTE) && !(ending && eq_before);
		/* the frames the period touches, plus the next one the last frame interpolates toward */
		const uint32_t played = eq_now ? frames + MS_EQ_LOOKAHEAD : frames;
		const uint32_t read_frames = (uint32_t)(((uint64_t)st->frac + (uint64_t)step * (played - 1u)) >> 16) + 2u;
		/* staged: the previous frame (history), those frames, and one more for the cubic */
		const uint32_t bytes = (read_frames + 2u) * fb;
		const uint32_t at = (used + 15u) & ~15u, bands_at = (at + bytes + 15u) & ~15u;
		const uint32_t stage_end = eq_now ? bands_at + MS_EQ_BANDS * (uint32_t)sizeof(float) : at + bytes;
		const int fits = count < max_voices && stage_end <= staging_cap;
		/* No room: continue from this stream in the next batch.  Nothing of it has changed yet. */
		if (voiced && !fits && count) break;

		if (stopping) st->stop_pending = 0;
		st->fade_out = 0;
		if (!plays) {
			if (stopping) {
				ms_event_push(sys, s, MS_CB_FINISHSTREAM, st->buf[0], (int)st->size[0]);
				st->status = MS_ST_OFF;
			}
			continue;
		}
		/* the envelope: one value per 128-frame block; bypassed, it advances without effect */
		float gain[2 * MS_ENV_BLOCKS];   /* the second half: what the equaliser reads ahead */
		float release = st->release_value;
		for (int k = 0; k < 2 * MS_ENV_BLOCKS; k++) {
			float e;
			if (st->releasing) {
				/* full scale per ReleaseRate ms, stepped once per block (held while paused) */
				if (!pause_fade) release -= (float)MS_ENV_BLOCK * 1000.0f / (float)MS_OUTPUT_RATE / (float)st->env_release_ms;
				if (release < 0.0f) release = 0.0f;
				e = release;
				if (k < MS_ENV_BLOCKS) st->release_value = release;
			} else {
				e = st->env_on ? ms_env_value(st, st->env_time + (uint32_t)k * MS_ENV_BLOCK) : 1.0f;
			}
			gain[k] = st->env_on && !st->env_bypass ? e : 1.0f;
			if (st->env_on && k < MS_ENV_BLOCKS) st->env_value = e;
		}
		const int fade = ending ? MS_FADE_OUT : st->fade_in || eq_before ? MS_FADE_IN : 0;
		const int eq_start = eq_now && !st->eq_playing && !st->fade_in;
		st->fade_in = 0;
		const uint64_t end = (uint64_t)st->frac + (uint64_t)step * frames;   /* phase after the period */
		if (voiced && fits) {   /* a voice larger than the whole area cannot be mixed (the caller sizes it for one) */
			memcpy(staging + at, st->hist, fb);
			copy_ahead(st, staging + at + fb, bytes - fb);
			ms_voice *v = &voices[count++];
			v->in_offset = at; v->in_frames = read_frames + 2u; v->phase = st->frac; v->step = step;
			v->input_type = st->input_type; v->channels = st->channels;
			ms_stream_effective_dry(st, sys->config.subs + 1, (const float (*)[MS_CHANNELS][MS_CHANNELS])ms_transfer, v->dry);
			memcpy(v->gain, gain, sizeof v->gain);
			v->fade = fade;
			v->eq_offset = eq_now ? bands_at : 0;
			v->eq_start = eq_start;
			if (eq_now) memcpy(staging + bands_at, st->eq_bands, MS_EQ_BANDS * sizeof(float));
			used = stage_end;
		}
		st->eq_playing = eq_now;
		if (pause_fade) continue;   /* paused: the position and the envelope stay where they are */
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
	int next = 0, batch = 0, final;
	do {
		uint32_t used = 0;
		const uint32_t n = ms_plan_period(sys, frames, &next, voices, max_voices, staging, staging_cap, &used);
		final = next >= sys->config.streams;
		if (render(ctx, n, used, batch++ > 0, final) != 0) return -1;
	} while (!final);
	return 0;
}

struct ms_ppu_render { float *out; uint32_t frames; };

static int ppu_render(void *ctx, uint32_t count, uint32_t staged, int accumulate, int final)
{
	const struct ms_ppu_render *r = ctx;
	(void)staged; (void)final;
	ms_render_period(ms_voices, count, ms_stage, r->out, r->frames, accumulate);
	return 0;
}

void ms_mix_period(ms_system *sys, float *out, uint32_t frames)
{
	struct ms_ppu_render r = { out, frames };
	(void)ms_signal_period(sys, frames, ms_voices, sizeof ms_voices / sizeof ms_voices[0], ms_stage, sizeof ms_stage,
	                       ppu_render, &r);
}
