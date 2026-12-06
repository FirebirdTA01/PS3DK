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

/* The decision.  The YUV picture is tried as captured, mirrored, flipped and
 * both (the RAW and YUV paths need not share an orientation; a mirror flips
 * the column phase).  For every order its best total (channel + colour
 * difference) over all orientations is kept; the winner is the order with
 * the highest, and its margin is over the best DIFFERENT order, so a scene
 * that matches two orders equally in two orientations is ambiguous, while
 * one order winning in two orientations is not.  Accepted when the winner's
 * channel score is at least min_channel (the frames line up), the colour
 * spread at least min_spread and the margin at least min_margin. */
enum BayerVerdict { BAYER_DECIDED, BAYER_NOT_ALIGNED, BAYER_TOO_GREY, BAYER_AMBIGUOUS, BAYER_ERROR };
typedef struct BayerDecision {
	enum BayerVerdict verdict;
	int pattern, orientation;                 /* winner; orientation 0..3 = as captured, mirrored, flipped, both */
	int margin, spread;
	int score[4][BAYER_PATTERNS], chroma[4][BAYER_PATTERNS];   /* per orientation */
} BayerDecision;
const char *bayer_orientation_name(int);
/* oriented and scratch are each width x height x 4 bytes. */
BayerDecision bayer_decide(const uint8_t *raw, const uint8_t *yuv_rgba, unsigned width, unsigned height, unsigned step,
                           int min_channel, int min_spread, int min_margin, uint8_t *oriented, uint8_t *scratch);

/* The sample's final verdict.  Order of precedence: a setup, capture or
 * cleanup error; a measured but undecided order (dark, grey, misaligned or
 * ambiguous) - never hidden by a later exit request; then a clean exit
 * request; then no camera; then success, which needs every live frame. */
enum CameraRawVerdict { CAMERA_RAW_V_OK, CAMERA_RAW_V_FAIL, CAMERA_RAW_V_QUIT, CAMERA_RAW_V_NO_CAMERA };
enum CameraRawVerdict camera_raw_verdict(int error_rc, int measured, const BayerDecision *decision, int quit,
                                         int no_camera, unsigned shown, unsigned want, const char **why);

#endif
