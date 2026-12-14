/* libmstream render half (see ms_voice.h): portable C, built for the PPU, the SPU worker and the host tests. */
#include <string.h>
#include "ms_voice.h"

uint32_t ms_frame_bytes(int input_type, int channels)
{
	if (channels < 1 || channels > MS_CHANNELS) return 0;
	switch (input_type) {
	case MS_IN_PCM16_BE: case MS_IN_PCM16_LE: return 2u * (uint32_t)channels;
	case MS_IN_FLOAT32: return 4u * (uint32_t)channels;
	default: return 0;
	}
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

/* The fade a stream gets over its first period after play or resume (measured):
 * 0.04 + 0.92 x (1 - cos(pi f / 512)) / 2; the fade-out after pause or STOP is its
 * mirror, 0.04 + 0.92 x (1 + cos(pi f / 512)) / 2.  cos and sin of f pi / 512 are stepped
 * by a rotation, so the SPU needs no libm. */
#define MS_FADE_COS 0.99998117528260111764f   /* cos(pi / 512) */
#define MS_FADE_SIN 0.00613588464915447536f   /* sin(pi / 512) */

void ms_render_period(const ms_voice *voices, uint32_t count, const uint8_t *staging, float *out, uint32_t frames,
                      int accumulate)
{
	if (!accumulate) memset(out, 0, sizeof(float) * (size_t)frames * MS_CHANNELS);
	for (uint32_t i = 0; i < count; i++) {
		const ms_voice *v = &voices[i];
		const uint8_t *in = staging + v->in_offset;
		uint64_t phase = v->phase;
		float fc = 1.0f, fs = 0.0f;   /* cos / sin of f pi / 512 */
		for (uint32_t f = 0; f < frames; f++, phase += v->step) {
			/* staged frame 0 is the stream's previous frame: the cursor frame is 1 */
			const uint32_t src = (uint32_t)(phase >> 16) + 1u;
			if (src >= v->in_frames) break;
			const uint32_t last = v->in_frames - 1u;
			const uint32_t nxt = src + 1u <= last ? src + 1u : last;
			const uint32_t nx2 = src + 2u <= last ? src + 2u : last;
			const int cubic = v->step > 0x8000u;   /* measured: linear up to half rate, Catmull-Rom above */
			const float t = (float)(uint32_t)(phase & 0xFFFFu) * (1.0f / 65536.0f);
			const uint32_t blk = f / MS_ENV_BLOCK;
			float g = v->gain[blk < MS_ENV_BLOCKS ? blk : MS_ENV_BLOCKS - 1];
			if (v->fade) {
				g *= 0.04f + 0.46f * (v->fade == MS_FADE_IN ? 1.0f - fc : 1.0f + fc);
				const float nc = fc * MS_FADE_COS - fs * MS_FADE_SIN;
				fs = fs * MS_FADE_COS + fc * MS_FADE_SIN;
				fc = nc;
			}
			for (int ch = 0; ch < v->channels; ch++) {
				const float a = sample_at(in, v->input_type, v->channels, src, ch);
				float s = a;
				if (t != 0.0f) {
					const float b = sample_at(in, v->input_type, v->channels, nxt, ch);
					if (cubic) {
						const float p0 = sample_at(in, v->input_type, v->channels, src - 1u, ch);
						const float p3 = sample_at(in, v->input_type, v->channels, nx2, ch);
						s = a + 0.5f * t * ((b - p0) + t * ((2.0f * p0 - 5.0f * a + 4.0f * b - p3) +
						                                   t * (3.0f * (a - b) + p3 - p0)));
					} else {
						s = a + (b - a) * t;
					}
				}
				for (int sp = 0; sp < MS_CHANNELS; sp++)
					out[(size_t)f * MS_CHANNELS + sp] += s * g * v->dry[ch][sp];
			}
		}
	}
}
