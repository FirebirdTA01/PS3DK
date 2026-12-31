/* libmstream: reading a voice's staged input at its pitch.  Shared by the two render
 * halves (ms_render.c and ms_fx_render.c); no PS3 headers. */
#ifndef MS_RESAMPLE_H
#define MS_RESAMPLE_H
#include "ms_names.h"

#include <stddef.h>
#include "ms_voice.h"

/* A volume change can give the same staged stream two consecutive voices.
 * Offsets are meaningful only in this batch. A saved copy of an older sound
 * has its own offset. Only the direct output path reads half a block. */
static inline int ms_fade_pair(const ms_voice *v, uint32_t remaining)
{
	if (v->fade != MS_FADE_OUT || remaining < 2) return 0;
	const ms_voice *next = v + 1;
	return next->fade == MS_FADE_IN &&
	       v->target == MS_TARGET_OUTPUT && next->target == MS_TARGET_OUTPUT &&
	       !v->eq_offset && !next->eq_offset &&
	       (v->channels == 1 || v->channels == 2) && v->channels == next->channels &&
	       v->input_type == next->input_type && v->in_offset == next->in_offset &&
	       v->in_frames == next->in_frames && v->phase == next->phase && v->step == next->step;
}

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

/* ---- runs: the samples of one channel for several output frames ---- */

/* x[0..n): channel `ch` at `phase`, `phase` + step, ...; returns the number of frames made, less
 * than n when the staged data ends.  The reference: every other form gives exactly these bits. */
static inline uint32_t resample_each(const ms_voice *v, const uint8_t *in, int ch, uint64_t phase, uint32_t n, float *x)
{
	for (uint32_t f = 0; f < n; f++, phase += v->step) {
		ms_place p;
		if (!place_at(v, phase, &p)) return f;
		x[f] = resample(v, in, &p, ch);
	}
	return n;
}

/* On the SPU resample_run loads a sample as the two aligned 16-byte words that hold its first byte, so it reads up to
 * MS_RUN_SPARE bytes behind input that ends on a 16-byte boundary (31 behind any other end).  Those
 * bytes never reach a result, but they must belong to the buffer. */
#define MS_RUN_SPARE    16u

#ifdef __SPU__
#include <spu_intrinsics.h>

/* Four frames at a time.  What fixes the bits is kept: a sample is its 16 bits times 2^-15 or its
 * 32 bits; the interpolation is the expression of resample() with one rounding for each
 * operation (never a joined multiply and add); a frame whose t is 0 is the sample itself, which
 * for a float input may be -0.  Frames do not read each other, so their order is free.
 *
 * In pieces: the input a piece reads, at most 4 frames for each output frame and three more, goes
 * into the caller's scratch as floats first; behind the last staged frame it is repeated, which
 * is what place_at does with the frames an interpolation reads ahead.  Above 4x pitch a piece is
 * one frame. */
#define MS_RUN_STEP     (4u << 16)
#define MS_RUN_ROOM(piece) ((piece) * 4u + 16u)   /* floats of scratch for pieces of `piece` frames, 16-byte aligned */

/* What a run needs of its voice: a renderer that stages a voice in parts gives the part. */
typedef struct ms_run { uint32_t in_frames, step; int input_type, channels; } ms_run;

/* 16 bytes from any address */
static inline __attribute__((always_inline)) vector unsigned char ms_run_load(const void *p)
{
	const unsigned int at = (unsigned int)(uintptr_t)p, by = at & 15u;
	const vector unsigned char *q = (const vector unsigned char *)(uintptr_t)(at & ~15u);
	return spu_or(spu_slqwbyte(q[0], by), spu_rlmaskqwbyte(q[1], (int)by - 16));
}

/* frames [from, from + count) of channel `ch` as floats: four from one load where four frames lie
 * within 16 bytes (one or two 16-bit channels, one float channel), else one */
