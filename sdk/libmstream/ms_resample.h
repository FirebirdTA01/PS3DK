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

#endif
