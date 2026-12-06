/* hello-ppu-camera-raw: Bayer demosaic and pattern finder (bayer.h). */
#include "bayer.h"
#include <math.h>

static const char *const names[BAYER_PATTERNS] = { "RGGB", "GRBG", "GBRG", "BGGR" };
const char *bayer_name(enum BayerPattern p) { return (unsigned)p < BAYER_PATTERNS ? names[p] : "?"; }

/* Colour (0 R, 1 G, 2 B) of the site at (x, y). */
static int site(enum BayerPattern p, unsigned x, unsigned y)
{
	static const int cell[BAYER_PATTERNS][4] = { { 0, 1, 1, 2 }, { 1, 0, 2, 1 }, { 1, 2, 0, 1 }, { 2, 1, 1, 0 } };
	return cell[p][(y & 1) * 2 + (x & 1)];
}

/* Mirror an index into [0, n): -1 -> 1, n -> n - 2 (keeps the Bayer phase). */
static unsigned mirror(int i, unsigned n)
{
	if (i < 0) return (unsigned)-i;
	if ((unsigned)i >= n) return 2 * n - 2 - (unsigned)i;
	return (unsigned)i;
}

static unsigned at(const uint8_t *raw, unsigned w, unsigned h, int x, int y)
{
	return raw[(size_t)mirror(y, h) * w + mirror(x, w)];
}

int bayer_rgba(const uint8_t *raw, unsigned w, unsigned h, enum BayerPattern p, uint8_t *rgba)
{
	if (!raw || !rgba || (unsigned)p >= BAYER_PATTERNS || w < 2 || h < 2 || (w & 1) || (h & 1)) return -1;
	for (unsigned y = 0; y < h; y++)
		for (unsigned x = 0; x < w; x++) {
			const int c = site(p, x, y), X = (int)x, Y = (int)y;
			const unsigned self = at(raw, w, h, X, Y);
			const unsigned cross = at(raw, w, h, X - 1, Y) + at(raw, w, h, X + 1, Y) + at(raw, w, h, X, Y - 1) +
			                       at(raw, w, h, X, Y + 1);
			const unsigned diag = at(raw, w, h, X - 1, Y - 1) + at(raw, w, h, X + 1, Y - 1) +
			                      at(raw, w, h, X - 1, Y + 1) + at(raw, w, h, X + 1, Y + 1);
			const unsigned horiz = at(raw, w, h, X - 1, Y) + at(raw, w, h, X + 1, Y);
			const unsigned vert = at(raw, w, h, X, Y - 1) + at(raw, w, h, X, Y + 1);
			unsigned v[3];
			if (c == 1) {                        /* green site: R and B from the row and column neighbours */
				const int row_has_red = site(p, x ^ 1, y) == 0;
				v[1] = self;
				v[0] = (row_has_red ? horiz : vert) / 2;
				v[2] = (row_has_red ? vert : horiz) / 2;
			} else {                             /* red or blue site: green from the cross, the other from the diagonals */
				v[c] = self;
				v[1] = (cross + 2) / 4;
				v[2 - c] = (diag + 2) / 4;
			}
			uint8_t *d = rgba + ((size_t)y * w + x) * 4;
			d[0] = (uint8_t)v[0]; d[1] = (uint8_t)v[1]; d[2] = (uint8_t)v[2]; d[3] = 255;
		}
	return 0;
}

void bayer_mosaic(const uint8_t *rgba, unsigned w, unsigned h, enum BayerPattern p, uint8_t *raw)
{
	for (unsigned y = 0; y < h; y++)
		for (unsigned x = 0; x < w; x++) raw[(size_t)y * w + x] = rgba[((size_t)y * w + x) * 4 + site(p, x, y)];
}

/* Normalised cross-correlation of two sample streams (0 if either is flat). */
typedef struct Ncc { double sa, sb, saa, sbb, sab, n; } Ncc;
static void ncc_add(Ncc *k, double a, double b) { k->sa += a; k->sb += b; k->saa += a * a; k->sbb += b * b; k->sab += a * b; k->n += 1; }
static double ncc(const Ncc *k)
{
	const double va = k->saa - k->sa * k->sa / k->n, vb = k->sbb - k->sb * k->sb / k->n;
	return (va > 0 && vb > 0) ? (k->sab - k->sa * k->sb / k->n) / sqrt(va * vb) : 0;
}

int bayer_find(const uint8_t *raw, const uint8_t *ref, unsigned w, unsigned h, unsigned step, uint8_t *scratch,
               int score[BAYER_PATTERNS], int chroma[BAYER_PATTERNS])
{
	if (!step) return -1;
	int best = -1;
	for (int p = 0; p < BAYER_PATTERNS; p++) {
		if (bayer_rgba(raw, w, h, (enum BayerPattern)p, scratch)) return -1;
		Ncc ch[3] = { { 0, 0, 0, 0, 0, 0 } }, rg = { 0, 0, 0, 0, 0, 0 }, bg = { 0, 0, 0, 0, 0, 0 };
		for (unsigned y = 1; y + 1 < h; y += step)
			for (unsigned x = 1; x + 1 < w; x += step) {
				const uint8_t *a = scratch + ((size_t)y * w + x) * 4, *b = ref + ((size_t)y * w + x) * 4;
				for (int c = 0; c < 3; c++) ncc_add(&ch[c], a[c], b[c]);
				ncc_add(&rg, (double)a[0] - a[1], (double)b[0] - b[1]);
				ncc_add(&bg, (double)a[2] - a[1], (double)b[2] - b[1]);
			}
		score[p] = (int)lround((ncc(&ch[0]) + ncc(&ch[1]) + ncc(&ch[2])) * 1000);
		chroma[p] = (int)lround((ncc(&rg) + ncc(&bg)) * 1000);
		/* Channels place green; the colour differences tell red from blue. */
		if (best < 0 || score[p] + chroma[p] > score[best] + chroma[best]) best = p;
	}
	return best;
}

