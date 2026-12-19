/* echo.c - a feedback echo for libmstream, working on samples.
 *
 * A block has 1024 samples and the next one starts 512 samples later, so each
 * sample arrives in TWO blocks.  The echo keeps a ring addressed by time: for
 * every i of the block it reads the sample DELAY steps back, writes the new one
 * into the ring, and after the block advances the position by 512.  The second
 * half of a block is written again with the same values by the next block, so
 * the ring holds each sample once.
 *
 * The ring is 30 ms long (1440 samples at 48 kHz) and SIZE is DELAY + 1024 =
 * 2464 samples, so the ring plus the code fits a 12 KiB effect page.  The ring
 * is static data of the effect: it lives in the effect's page, and every slot
 * that loads this image shares it.  The sample puts the echo in ONE slot only,
 * so the line is never shared by two voices.
 *
 * Each repeat is 6 dB quieter (FEEDBACK 0.5).  The effect returns 1 while a repeat
 * above a small limit is still to come, so an auto-close stream stays open until
 * the tail has faded; then it returns 0 and the stream closes.
 *
 * Link (the recipe ps3_add_spu_image runs, spelled out here):
 *   spu-elf-gcc -O2 -fpic -nostartfiles -nostdlib \
 *       -Wl,-entry=DSPPlugInSetup echo.c -o echo.bin
 */
#include <cell/mstream_effect.h>

#define RATE        48000
#define DELAY       (RATE * 30 / 1000)   /* 30 ms = 1440 samples */
#define SIZE        (DELAY + CELL_MS_EFFECT_BLOCK)   /* 2464 samples */
#define FEEDBACK    0.5f                 /* each repeat is 6 dB quieter */
#define TAIL_LIMIT  0.0001f               /* the echo has faded below this */

/* The ring: static data of the effect, shared by every slot that uses this
 * image.  One slot only, so two voices never write it at once. */
static float ring[SIZE] __attribute__((aligned(16)));
static int pos;            /* where in the ring the next block starts */
static int quiet;          /* how many samples at the end of the sound are below the limit */

static int echo_apply(float *in, float *out, char *param, void *work, CellMSEffectInfo *info)
{
	(void)param; (void)work; (void)info;
	float loudest = 0.0f;
	for (int i = 0; i < CELL_MS_EFFECT_BLOCK; i++) {
		const int rd = (pos + i - DELAY) % SIZE;
		const float fb = ring[rd < 0 ? rd + SIZE : rd];
		const float y = in[i] + FEEDBACK * fb;
		const int wr = (pos + i) % SIZE;
		ring[wr] = y;
		out[i] = y;
		const float a = y < 0.0f ? -y : y;
		if (a > loudest) loudest = a;
	}
	pos = (pos + CELL_MS_EFFECT_BLOCK / 2) % SIZE;
	/* One quiet block is not the end: the next repeat comes DELAY samples after the last
	 * loud one.  A block brings 512 new samples; the other half was in the block before. */
	if (loudest > TAIL_LIMIT) quiet = 0;
	else quiet = quiet ? quiet + CELL_MS_EFFECT_BLOCK / 2 : CELL_MS_EFFECT_BLOCK;
	if (quiet > DELAY) quiet = DELAY;
	return quiet < DELAY;
}

static void echo_init(char *param, void *work, CellMSEffectInfo *info)
{
	(void)param; (void)work; (void)info;
	for (int i = 0; i < SIZE; i++) ring[i] = 0.0f;
	quiet = DELAY;   /* `pos` may stay: in an empty ring every place is as good */
}

static CellMSEffect effect;

void DSPPlugInSetup(CellMSEffect *e)
{
	effect.apply = echo_apply;
	effect.init = echo_init;
	effect.domain = CELL_MS_EFFECT_TIME;
	*e = effect;
}
