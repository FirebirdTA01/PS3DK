/* Host checks for samples/vision/hello-ppu-camera-raw/source/bayer.c:
 * a flat colour demosaics back exactly in every order, the finder recovers
 * every order from a mosaicked picture (and the wrong ones score lower), and
 * bad arguments are refused.  Run by camera-raw-bayer-test.sh. */
#include "bayer.h"
#include <stdio.h>
#include <stdlib.h>

enum { W = 64, H = 48 };
static int failures;
static void check(const char *what, int ok) { printf("%s %s\n", ok ? "PASS" : "FAIL", what); failures += !ok; }

int main(void)
{
	static uint8_t pic[W * H * 4], raw[W * H], out[W * H * 4];
	/* 1. A flat colour comes back exactly. */
	for (int p = 0; p < BAYER_PATTERNS; p++) {
		for (int i = 0; i < W * H; i++) { pic[i * 4] = 200; pic[i * 4 + 1] = 90; pic[i * 4 + 2] = 17; pic[i * 4 + 3] = 255; }
		bayer_mosaic(pic, W, H, (enum BayerPattern)p, raw);
		int exact = bayer_rgba(raw, W, H, (enum BayerPattern)p, out) == 0;
		for (int i = 0; i < W * H * 4 && exact; i++) exact = out[i] == pic[i];
		char what[80];
		snprintf(what, sizeof what, "flat colour round-trips exactly in %s", bayer_name((enum BayerPattern)p));
		check(what, exact);
	}
	/* 2. The finder recovers every order from a structured picture. */
	for (unsigned y = 0; y < H; y++)
		for (unsigned x = 0; x < W; x++) {
			uint8_t *q = pic + (y * W + x) * 4;
			q[0] = (uint8_t)(x * 4); q[1] = (uint8_t)(y * 5); q[2] = (uint8_t)((((x / 8) ^ (y / 8)) & 1) ? 220 : 30); q[3] = 255;
		}
	for (int p = 0; p < BAYER_PATTERNS; p++) {
		int score[BAYER_PATTERNS], chroma[BAYER_PATTERNS];
		bayer_mosaic(pic, W, H, (enum BayerPattern)p, raw);
		const int found = bayer_find(raw, pic, W, H, 1, out, score, chroma);
		int margin = 1;
		for (int o = 0; o < BAYER_PATTERNS; o++) if (o != p && score[o] + chroma[o] + 100 > score[p] + chroma[p]) margin = 0;
		char what[120];
		snprintf(what, sizeof what, "finder recovers %s (scores %d/%d/%d/%d, margin over 100)", bayer_name((enum BayerPattern)p),
		         score[0], score[1], score[2], score[3]);
		check(what, found == p && margin);
	}
	/* 2b. The colour differences separate a pattern from its red/blue swap:
	 * GRBG and GBRG put green on the same sites, so their channel scores share
	 * the green term and chroma[] must clearly prefer the true one. */
	for (unsigned y = 0; y < H; y++)
		for (unsigned x = 0; x < W; x++) {
			uint8_t *q = pic + (y * W + x) * 4;
			const int t = (int)((x * 3 + y * 2) % 128);
			q[0] = (uint8_t)(60 + t); q[1] = (uint8_t)(100 + t / 2); q[2] = (uint8_t)(180 - t); q[3] = 255;
		}
	{
		int score[BAYER_PATTERNS], chroma[BAYER_PATTERNS];
		bayer_mosaic(pic, W, H, BAYER_GRBG, raw);
		const int found = bayer_find(raw, pic, W, H, 1, out, score, chroma);
		char what[160];
		snprintf(what, sizeof what, "R/B swap told apart by colour differences: found %s (channel %d/%d, colour %d/%d for GRBG/GBRG)",
		         bayer_name((enum BayerPattern)found), score[1], score[2], chroma[1], chroma[2]);
		check(what, found == BAYER_GRBG && chroma[1] > chroma[2] + 100);
	}
	for (int i = 0; i < W * H; i++) pic[i * 4] = pic[i * 4 + 2] = pic[i * 4 + 1];
	check("a grey picture has a colour spread of 0", bayer_colour_spread(pic, W, H, 1) == 0);
	/* 2c. The decision across orientations (bayer_decide, the production code). */
	{
		static uint8_t oriented[W * H * 4];
		/* Mirror-symmetric scene: RGGB as captured and BGGR mirrored match equally. */
		for (unsigned y = 0; y < H; y++)
			for (unsigned x = 0; x < W; x++) {
				uint8_t *q = pic + (y * W + x) * 4;
				q[0] = (uint8_t)(20 + 3 * x); q[1] = (uint8_t)(40 + 3 * y); q[2] = (uint8_t)(20 + 3 * (63 - x)); q[3] = 255;
			}
		bayer_mosaic(pic, W, H, BAYER_RGGB, raw);
		BayerDecision d = bayer_decide(raw, pic, W, H, 4, 1500, 8, 100, oriented, out);
		char what[160];
		snprintf(what, sizeof what, "mirror-symmetric scene refused as ambiguous (verdict %d, %s, margin %d)", (int)d.verdict,
		         bayer_name((enum BayerPattern)d.pattern), d.margin);
		check(what, d.verdict == BAYER_AMBIGUOUS);
		/* Asymmetric scene: one order, decided. */
		for (unsigned y = 0; y < H; y++)
			for (unsigned x = 0; x < W; x++) {
				uint8_t *q = pic + (y * W + x) * 4;
				q[0] = (uint8_t)(x * 4); q[1] = (uint8_t)(y * 5); q[2] = (uint8_t)((((x / 8) ^ (y / 8)) & 1) ? 220 : 30); q[3] = 255;
			}
		bayer_mosaic(pic, W, H, BAYER_GBRG, raw);
		d = bayer_decide(raw, pic, W, H, 4, 1500, 8, 100, oriented, out);
		snprintf(what, sizeof what, "asymmetric scene decided as GBRG as captured (verdict %d, %s, %s, margin %d)", (int)d.verdict,
		         bayer_name((enum BayerPattern)d.pattern), bayer_orientation_name(d.orientation), d.margin);
		check(what, d.verdict == BAYER_DECIDED && d.pattern == BAYER_GBRG && d.orientation == 0);
	}
	/* 2d. The final verdict: a measured failure outranks a later exit request. */
	{
		const char *why;
		BayerDecision ok_d = { BAYER_DECIDED, BAYER_BGGR, 0, 500, 40, { { 0 } }, { { 0 } } };
		BayerDecision dark = ok_d, grey = ok_d, amb = ok_d;
		dark.verdict = BAYER_NOT_ALIGNED; grey.verdict = BAYER_TOO_GREY; amb.verdict = BAYER_AMBIGUOUS;
		check("low score (not aligned) then quit -> FAIL", camera_raw_verdict(0, 1, &dark, 1, 0, 0, 300, &why) == CAMERA_RAW_V_FAIL);
		check("low spread (grey) then quit -> FAIL", camera_raw_verdict(0, 1, &grey, 1, 0, 0, 300, &why) == CAMERA_RAW_V_FAIL);
		check("low margin (ambiguous) then quit -> FAIL", camera_raw_verdict(0, 1, &amb, 1, 0, 0, 300, &why) == CAMERA_RAW_V_FAIL);
		check("cleanup error then quit -> FAIL", camera_raw_verdict(-5, 1, &ok_d, 1, 0, 40, 300, &why) == CAMERA_RAW_V_FAIL);
		check("decided, then a clean quit during live view -> QUIT", camera_raw_verdict(0, 1, &ok_d, 1, 0, 40, 300, &why) == CAMERA_RAW_V_QUIT);
		check("quit before measuring -> QUIT", camera_raw_verdict(0, 0, &ok_d, 1, 0, 0, 300, &why) == CAMERA_RAW_V_QUIT);
		check("no camera -> NO_CAMERA", camera_raw_verdict(0, 0, &ok_d, 0, 1, 0, 300, &why) == CAMERA_RAW_V_NO_CAMERA);
		check("decided, all frames -> OK", camera_raw_verdict(0, 1, &ok_d, 0, 0, 300, 300, &why) == CAMERA_RAW_V_OK);
		check("decided, frames short without quit -> FAIL", camera_raw_verdict(0, 1, &ok_d, 0, 0, 120, 300, &why) == CAMERA_RAW_V_FAIL);
		check("grey without quit -> FAIL", camera_raw_verdict(0, 1, &grey, 0, 0, 0, 300, &why) == CAMERA_RAW_V_FAIL);
	}
	/* 3. Bad arguments. */
	check("odd width refused", bayer_rgba(raw, W - 1, H, BAYER_RGGB, out) == -1);
	check("height below 2 refused", bayer_rgba(raw, W, 0, BAYER_RGGB, out) == -1);
	check("unknown pattern refused", bayer_rgba(raw, W, H, (enum BayerPattern)7, out) == -1);
	check("null buffer refused", bayer_rgba(NULL, W, H, BAYER_RGGB, out) == -1);
	printf("camera-raw-bayer: %s\n", failures ? "FAIL" : "PASS");
	return failures ? 1 : 0;
}
