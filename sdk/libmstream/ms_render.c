/* libmstream render half (see ms_voice.h): portable C, built for the PPU, the SPU worker and the host tests. */
#include <string.h>
#ifdef __SPU__
#include <spu_intrinsics.h>
#endif
#include "ms_fft.h"
#include "ms_resample.h"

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

/* The renderers work in pieces of MS_ENV_BLOCK frames: the gains of a piece, then for each channel
 * its samples (resample_run) and their additions.  Every output cell still gets its additions in
 * the order they had frame by frame: voice, then channel. */
static float piece_r[2][MS_ENV_BLOCK] __attribute__((aligned(16))), piece_g[2][MS_ENV_BLOCK] __attribute__((aligned(16)));
static float piece_in[MS_RUN_ROOM(MS_ENV_BLOCK)] __attribute__((aligned(16)));

/* out[f] += r[f] * g[f] times the volumes, n frames */
static void add_piece(float *out, const float *volume, const float *r, const float *g, uint32_t n)
{
	for (uint32_t f = 0; f < n; f++) add_frame(out + (size_t)f * MS_CHANNELS, volume, r[f] * g[f]);
}

static void render_plain(const ms_voice *v, const uint8_t *in, float *out, uint32_t frames, int fade)
{
	const ms_run run = { v->in_frames, v->step, v->input_type, v->channels };
	uint64_t phase = v->phase;
	float fc = 1.0f, fs = 0.0f;   /* cos / sin of f pi / 512 */
	for (uint32_t at = 0; at < frames; at += MS_ENV_BLOCK, phase += (uint64_t)v->step * MS_ENV_BLOCK) {
		const uint32_t n = frames - at < MS_ENV_BLOCK ? frames - at : MS_ENV_BLOCK;
		uint32_t made = n;
		for (uint32_t i = 0; i < n; i++) {
			const uint32_t blk = (at + i) / MS_ENV_BLOCK;
			float g = v->gain[blk < MS_ENV_BLOCKS ? blk : MS_ENV_BLOCKS - 1];
			if (fade) {
				g *= 0.04f + 0.46f * (fade == MS_FADE_IN ? 1.0f - fc : 1.0f + fc);
				const float nc = fc * MS_FADE_COS - fs * MS_FADE_SIN;
				fs = fs * MS_FADE_COS + fc * MS_FADE_SIN;
				fc = nc;
			}
			piece_g[0][i] = g;
		}
		for (int ch = 0; ch < v->channels; ch++) {
			made = resample_run(&run, in, ch, phase, n, piece_r[0], piece_in, MS_ENV_BLOCK);
			add_piece(out + (size_t)at * MS_CHANNELS, v->dry[ch], piece_r[0], piece_g[0], made);
		}
		if (made < n) return;   /* past the staged data */
	}
}

/* Resample before either envelope. Keep the two gains independent and
 * accumulate every channel of the falling voice before the rising one. */
static void render_pair(const ms_voice *v, const uint8_t *in, float *out, uint32_t frames)
{
	const ms_run run = { v->in_frames, v->step, v->input_type, v->channels };
	uint64_t phase = v->phase;
	float fc = 1.0f, fs = 0.0f;
	for (uint32_t at = 0; at < frames; at += MS_ENV_BLOCK, phase += (uint64_t)v->step * MS_ENV_BLOCK) {
		const uint32_t n = frames - at < MS_ENV_BLOCK ? frames - at : MS_ENV_BLOCK;
		const uint32_t blk = at / MS_ENV_BLOCK;
		uint32_t made = n;
		for (uint32_t i = 0; i < n; i++) {
			piece_g[0][i] = v[0].gain[blk] * (0.04f + 0.46f * (1.0f + fc));
			piece_g[1][i] = v[1].gain[blk] * (0.04f + 0.46f * (1.0f - fc));
			const float nc = fc * MS_FADE_COS - fs * MS_FADE_SIN;
			fs = fs * MS_FADE_COS + fc * MS_FADE_SIN;
			fc = nc;
		}
		for (int ch = 0; ch < v->channels; ch++) made = resample_run(&run, in, ch, phase, n, piece_r[ch], piece_in, MS_ENV_BLOCK);
		float *dst = out + (size_t)at * MS_CHANNELS;
		for (int i = 0; i < 2; i++)
			for (int ch = 0; ch < v->channels; ch++) add_piece(dst, v[i].dry[ch], piece_r[ch], piece_g[i], made);
		if (made < n) return;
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
                      int batch)
{
	if (batch == MS_BATCH_RESTART) ms_render_reset();
	if (batch != MS_BATCH_MORE) {
		memset(out, 0, sizeof(float) * (size_t)frames * MS_CHANNELS);
		if (kept_used) {
			for (uint32_t i = 0; i < frames * MS_CHANNELS && i < HALF * MS_CHANNELS; i++) out[i] = kept[i];
			ms_render_reset();
		}
	}
	for (uint32_t i = 0; i < count; i++) {
		const ms_voice *v = &voices[i];
		const uint8_t *in = staging + v->in_offset;
		if (frames <= MS_PERIOD_FRAMES && ms_fade_pair(v, count - i)) {
			render_pair(v, in, out, frames);
			i++;
		} else if (v->eq_offset && frames == HALF) {   /* the block size is fixed: only whole periods are equalised */
			render_eq(v, in, (const float *)(const void *)(staging + v->eq_offset), out);
		} else {
			render_plain(v, in, out, frames, v->fade);
		}
	}
}