static inline __attribute__((always_inline)) void ms_run_convert(const uint8_t *in, int type, int channels, int ch, uint32_t from,
                                                                uint32_t count, float *out)
{
	/* the bytes of four samples to their words: 16 bits into the low half; 128 gives 0 */
	static const vector unsigned char picks[5] = {
		{ 128, 128, 0, 1, 128, 128, 2, 3, 128, 128, 4, 5, 128, 128, 6, 7 },     /* 16 bits, one channel */
		{ 128, 128, 0, 1, 128, 128, 4, 5, 128, 128, 8, 9, 128, 128, 12, 13 },   /* two channels */
		{ 128, 128, 1, 0, 128, 128, 3, 2, 128, 128, 5, 4, 128, 128, 7, 6 },     /* little-endian */
		{ 128, 128, 1, 0, 128, 128, 5, 4, 128, 128, 9, 8, 128, 128, 13, 12 },
		{ 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 },               /* float */
	};
	const int is_float = type == MS_IN_FLOAT32;
	const uint32_t width = is_float ? 4u : 2u, frame = width * (uint32_t)channels;
	const uint32_t per = 3u * frame + width <= 16u ? 4u : 1u;
	const vector unsigned char pick = picks[is_float ? 4 : (type == MS_IN_PCM16_LE ? 2 : 0) + (channels == 2)];
	const vector float unit = spu_splats(1.0f / 32768.0f);
	const uint8_t *q = in + (size_t)from * frame + width * (uint32_t)ch;
	for (uint32_t k = 0; k < count; k += per, q += per * frame) {
		const vector unsigned char b = ms_run_load(q), w = spu_shuffle(b, b, pick);
		const vector float value = is_float ? (vector float)w : spu_mul(spu_convtf(spu_extend((vector signed short)w), 0), unit);
		if (per == 4u) *(vector float *)(void *)(out + k) = value;
		else out[k] = spu_extract(value, 0);
	}
}

/* One piece from input frame `skip` and the fraction `phase` on; its first frame is inside the data.
 * x is 16-byte aligned. */
static inline __attribute__((always_inline)) uint32_t ms_run_piece(const ms_run *v, const uint8_t *in, int ch, uint32_t skip, uint32_t phase,
                                                                  uint32_t n, float *x, float *ms_run_in)
{
	const uint32_t step = v->step, frames = v->in_frames;
#define MS_RUN_SRC(f) (skip + ((phase + (f) * step) >> 16) + 1u)
	while (MS_RUN_SRC(n - 1u) >= frames) n--;   /* the data ends in this piece; its first frame is inside */
	const uint32_t base = skip, last = frames - 1u;   /* base: the frame before the first one */
	uint32_t top = MS_RUN_SRC(n - 1u) + 2u;
#undef MS_RUN_SRC
	if (top > last) top = last;
	const uint32_t count = top - base + 1u;
	ms_run_convert(in, v->input_type, v->channels, ch, base, count, ms_run_in);
	ms_run_in[count] = ms_run_in[count + 1u] = ms_run_in[count - 1u];   /* read ahead past the last frame */

	const vector unsigned char lo = { 0, 1, 2, 3, 16, 17, 18, 19, 4, 5, 6, 7, 20, 21, 22, 23 };
	const vector unsigned char hi = { 8, 9, 10, 11, 24, 25, 26, 27, 12, 13, 14, 15, 28, 29, 30, 31 };
	const vector unsigned char first = { 0, 1, 2, 3, 4, 5, 6, 7, 16, 17, 18, 19, 20, 21, 22, 23 };
	const vector unsigned char second = { 8, 9, 10, 11, 12, 13, 14, 15, 24, 25, 26, 27, 28, 29, 30, 31 };
	const vector float zero = spu_splats(0.0f), part = spu_splats(1.0f / 65536.0f);
	const vector float half = spu_splats(0.5f), two = spu_splats(2.0f), three = spu_splats(3.0f), four = spu_splats(4.0f),
	                   five = spu_splats(5.0f);
	const int cubic = step > 0x8000u;
	vector unsigned int at = { phase, phase + step, phase + 2u * step, phase + 3u * step };
	const vector unsigned int ahead = spu_splats(4u * step), low16 = spu_splats(0xFFFFu);
	vector float *o = (vector float *)(void *)x;
	for (uint32_t f = 0; f < n; f += 4, at = spu_add(at, ahead)) {
		const vector unsigned int i = spu_rlmask(at, -16);
		const vector float q0 = (vector float)ms_run_load(ms_run_in + spu_extract(i, 0));
		const vector float q1 = (vector float)ms_run_load(ms_run_in + spu_extract(i, 1));
		const vector float q2 = (vector float)ms_run_load(ms_run_in + spu_extract(i, 2));
		const vector float q3 = (vector float)ms_run_load(ms_run_in + spu_extract(i, 3));
		const vector float l01 = spu_shuffle(q0, q1, lo), l23 = spu_shuffle(q2, q3, lo);
		const vector float h01 = spu_shuffle(q0, q1, hi), h23 = spu_shuffle(q2, q3, hi);
		const vector float a = spu_shuffle(l01, l23, second), b = spu_shuffle(h01, h23, first);
		const vector float t = spu_mul(spu_convtf(spu_and(at, low16), 0), part);
		vector float r;
		if (!cubic) {
			r = spu_add(a, spu_mul(spu_sub(b, a), t));
		} else {
			const vector float p0 = spu_shuffle(l01, l23, first), p3 = spu_shuffle(h01, h23, second);
			const vector float inner = spu_sub(spu_add(spu_mul(three, spu_sub(a, b)), p3), p0);
			const vector float middle = spu_sub(spu_add(spu_sub(spu_mul(two, p0), spu_mul(five, a)), spu_mul(four, b)), p3);
			r = spu_add(a, spu_mul(spu_mul(half, t), spu_add(spu_sub(b, p0), spu_mul(t, spu_add(middle, spu_mul(t, inner))))));
		}
		*o++ = spu_sel(r, a, spu_cmpeq(t, zero));
	}
	return n;
}

