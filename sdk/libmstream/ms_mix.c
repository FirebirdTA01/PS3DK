/* libmstream mixer (see ms_mix.h). */
#include <string.h>
#include "ms_mix.h"

uint32_t ms_frame_bytes(int input_type, int channels)
{
	if (channels < 1 || channels > MS_CHANNELS) return 0;
	switch (input_type) {
	case MS_IN_PCM16_BE: case MS_IN_PCM16_LE: return 2u * (uint32_t)channels;
	case MS_IN_FLOAT32: return 4u * (uint32_t)channels;
	default: return 0;
	}
}

/* ---- plan (PPU) ------------------------------------------------------------ */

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

uint32_t ms_plan_period(ms_system *sys, uint32_t frames, int *next, ms_voice *voices, uint32_t max_voices,
                        uint8_t *staging, uint32_t staging_cap, uint32_t *staging_used)
{
	uint32_t count = 0, used = 0;
	*staging_used = 0;
	if (sys->paused) { *next = sys->config.streams; return 0; }
	int s = *next;
	for (; s < sys->config.streams; s++) {
		ms_stream *st = &sys->streams[s];
		if (st->stop_pending && (st->status & MS_ST_ON)) {
			/* measured: a stopped stream raises FINISHSTREAM with its buffer size and reads OFF */
			ms_event_push(sys, s, MS_CB_FINISHSTREAM, st->buf[0], (int)st->size[0]);
			st->status = MS_ST_OFF;
			st->stop_pending = 0;
			continue;
		}
		if (!(st->status & MS_ST_ON) || st->paused || st->bypass_dry || !st->buf[0]) continue;
		const uint32_t fb = ms_frame_bytes(st->input_type, st->channels);
		if (!fb || st->pitch <= 0) continue;
		if (count == max_voices) break;   /* continue from this stream in the next batch */
		/* nearest-frame resampling by Pitch / output rate, 16.16 (PENDING: interpolation);
		 * the position below one input frame is carried across periods (measured) */
		const uint32_t step = (uint32_t)(((uint64_t)(uint32_t)st->pitch << 16) / MS_OUTPUT_RATE);
		const uint64_t end = (uint64_t)st->frac + (uint64_t)step * frames;   /* phase after the period */
		const uint32_t read_frames = (uint32_t)((uint64_t)st->frac + (uint64_t)step * (frames - 1u)) / 65536u + 1u;
		const uint32_t bytes = read_frames * fb;
		const uint32_t at = (used + 15u) & ~15u;
		if (at + bytes > staging_cap) {
			if (count == 0) continue;   /* larger than the whole area: cannot be mixed (the caller sizes it for one voice) */
			break;                               /* continue from this stream in the next batch */
		}
		copy_ahead(st, staging + at, bytes);
		ms_voice *v = &voices[count++];
		v->in_offset = at; v->in_frames = read_frames; v->phase = st->frac; v->step = step;
		v->input_type = st->input_type; v->channels = st->channels;
		memcpy(v->dry, st->dry, sizeof v->dry);
		used = at + bytes;
		/* advance the cursor by the whole frames this period moved past */
		uint32_t whole = (uint32_t)(end >> 16);
		while (whole-- && st->buf[0]) ms_stream_consume(sys, s, fb);
		st->frac = (uint32_t)(end & 0xFFFFu);
		if (st->status != MS_ST_CLOSED) ms_stream_mixed(sys, s);
	}
	*next = s;
	*staging_used = used;
	return count;
}

/* ---- render (portable math: PPU, SPU, host) --------------------------------- */

/* One sample of channel `ch` of frame `f` (explicit byte order: right on the
 * big-endian PPU/SPU and on a little-endian host). */
static float sample_at(const uint8_t *p, int type, int channels, uint32_t f, int ch)
{
	const uint8_t *q = p + (size_t)f * ms_frame_bytes(type, channels);
	if (type == MS_IN_PCM16_BE) {
		q += 2 * ch;
		return (float)(int16_t)(uint16_t)((q[0] << 8) | q[1]) * (1.0f / 32768.0f);
	}
	if (type == MS_IN_PCM16_LE) {
		q += 2 * ch;
		return (float)(int16_t)(uint16_t)((q[1] << 8) | q[0]) * (1.0f / 32768.0f);
	}
	q += 4 * ch;
	union { uint32_t u; float f; } v;
	v.u = ((uint32_t)q[0] << 24) | ((uint32_t)q[1] << 16) | ((uint32_t)q[2] << 8) | q[3];   /* big-endian float */
	return v.f;
}

void ms_render_period(const ms_voice *voices, uint32_t count, const uint8_t *staging, float *out, uint32_t frames,
                      int accumulate)
{
	if (!accumulate) memset(out, 0, sizeof(float) * (size_t)frames * MS_CHANNELS);
	for (uint32_t i = 0; i < count; i++) {
		const ms_voice *v = &voices[i];
		const uint8_t *in = staging + v->in_offset;
		uint64_t phase = v->phase;
		for (uint32_t f = 0; f < frames; f++, phase += v->step) {
			const uint32_t src = (uint32_t)(phase >> 16);
			if (src >= v->in_frames) break;
			for (int ch = 0; ch < v->channels; ch++) {
				const float s = sample_at(in, v->input_type, v->channels, src, ch);
				for (int sp = 0; sp < MS_CHANNELS; sp++)
					out[(size_t)f * MS_CHANNELS + sp] += s * v->dry[ch][sp];
			}
		}
	}
}

/* ---- both ------------------------------------------------------------------ */

/* One batch's staging: one 8-channel float voice at 4x pitch needs
 * 2049 frames * 32 bytes = 65568 bytes, so 128 KiB always fits one voice. */
#define MS_STAGE_BYTES (128u * 1024u)
static ms_voice ms_voices[64];
static uint8_t ms_stage[MS_STAGE_BYTES] __attribute__((aligned(16)));

void ms_mix_period(ms_system *sys, float *out, uint32_t frames)
{
	int next = 0, batch = 0;
	do {
		uint32_t used = 0;
		const uint32_t n = ms_plan_period(sys, frames, &next, ms_voices, sizeof ms_voices / sizeof ms_voices[0],
		                                  ms_stage, sizeof ms_stage, &used);
		ms_render_period(ms_voices, n, ms_stage, out, frames, batch++ > 0);
	} while (next < sys->config.streams);
}
