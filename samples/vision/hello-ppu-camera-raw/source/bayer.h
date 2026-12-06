#ifndef BAYER_H
#define BAYER_H
/* Bayer RAW8 to byte RGBA (bilinear, integer, mirrored borders) and a
 * pattern finder that compares the four possible orders with a picture
 * of the same scene.  Pure C: the sample runs it on the PPU and a
 * host test checks it (tests/sdk/camera-raw-bayer-test.sh). */
#include <stddef.h>
#include <stdint.h>

/* Colour of the top-left 2x2 cell, row by row: e.g. BAYER_GRBG = G R / B G. */
enum BayerPattern { BAYER_RGGB, BAYER_GRBG, BAYER_GBRG, BAYER_BGGR, BAYER_PATTERNS };
const char *bayer_name(enum BayerPattern);

/* raw: width x height bytes (pitch = width); rgba: width x height x 4.
 * width and height even and at least 2.  Returns 0, or -1 on bad arguments. */
int bayer_rgba(const uint8_t *raw, unsigned width, unsigned height, enum BayerPattern, uint8_t *rgba);

/* Mosaic an RGBA picture with a pattern (for tests and synthetic frames). */
void bayer_mosaic(const uint8_t *rgba, unsigned width, unsigned height, enum BayerPattern, uint8_t *raw);

/* Score of each pattern, scaled by 1000, sampled on a grid every `step`
 * pixels against the YUV picture: score[] is the sum over R, G and B
 * of the normalised cross-correlation (at most 3000; it places the green
 * sites), chroma[] the sum for R-G and B-G (at most 2000; it tells red from
 * blue).  The best pattern maximises score + chroma.  scratch is width x
 * height x 4 bytes.  Returns the best pattern, or -1. */
int bayer_find(const uint8_t *raw, const uint8_t *yuv_rgba, unsigned width, unsigned height, unsigned step,
               uint8_t *scratch, int score[BAYER_PATTERNS], int chroma[BAYER_PATTERNS]);

/* Standard deviation of R - B over the YUV picture: how much colour the scene
 * has to tell red from blue with (a grey scene is near 0). */
int bayer_colour_spread(const uint8_t *yuv_rgba, unsigned width, unsigned height, unsigned step);

#endif
