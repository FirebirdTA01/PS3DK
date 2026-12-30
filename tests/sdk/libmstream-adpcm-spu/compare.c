/* The SPU half of ms_adpcm.c (through stand-in intrinsics) and the half for every other processor give the same
 * samples and the same history, also from histories far above 16 bits.  Exit 1 when they differ. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ms_adpcm.h"
void spu_ms_adpcm_decode(ms_adpcm *r);

enum { GROUPS = 40 };
typedef struct { ms_adpcm r; uint8_t rest[GROUPS * 2 * 16 + (GROUPS * 28 + 1) * 4]; } job;
static job a __attribute__((aligned(16))), b __attribute__((aligned(16)));
static uint32_t seed = 0x1234567u;
static uint32_t rnd(void) { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed; }

static const union { uint16_t s; uint8_t b[2]; } order = { 1 };
static long samples;
/* Decodes `a` with both halves; 0 when anything differs. */
static int same(void)
{
	b = a;
	ms_adpcm_decode(&a.r); spu_ms_adpcm_decode(&b.r);
	uint8_t *q = (uint8_t *)&b.r + ms_adpcm_pcm_at(a.r.groups, (int)a.r.channels), *end = (uint8_t *)&b.r + ms_adpcm_bytes(a.r.groups, (int)a.r.channels);
	samples += (end - q) / 2;
	if (order.b[0]) for (; q < end; q += 2) { const uint8_t t = q[0]; q[0] = q[1]; q[1] = t; }   /* the SPU stores big-endian */
	return memcmp(&a, &b, sizeof a) == 0;
}
/* A short buffer that repeats, its last block cut off after two samples: the history grows with every turn, past
 * 32 bits and up to where the largest number holds it.  Then a block with filter 0 ends it. */
static int growing(int first)
{
	uint32_t keep[2] = { 0, 0 }; int past = 0, top = 0, turns = 0;
	for (; turns < 400 && !top; turns++) {
		memset(&a, 0, sizeof a);
		a.r.groups = a.r.keep = GROUPS; a.r.channels = 1; memcpy(a.r.hist[0], keep, sizeof keep);
		for (int g = 0; g < GROUPS; g++) {
			uint8_t *k = a.rest + g * 16;
			k[0] = g & 1 ? 0x3C : 0x40; k[1] = g & 1 ? 2 : 28;
			if (!turns && !g) memset(k + 2, first, 14);
		}
		if (!same()) { printf("libmstream-adpcm SPU and PPU differ with a growing history, turn %d\n", turns); return 0; }
		memcpy(keep, a.r.next[0], sizeof keep);
		for (int i = 0; i < 2; i++) { past |= (keep[i] >> 23 & 255u) > 127 + 31; top |= (keep[i] >> 23 & 255u) >= 254; }
	}
	if (!past || !top) { printf("libmstream-adpcm: the history did not grow as it should (%08x %08x)\n", keep[0], keep[1]); return 0; }
	memset(&a, 0, sizeof a);
	a.r.groups = a.r.keep = 3; a.r.channels = 1; memcpy(a.r.hist[0], keep, sizeof keep);
	for (int g = 0; g < 3; g++) { a.rest[g * 16] = g == 2 ? 0x14 : 4; a.rest[g * 16 + 1] = 28; memset(a.rest + g * 16 + 2, 0x35, 14); }
	if (!same() || (a.r.next[0][0] >> 23 & 255u) > 127 + 15) { printf("libmstream-adpcm: no recovery after a history that is too large\n"); return 0; }
	return 1;
}

int main(void)
{
	if (!growing(0x77) || !growing(0x88) || !growing(0x7F)) return 1;
	for (int n = 0; n < 3000; n++) {
		memset(&a, 0, sizeof a);
		a.r.groups = 1 + rnd() % GROUPS; a.r.keep = rnd() % (a.r.groups + 1); a.r.channels = 1 + (n & 1);
		const uint32_t blocks = a.r.groups * a.r.channels;
		for (uint32_t i = 0; i < blocks * 16; i++) a.rest[i] = (uint8_t)(rnd() >> 13);
		for (uint32_t i = 0; i < blocks; i++) {
			if (n % 3) a.rest[i * 16] = (uint8_t)(rnd() % 5 << 4 | rnd() % 13);
			if (rnd() % 8) a.rest[i * 16 + 1] = 28;
		}
		if (n % 5 == 0) for (int c = 0; c < 2; c++) for (int k = 0; k < 2; k++) {
			const float v = ((float)(int32_t)rnd() / 4096.0f) * (rnd() % 4 ? 1.0f : 0.0001f);
			memcpy(&a.r.hist[c][k], &v, 4);
		}
		if (!same()) { printf("libmstream-adpcm SPU and PPU differ in case %d\n", n); return 1; }
	}
	/* the largest numbers against each other, both signs */
	for (int n = 0; n < 2000; n++) {
		memset(&a, 0, sizeof a);
		a.r.groups = 2; a.r.keep = 1; a.r.channels = 2;
		for (int i = 0; i < 64; i++) a.rest[i] = (uint8_t)(rnd() >> 13);
		for (int i = 0; i < 4; i++) { a.rest[i * 16] = (uint8_t)(rnd() % 5 << 4 | rnd() % 13); a.rest[i * 16 + 1] = 28; }
		for (int c = 0; c < 2; c++) for (int k = 0; k < 2; k++) a.r.hist[c][k] = rnd() | (n & 1 ? 0x7F000000u : 0u);
		if (!same()) { printf("libmstream-adpcm SPU and PPU differ with any numbers, case %d\n", n); return 1; }
	}
	printf("libmstream-adpcm SPU and PPU: %ld samples equal\n", samples);
	return 0;
}
