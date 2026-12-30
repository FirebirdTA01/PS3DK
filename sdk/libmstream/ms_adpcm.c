/* libmstream: decoding CELL_MS_ADPCM (see ms_adpcm.h).  Built for the PPU, the SPU workers and the host tests. */
#include "ms_adpcm.h"

static const int8_t weights[5][2] = { { 0, 0 }, { 60, 0 }, { 115, -52 }, { 98, -55 }, { 122, -60 } };   /* / 64 */

static inline uint32_t count_of(const uint8_t *b) { return b[1] < MS_ADPCM_SAMPLES ? b[1] : MS_ADPCM_SAMPLES; }

#ifdef __SPU__

typedef vector float value;
static inline value from_bits(uint32_t b) { return (value)spu_promote(b, 0); }
static inline uint32_t to_bits(value v) { return spu_extract((vector unsigned int)v, 0); }

static inline int sample_of(value v)
{
	/* limited first: a history can be far above 32 bits */
	const value high = spu_splats(32767.0f), low = spu_splats(-32768.0f);
	const value in = spu_sel(spu_sel(v, high, spu_cmpgt(v, high)), low, spu_cmpgt(low, v));
	const vector signed int cut = spu_convts(in, 0);   /* toward zero */
	return spu_extract(cut, 0) + (int)spu_extract(spu_cmpgt(spu_convtf(cut, 0), in), 0);   /* all ones: one less */
}

static void decode(const uint8_t *b, const uint8_t *lead, uint32_t groups, uint32_t keep, uint32_t channels, const uint32_t from[2],
                   uint32_t back[2], int16_t *out)
{
	value h1 = from_bits(from[0]), h2 = from_bits(from[1]);
	*out = (int16_t)sample_of(h1); out += channels;
	for (uint32_t g = 0; g < groups; g++, b += channels * MS_ADPCM_BLOCK, lead += channels * MS_ADPCM_BLOCK) {
		if (g == keep) { back[0] = to_bits(h1); back[1] = to_bits(h2); }
		const int f = b[0] >> 4 < 5 ? b[0] >> 4 : 0;
		const uint32_t have = count_of(b), length = count_of(lead);
		const value w1 = spu_splats((float)weights[f][0] * (1.0f / 64.0f)), w2 = spu_splats((float)weights[f][1] * (1.0f / 64.0f));
		const value unit = (value)spu_splats((uint32_t)(127 + 12 - (b[0] & 15)) << 23);   /* 4096 / 2^shift */
		for (uint32_t i = 0; i < length; i++, out += channels) {
			const int n = (int)((uint32_t)b[2 + i / 2] << (i & 1 ? 24 : 28)) >> 28;
			const value x = spu_mul(spu_convtf(spu_promote(n, 0), 0), unit);
			const value v = i < have ? spu_madd(h1, w1, spu_madd(h2, w2, x)) : spu_splats(0.0f);
			h2 = h1; h1 = v;
			*out = (int16_t)sample_of(v);
		}
	}
	if (keep >= groups) { back[0] = to_bits(h1); back[1] = to_bits(h2); }
}

#else

/* mag * 2^exp as a single, cut toward zero, in the SPU's range: 0 below the smallest normal one, exponent 255 is a
 * number like the others, and the largest number stands for everything above it */
static uint32_t pack(uint32_t negative, uint64_t mag, int exp)
{
	if (!mag) return 0;
	const int shift = 40 - __builtin_clzll(mag);   /* to 24 bits */
	const uint32_t m = (uint32_t)(shift >= 0 ? mag >> shift : mag << -shift);
	const int e = exp + shift + 150;
	if (e <= 0) return 0;
	return negative << 31 | (e > 255 ? 0x7FFFFFFFu : (uint32_t)e << 23 | (m & 0x7FFFFFu));
}