int bayer_colour_spread(const uint8_t *ref, unsigned w, unsigned h, unsigned step)
{
	double s = 0, ss = 0, n = 0;
	for (unsigned y = 0; y < h; y += step)
		for (unsigned x = 0; x < w; x += step) {
			const uint8_t *b = ref + ((size_t)y * w + x) * 4;
			const double d = (double)b[0] - b[2];
			s += d; ss += d * d; n += 1;
		}
	return n ? (int)lround(sqrt(ss / n - (s / n) * (s / n))) : 0;
}

const char *bayer_orientation_name(int o)
{
	static const char *const n[4] = { "as captured", "mirrored", "flipped", "mirrored+flipped" };
	return o >= 0 && o < 4 ? n[o] : "?";
}

static void orient_copy(const uint8_t *src, unsigned w, unsigned h, int o, uint8_t *dst)
{
	for (unsigned y = 0; y < h; y++)
		for (unsigned x = 0; x < w; x++) {
			const unsigned sx = (o & 1) ? w - 1 - x : x, sy = (o & 2) ? h - 1 - y : y;
			const uint8_t *a = src + ((size_t)sy * w + sx) * 4;
			uint8_t *b = dst + ((size_t)y * w + x) * 4;
			b[0] = a[0]; b[1] = a[1]; b[2] = a[2]; b[3] = a[3];
		}
}

BayerDecision bayer_decide(const uint8_t *raw, const uint8_t *yuv, unsigned w, unsigned h, unsigned step,
                           int min_channel, int min_spread, int min_margin, uint8_t *oriented, uint8_t *scratch)
{
	BayerDecision d;
	int best_total[BAYER_PATTERNS], best_orient[BAYER_PATTERNS];
	d.verdict = BAYER_ERROR; d.pattern = -1; d.orientation = -1; d.margin = 0; d.spread = 0;
	for (int p = 0; p < BAYER_PATTERNS; p++) { best_total[p] = -100000; best_orient[p] = -1; }
	for (int o = 0; o < 4; o++) {
		orient_copy(yuv, w, h, o, oriented);
		if (bayer_find(raw, oriented, w, h, step, scratch, d.score[o], d.chroma[o]) < 0) return d;
		for (int p = 0; p < BAYER_PATTERNS; p++)
			if (d.score[o][p] + d.chroma[o][p] > best_total[p]) { best_total[p] = d.score[o][p] + d.chroma[o][p]; best_orient[p] = o; }
	}
	int win = 0, second = -1;
	for (int p = 1; p < BAYER_PATTERNS; p++) if (best_total[p] > best_total[win]) win = p;
	for (int p = 0; p < BAYER_PATTERNS; p++) if (p != win && (second < 0 || best_total[p] > best_total[second])) second = p;
	d.pattern = win;
	d.orientation = best_orient[win];
	d.margin = best_total[win] - best_total[second];
	d.spread = bayer_colour_spread(yuv, w, h, step);   /* the spread does not depend on orientation */
	if (d.score[d.orientation][win] < min_channel) d.verdict = BAYER_NOT_ALIGNED;
	else if (d.spread < min_spread) d.verdict = BAYER_TOO_GREY;
	else if (d.margin < min_margin) d.verdict = BAYER_AMBIGUOUS;
	else d.verdict = BAYER_DECIDED;
	return d;
}

enum CameraRawVerdict camera_raw_verdict(int error_rc, int measured, const BayerDecision *d, int quit, int no_camera,
                                         unsigned shown, unsigned want, const char **why)
{
	*why = 0;
	if (error_rc) { *why = "error"; return CAMERA_RAW_V_FAIL; }
	if (measured && d->verdict != BAYER_DECIDED) {
		*why = d->verdict == BAYER_TOO_GREY ? "too grey" : d->verdict == BAYER_NOT_ALIGNED ? "frames do not line up"
		     : d->verdict == BAYER_AMBIGUOUS ? "ambiguous order" : "pattern search";
		return CAMERA_RAW_V_FAIL;
	}
	if (quit) return CAMERA_RAW_V_QUIT;
	if (no_camera) return CAMERA_RAW_V_NO_CAMERA;
	if (!measured) { *why = "not measured"; return CAMERA_RAW_V_FAIL; }
	if (shown != want) { *why = "incomplete"; return CAMERA_RAW_V_FAIL; }
	return CAMERA_RAW_V_OK;
}
