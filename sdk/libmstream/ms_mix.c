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

/* One sample of channel `ch` of frame `f` from `p` (explicit byte order: the
 * same code is right on a big-endian PPU/SPU and a little-endian host). */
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

void ms_mix_period(ms_system *sys, float *out, uint32_t frames)
{
	memset(out, 0, sizeof(float) * (size_t)frames * MS_CHANNELS);
	if (sys->paused) return;
	for (int s = 0; s < sys->config.streams; s++) {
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
		/* Resampling by Pitch / output rate in 16.16 fixed point, nearest frame
		 * (PENDING: interpolation).  The position below one input frame is
		 * carried across periods (measured: 44.1 kHz reads 470 then 940 frames,
		 * floor of the running total, over two 512-frame periods). */
		const uint64_t step = ((uint64_t)(uint32_t)st->pitch << 16) / MS_OUTPUT_RATE;
		uint64_t phase = st->frac;          /* below one frame, from the last period */
		uint32_t taken = 0;                 /* whole input frames consumed so far this period */
		for (uint32_t f = 0; f < frames && st->buf[0]; f++) {
			const uint32_t want = (uint32_t)(phase >> 16);   /* frames past the period's start */
			while (st->buf[0] && want > taken) {
				/* advance the cursor frame by frame; a buffer end queues its callback */
				ms_stream_consume(sys, s, fb);
				taken++;
			}
			if (!st->buf[0]) break;
			const uint32_t local = st->offset / fb;
			for (int ch = 0; ch < st->channels; ch++) {
				const float v = sample_at(st->buf[0], st->input_type, st->channels, local, ch);
				for (int sp = 0; sp < MS_CHANNELS; sp++)
					out[(size_t)f * MS_CHANNELS + sp] += v * st->dry[ch][sp];
			}
			phase += step;
		}
		/* consume up to where this period ended and keep the remainder */
		const uint32_t end = (uint32_t)(phase >> 16);
		while (st->buf[0] && end > taken) { ms_stream_consume(sys, s, fb); taken++; }
		st->frac = (uint32_t)(phase & 0xFFFFu);
		if (st->status != MS_ST_CLOSED) ms_stream_mixed(sys, s);
	}
}