/* c + h * w / 64, cut toward zero once */
static uint32_t multiply_add(uint32_t h, int w, uint32_t c)
{
	const int hx = (int)(h >> 23 & 255u), cx = (int)(c >> 23 & 255u);
	uint64_t a = hx ? (uint64_t)((h & 0x7FFFFFu) | 0x800000u) * (uint32_t)(w < 0 ? -w : w) : 0, b = cx ? (c & 0x7FFFFFu) | 0x800000u : 0;
	uint32_t an = h >> 31 ^ (uint32_t)(w < 0), bn = c >> 31;
	int ax = hx - 156, bx = cx - 150, lost = 0;
	if (!a) return pack(bn, b, bx);
	if (!b) return pack(an, a, ax);
	if (ax < bx) {   /* a has the greater exponent from here on */
		const uint64_t m = a; const uint32_t n = an; const int x = ax;
		a = b; an = bn; ax = bx; b = m; bn = n; bx = x;
	}
	const int apart = ax - bx;   /* both are below 2^31 */
	if (apart <= 32) {
		a <<= apart; ax = bx;
	} else {
		const int down = apart - 32 < 63 ? apart - 32 : 63;
		a <<= 32; ax -= 32;
		lost = (b & (((uint64_t)1 << down) - 1u)) != 0;
		b >>= down;
	}
	if (an == bn) return pack(an, a + b, ax);
	/* what was shifted out makes the difference a little smaller: cut toward zero, that is one unit */
	return a >= b + (uint64_t)lost ? pack(an, a - b - (uint64_t)lost, ax) : pack(bn, b - a, ax);
}

static int sample_of(uint32_t v)
{
	const int x = (int)(v >> 23 & 255u), negative = (int)(v >> 31);
	const uint32_t m = (v & 0x7FFFFFu) | 0x800000u;
	if (!x) return 0;
	if (x >= 127 + 16) return negative ? -32768 : 32767;
	const int down = 150 - x < 31 ? 150 - x : 31;
	const int whole = (int)(m >> down), n = negative ? -whole - ((m & ((1u << down) - 1u)) != 0) : whole;
	return n > 32767 ? 32767 : n < -32768 ? -32768 : n;
}

static uint8_t *put(uint8_t *out, int s, uint32_t channels)
{
	out[0] = (uint8_t)((uint32_t)s >> 8); out[1] = (uint8_t)s;
	return out + 2u * channels;
}

static void decode(const uint8_t *b, const uint8_t *lead, uint32_t groups, uint32_t keep, uint32_t channels, const uint32_t from[2],
                   uint32_t back[2], uint8_t *out)
{
	uint32_t h1 = from[0], h2 = from[1];
	out = put(out, sample_of(h1), channels);
	for (uint32_t g = 0; g < groups; g++, b += channels * MS_ADPCM_BLOCK, lead += channels * MS_ADPCM_BLOCK) {
		if (g == keep) { back[0] = h1; back[1] = h2; }
		const int f = b[0] >> 4 < 5 ? b[0] >> 4 : 0;
		const uint32_t have = count_of(b), length = count_of(lead);
		for (uint32_t i = 0; i < length; i++) {
			int n = b[2 + i / 2] >> (i & 1 ? 4 : 0) & 15;
			if (n > 7) n -= 16;
			const uint32_t x = pack((uint32_t)(n < 0), (uint64_t)(n < 0 ? -n : n), 12 - (b[0] & 15));
			const uint32_t v = i < have ? multiply_add(h1, weights[f][0], multiply_add(h2, weights[f][1], x)) : 0;
			h2 = h1; h1 = v;
			out = put(out, sample_of(v), channels);
		}
	}
	if (keep >= groups) { back[0] = h1; back[1] = h2; }
}

#endif

void ms_adpcm_decode(ms_adpcm *r)
{
	const uint32_t channels = r->channels;
	const uint8_t *blocks = (const uint8_t *)(r + 1);
	uint8_t *pcm = (uint8_t *)r + ms_adpcm_pcm_at(r->groups, (int)channels);
	for (uint32_t c = 0; c < channels && c < MS_ADPCM_CHANNELS; c++)
		decode(blocks + c * MS_ADPCM_BLOCK, blocks, r->groups, r->keep, channels, r->hist[c], r->next[c], (void *)(pcm + 2u * c));
}

void ms_adpcm_batch(const ms_voice *voices, uint32_t count, uint8_t *staging)
{
	uint32_t done = 0;   /* the voices of one stream follow each other and share its record */
	for (uint32_t i = 0; i < count; i++) {
		if (!voices[i].adpcm || voices[i].adpcm == done) continue;
		done = voices[i].adpcm;
		ms_adpcm_decode((ms_adpcm *)(void *)(staging + MS_ADPCM_AT(&voices[i])));
	}
}
