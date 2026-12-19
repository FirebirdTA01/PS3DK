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
#define FEEDBACK 0.5f

void DSPPlugInSetup(CellMSEffect *effect);

/* Feed `total` samples of signal through the effect in overlapping blocks of
 * BLOCK samples, each starting BLOCK/2 after the previous; collect the output. */
static void run(const float *in, int total, float *out)
{
	CellMSEffect effect;
	memset(&effect, 0, sizeof effect);
	DSPPlugInSetup(&effect);
	CHECK(effect.apply != 0);
	CHECK(effect.domain == CELL_MS_EFFECT_TIME);

	CellMSEffectInfo info;
	memset(&info, 0, sizeof info);
	info.call = -1;
	info.in_mask = 1;
	info.out_mask = 1;

	for (int start = 0; start < total; start += BLOCK / 2) {
		float block_in[BLOCK], block_out[BLOCK];
		memset(block_in, 0, sizeof block_in);
		memset(block_out, 0, sizeof block_out);
		for (int i = 0; i < BLOCK && start + i < total; i++) block_in[i] = in[start + i];
		effect.apply(block_in, block_out, 0, 0, &info);
		/* a sample comes in two blocks and must sound the same in both */
		for (int i = 0; i < BLOCK / 2 && start > 0 && start + i < total; i++) NEAR(block_out[i], out[start + i], 1e-6);
		for (int i = 0; i < BLOCK && start + i < total; i++) out[start + i] = block_out[i];
	}
}

int main(void)
{
	/* one impulse at sample 0, then silence; the echo must appear at 1440, 2880, ... */
	enum { TOTAL = 8192 };
	static float in[TOTAL], out[TOTAL];
	memset(in, 0, sizeof in);
	in[0] = 1.0f;
	run(in, TOTAL, out);

	/* the dry sample itself is at 0 */
	NEAR(out[0], 1.0f, 1e-5);
	/* the first echo at DELAY (1440) is half the height */
	NEAR(out[DELAY], 0.5f, 1e-5);
	/* the second echo at 2*DELAY (2880) is a quarter */
	NEAR(out[2 * DELAY], 0.25f, 1e-5);
	/* the third at 3*DELAY is an eighth */
	NEAR(out[3 * DELAY], 0.125f, 1e-5);
	/* nothing else but the echoes: every other sample is silent */
	for (int i = 0; i < TOTAL; i++)
		if (i % DELAY != 0) NEAR(out[i], 0.0f, 1e-5);
	/* the echoes are exactly at the multiples of DELAY */
	for (int k = 1; k * DELAY < TOTAL; k++) NEAR(out[k * DELAY], powf(FEEDBACK, (float)k), 1e-5);

	printf(failures ? "echo host test: FAIL (%d of %d checks failed)\n" : "echo host test: PASS (%d of %d checks failed)\n", failures, checks);
	return failures != 0;
}