/* As resample_each for a voice with these four values.  x is 16-byte aligned and has room up to the
 * next multiple of 4 frames; what lies behind the returned count is not defined.  `scratch` holds
 * MS_RUN_ROOM(piece) floats. */
static inline __attribute__((always_inline)) uint32_t resample_run(const ms_run *v, const uint8_t *in, int ch, uint64_t phase, uint32_t n,
                                                                  float *x, float *scratch, uint32_t piece)
{
	const uint32_t most = v->step <= MS_RUN_STEP ? piece : 1u;
	for (uint32_t done = 0; done < n;) {
		if ((phase >> 16) + 1u >= v->in_frames) return done;   /* past the staged data */
		const uint32_t want = n - done < most ? n - done : most;
		vector float one = spu_splats(0.0f);   /* a piece of one frame cannot go to x: it need not be aligned there */
		const uint32_t made = ms_run_piece(v, in, ch, (uint32_t)(phase >> 16), (uint32_t)phase & 0xFFFFu, want,
		                                   most > 1u ? x + done : (float *)(void *)&one, scratch);
		if (most == 1u) x[done] = spu_extract(one, 0);
		done += made;
		if (made < want) return done;
		phase += want * v->step;   /* fits 32 bits: at most `piece` frames of 4x pitch, or one frame */
	}
	return n;
}
#else
#define MS_RUN_ROOM(piece) 4u
typedef struct ms_run { uint32_t in_frames, step; int input_type, channels; } ms_run;
static inline uint32_t resample_run(const ms_run *r, const uint8_t *in, int ch, uint64_t phase, uint32_t n, float *x, float *scratch, uint32_t piece)
{
	ms_voice v;   /* place_at and resample read these four */
	v.in_frames = r->in_frames; v.step = r->step; v.input_type = r->input_type; v.channels = r->channels;
	(void)scratch; (void)piece;
	return resample_each(&v, in, ch, phase, n, x);
}
#endif

#endif
