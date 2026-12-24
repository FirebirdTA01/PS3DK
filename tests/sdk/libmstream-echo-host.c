/* Host test of the sample's echo effect (samples/audio/hello-mstream-effects/source/echo.c):
 * one impulse through overlapping blocks must come back as exactly one echo per
 * delay, at half, then a quarter of the height.  The effect is a plain C file with
 * no SPU intrinsics, so the host compiler runs it as-is with -D__SPU__ to satisfy
 * the header's guard. */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include <cell/mstream_effect.h>

static int checks, failures;
#define CHECK(c) do { checks++; if (!(c)) { failures++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)
#define NEAR(a, b, t) do { const double x_ = (a), y_ = (b); checks++; if (!(fabs(x_ - y_) <= (t))) { failures++; printf("FAIL line %d: %s is %.6f, not %.6f\n", __LINE__, #a, x_, y_); } } while (0)

#define RATE 48000
#define DELAY_MS 30
#define DELAY (RATE * DELAY_MS / 1000)   /* 1440 samples */
#define BLOCK CELL_MS_EFFECT_BLOCK          /* 1024 */

void DSPPlugInSetup(CellMSEffect *effect);

static CellMSEffect effect;

/* Feed the signal through the effect in blocks of BLOCK samples that start BLOCK / 2 after
 * each other, and collect the output.  After the data the library goes on only while the
 * effect returns 1, so this stops at the first 0 too.  Returns where the last block ended. */
static int run(const float *in, int data, int total, float *out)
{
	CellMSEffectInfo info;
	memset(&info, 0, sizeof info);
	info.call = -1;
	info.in_mask = info.out_mask = 1;
	effect.init(0, 0, &info);
	memset(out, 0, (size_t)total * sizeof *out);
	for (int start = 0; start + BLOCK <= total; start += BLOCK / 2) {
		float block_in[BLOCK], block_out[BLOCK];
		for (int i = 0; i < BLOCK; i++) block_in[i] = start + i < data ? in[start + i] : 0.0f;
		if (start + BLOCK / 2 >= data) info.state++;
		const int more = effect.apply(block_in, block_out, 0, 0, &info);
		/* a sample comes in two blocks and must sound the same in both */
		for (int i = 0; i < BLOCK / 2 && start > 0; i++) NEAR(block_out[i], out[start + i], 1e-6);
		for (int i = 0; i < BLOCK; i++) out[start + i] = block_out[i];
		if (info.state && !more) return start + BLOCK;
	}
	return total;
}

int main(void)
{
	enum { TOTAL = 65536, AT = 100 };
	static float in[TOTAL], out[TOTAL], again[TOTAL];
	DSPPlugInSetup(&effect);
	CHECK(effect.apply != 0 && effect.init != 0);
	CHECK(effect.domain == CELL_MS_EFFECT_TIME);

	/* one click, and the data ends soon after it: a repeat every DELAY samples, each half as high,
	 * and nothing between them, until they are below 0.0001 */
	in[AT] = 1.0f;
	const int end = run(in, 512, TOTAL, out);
	const int last = 13;   /* 2^-13 = 0.00012 is above the limit, 2^-14 below */
	CHECK(end > AT + last * DELAY && end < AT + (last + 1) * DELAY + 2 * BLOCK);
	for (int i = 0; i < end; i++) {
		const int n = i >= AT && (i - AT) % DELAY == 0 ? (i - AT) / DELAY : -1;
		NEAR(out[i], n >= 0 ? pow(0.5, n) : 0.0, 1e-6);
	}

	/* the sound is cut off in the middle: init must leave nothing of it, so the click gives the same again */
	static float noise[TOTAL];
	for (int i = 0; i < TOTAL; i++) noise[i] = (float)((i * 7919) % 2001 - 1000) / 1000.0f;
	run(noise, 5 * BLOCK, 5 * BLOCK, again);
	CHECK(run(in, 512, TOTAL, again) == end);
	CHECK(memcmp(out, again, sizeof out) == 0);

	/* silence after a sound that was cut off ends with its first block */
	static const float silence[TOTAL];
	run(noise, 5 * BLOCK, 5 * BLOCK, again);
	CHECK(run(silence, 512, TOTAL, again) == BLOCK);

	printf("echo host test: %s (%d of %d checks failed)\n", failures ? "FAIL" : "PASS", failures, checks);
	return failures != 0;
}
