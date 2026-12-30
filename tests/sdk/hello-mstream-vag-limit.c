/* hello-mstream-vag-limit.c - how far libmstream's own decoder is from vag.c for the three sounds of the
 * sample, over the periods that check_streams compares.  CHECK_MOST must be exactly that number: a
 * greater one would let faults pass, a smaller one refuses a right mix. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "ms_adpcm.h"
#include "vag.h"

enum { FRAMES = 512, SOUNDS = 3 };

static uint8_t file[SOUNDS][1 << 20] __attribute__((aligned(16)));

static int farthest(vag_sound s, unsigned samples)
{
	static uint8_t memory[256] __attribute__((aligned(128)));
	ms_adpcm *r = (ms_adpcm *)(void *)memory;
	uint32_t history[2] = { 0, 0 }, at = 0;
	int most = 0;
	for (unsigned n = 0; n < samples; n += MS_ADPCM_SAMPLES) {
		int16_t want[VAG_BLOCK_SAMPLES];
		if (at == s.count && s.looped) at = s.loop_start;
		if (!vag_next(&s, want)) break;
		memset(memory, 0, sizeof memory);
		r->groups = r->keep = r->channels = 1;
		memcpy(r->hist[0], history, sizeof history);
		memcpy(memory + sizeof *r, s.blocks + at++ * MS_ADPCM_BLOCK, MS_ADPCM_BLOCK);
		memory[sizeof *r + 1] = MS_ADPCM_SAMPLES;
		ms_adpcm_decode(r);
		memcpy(history, r->next[0], sizeof history);
		const uint8_t *got = memory + ms_adpcm_pcm_at(1, 1) + 2;      /* behind the repeated frame */
		for (unsigned i = 0; i < MS_ADPCM_SAMPLES; i++) {
			const int d = abs((int16_t)(got[2 * i] << 8 | got[2 * i + 1]) - want[i]);
			if (n + i >= FRAMES && n + i < samples && d > most) most = d;   /* the first period fades in */
		}
	}
	return most;
}

int main(int argc, char **argv)
{
	vag_sound s[SOUNDS];
	unsigned periods = 0;
	int most = 0;
	if (argc != 1 + SOUNDS) return 2;
	for (int i = 0; i < SOUNDS; i++) {
		FILE *f = fopen(argv[1 + i], "rb");
		if (!f) { printf("cannot open %s\n", argv[1 + i]); return 1; }
		const size_t size = fread(file[i], 1, sizeof file[i], f);
		fclose(f);
		const char *why = vag_open(&s[i], file[i], size);
		if (why) { printf("%s: %s\n", argv[1 + i], why); return 1; }
		if (!s[i].looped) periods = (s[i].count * VAG_BLOCK_SAMPLES + FRAMES - 1) / FRAMES + 4;   /* as check_streams */
	}
	printf("limit: %u periods, greatest difference", periods);
	for (int i = 0; i < SOUNDS; i++) {
		const int d = farthest(s[i], periods * FRAMES);
		printf(" %d", d);
		if (d > most) most = d;
	}
	printf(", CHECK_MOST %d\n", CHECK_MOST);
	if (periods == 0 || most != CHECK_MOST) { printf("CHECK_MOST is not the greatest difference\n"); return 1; }
	return 0;
}
