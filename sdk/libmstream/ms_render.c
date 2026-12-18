/* libmstream render half (see ms_voice.h): portable C, built for the PPU, the SPU worker and the host tests. */
#include <string.h>
#ifdef __SPU__
#include <spu_intrinsics.h>
#endif
#include "ms_fft.h"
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

/* One output frame's place in the staged input. */
typedef struct ms_place { uint32_t src, nxt, nx2; float t; int cubic; } ms_place;

/* Input position `phase` (16.16 from the cursor frame); 0 when it is past the staged data. */
static inline int place_at(const ms_voice *v, uint64_t phase, ms_place *p)
{
	/* staged frame 0 is the stream's previous frame: the cursor frame is 1 */
	const uint32_t src = (uint32_t)(phase >> 16) + 1u;
	if (src >= v->in_frames) return 0;
	const uint32_t last = v->in_frames - 1u;
	p->src = src;
	p->nxt = src + 1u <= last ? src + 1u : last;
	p->nx2 = src + 2u <= last ? src + 2u : last;
	p->t = (float)(uint32_t)(phase & 0xFFFFu) * (1.0f / 65536.0f);
	p->cubic = v->step > 0x8000u;   /* measured: linear up to half rate, Catmull-Rom above */
	return 1;
}

static inline float resample(const ms_voice *v, const uint8_t *in, const ms_place *p, int ch)
{
	const float a = sample_at(in, v->input_type, v->channels, p->src, ch), t = p->t;
	if (t == 0.0f) return a;
	const float b = sample_at(in, v->input_type, v->channels, p->nxt, ch);
	if (!p->cubic) return a + (b - a) * t;
	const float p0 = sample_at(in, v->input_type, v->channels, p->src - 1u, ch);
	const float p3 = sample_at(in, v->input_type, v->channels, p->nx2, ch);
	return a + 0.5f * t * ((b - p0) + t * ((2.0f * p0 - 5.0f * a + 4.0f * b - p3) +
	                                      t * (3.0f * (a - b) + p3 - p0)));
}

/* Add one sample to the speakers of one output frame.  On the SPU four at a time:
 * the worker's period and the volumes in a voice are 16-byte aligned. */
static inline void add_frame(float *out, const float *volume, float s)
{
#ifdef __SPU__
	vector float *o = (vector float *)(void *)out;
	const vector float *d = (const vector float *)(const void *)volume, vs = spu_splats(s);
	o[0] = spu_madd(vs, d[0], o[0]);
	o[1] = spu_madd(vs, d[1], o[1]);
#else
	for (int sp = 0; sp < MS_CHANNELS; sp++) out[sp] += s * volume[sp];
#endif
}

static void render_plain(const ms_voice *v, const uint8_t *in, float *out, uint32_t frames, int fade)
{
	uint64_t phase = v->phase;
	float fc = 1.0f, fs = 0.0f;   /* cos / sin of f pi / 512 */
	for (uint32_t f = 0; f < frames; f++, phase += v->step) {
		ms_place p;
		if (!place_at(v, phase, &p)) return;
		const uint32_t blk = f / MS_ENV_BLOCK;
		float g = v->gain[blk < MS_ENV_BLOCKS ? blk : MS_ENV_BLOCKS - 1];
		if (fade) {
			g *= 0.04f + 0.46f * (fade == MS_FADE_IN ? 1.0f - fc : 1.0f + fc);
			const float nc = fc * MS_FADE_COS - fs * MS_FADE_SIN;
			fs = fs * MS_FADE_COS + fc * MS_FADE_SIN;
			fc = nc;
		}
		for (int ch = 0; ch < v->channels; ch++) {
			add_frame(out + (size_t)f * MS_CHANNELS, v->dry[ch], resample(v, in, &p, ch) * g);
		}
	}
}

/* ---- equalised voices ---- */

#define HALF MS_EQ_LOOKAHEAD
static float kept[HALF * MS_CHANNELS] __attribute__((aligned(128)));   /* the second halves, all voices together */
static float blocks[2][MS_EQ_BLOCK] __attribute__((aligned(128)));
static int tables_ready, kept_used;

void ms_render_reset(void) { memset(kept, 0, sizeof kept); kept_used = 0; }

/* One block per input channel: windowed, filtered two channels at a time, the
 * first half into this period and the second into the kept part. */
static void render_eq(const ms_voice *v, const uint8_t *in, const float *bands, float *out)
{
	if (!tables_ready) { ms_eq_tables(); tables_ready = 1; }
	for (int ch = 0; ch < v->channels; ch += 2) {
		const int pair = ch + 1 < v->channels ? 2 : 1;
		uint64_t phase = v->phase;
		memset(blocks, 0, sizeof blocks);
		for (int n = 0; n < MS_EQ_BLOCK; n++, phase += v->step) {
			ms_place p;
			if (!place_at(v, phase, &p)) break;
			const float w = v->gain[n / MS_ENV_BLOCK] * ms_eq_window[n];
			for (int i = 0; i < pair; i++) blocks[i][n] = resample(v, in, &p, ch + i) * w;
		}
		ms_eq_filter(blocks[0], blocks[1], bands);
		for (int i = 0; i < pair; i++)
			for (int sp = 0; sp < MS_CHANNELS; sp++) {
				const float d = v->dry[ch + i][sp];
				if (d == 0.0f) continue;
				for (int n = 0; n < HALF; n++) {
					out[n * MS_CHANNELS + sp] += blocks[i][n] * d;
					kept[n * MS_CHANNELS + sp] += blocks[i][n + HALF] * d;
				}
			}
	}
	kept_used = 1;
}

void ms_render_period(const ms_voice *voices, uint32_t count, const uint8_t *staging, float *out, uint32_t frames,
                      int accumulate)
{
	if (!accumulate) {
		memset(out, 0, sizeof(float) * (size_t)frames * MS_CHANNELS);
		if (kept_used) {
			for (uint32_t i = 0; i < frames * MS_CHANNELS && i < HALF * MS_CHANNELS; i++) out[i] = kept[i];
			ms_render_reset();
		}
	}
	for (uint32_t i = 0; i < count; i++) {
		const ms_voice *v = &voices[i];
		const uint8_t *in = staging + v->in_offset;
		if (v->eq_offset && frames == HALF) {   /* the block size is fixed: only whole periods are equalised */
			render_eq(v, in, (const float *)(const void *)(staging + v->eq_offset), out);
			if (v->eq_start) render_plain(v, in, out, frames, MS_FADE_OUT);
		} else {
			render_plain(v, in, out, frames, v->fade);
		}
	}
}
