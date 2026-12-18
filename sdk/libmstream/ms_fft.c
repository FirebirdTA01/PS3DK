/* libmstream: the equaliser's block filter (see ms_fft.h).
 *
 * The forward transform leaves the bins in bit-reversed order and the inverse
 * takes them in that order, so nothing is ever reordered. */
#include <math.h>
#include "ms_fft.h"

#define N MS_EQ_BLOCK

float ms_eq_window[MS_EQ_BLOCK];
static float tw_re[N / 2], tw_im[N / 2];
static unsigned short band_of[N];   /* the band of each bit-reversed bin; MS_EQ_BANDS for the removed one */

void ms_eq_tables(void)
{
	for (int i = 0; i < N / 2; i++) {
		const float a = 6.28318531f * (float)i / (float)N;
		tw_re[i] = cosf(a);
		tw_im[i] = -sinf(a);
	}
	for (int i = 0; i < N; i++) {
		const float c = i < N / 2 ? tw_re[i] : -tw_re[i - N / 2];
		ms_eq_window[i] = 0.5f - 0.46f * c;
		int k = 0;
		for (int b = 1, r = N >> 1; r; b <<= 1, r >>= 1) if (i & b) k |= r;
		band_of[i] = (unsigned short)(k <= N / 2 ? k : N - k);   /* bins above the middle mirror those below */
	}
}

static inline __attribute__((always_inline)) void forward(float *re, float *im)
{
	for (int half = N / 2, stride = 1; half; half >>= 1, stride <<= 1)
		for (int at = 0; at < N; at += 2 * half)
			for (int j = 0; j < half; j++) {
				const int p = at + j, q = p + half;
				const float wr = tw_re[j * stride], wi = tw_im[j * stride];
				const float dr = re[p] - re[q], di = im[p] - im[q];
				re[p] += re[q]; im[p] += im[q];
				re[q] = dr * wr - di * wi; im[q] = dr * wi + di * wr;
			}
}

static inline __attribute__((always_inline)) void inverse(float *re, float *im)
{
	for (int half = 1, stride = N / 2; half < N; half <<= 1, stride >>= 1)
		for (int at = 0; at < N; at += 2 * half)
			for (int j = 0; j < half; j++) {
				const int p = at + j, q = p + half;
				const float wr = tw_re[j * stride], wi = -tw_im[j * stride];
				const float tr = re[q] * wr - im[q] * wi, ti = re[q] * wi + im[q] * wr;
				re[q] = re[p] - tr; im[q] = im[p] - ti;
				re[p] += tr; im[p] += ti;
			}
}

void ms_eq_filter(float *re, float *im, const float *bands)
{
	forward(re, im);
	for (int i = 0; i < N; i++) {
		const float g = band_of[i] < MS_EQ_BANDS ? bands[band_of[i]] * (1.0f / (float)N) : 0.0f;
		re[i] *= g; im[i] *= g;
	}
	inverse(re, im);
}

#ifdef MS_FX_WORKER   /* only the worker with effects is larger for these */

/* The place of bin k after forward() (and of k before inverse()). */
static unsigned reversed(unsigned k)
{
	unsigned r = 0;
	for (unsigned b = 1, t = N >> 1; t; b <<= 1, t >>= 1) if (k & b) r |= t;
	return r;
}

/* With x = a + i b, the spectra of the two real blocks are A = (X[k] + conj X[N - k]) / 2
 * and B = (X[k] - conj X[N - k]) / 2i. */
void ms_fx_forward(float *a, float *b, float *re, float *im)
{
	for (int i = 0; i < N; i++) { re[i] = a[i]; im[i] = b ? b[i] : 0.0f; }
	forward(re, im);
	for (unsigned k = 0; k < N / 2; k++) {
		const unsigned p = reversed(k), q = reversed((N - k) & (N - 1));
		a[2 * k] = 0.5f * (re[p] + re[q]);
		a[2 * k + 1] = 0.5f * (im[p] - im[q]);
		if (b) {
			b[2 * k] = 0.5f * (im[p] + im[q]);
			b[2 * k + 1] = 0.5f * (re[q] - re[p]);
		}
	}
}

void ms_fx_inverse(const float *a, const float *b, const float *bands, float *x, float *y)
{
	for (unsigned k = 0; k < N / 2; k++) {
		const unsigned p = reversed(k), q = reversed((N - k) & (N - 1));
		const float g = (bands ? bands[k] : 1.0f) * (1.0f / (float)N);
		const float ar = a[2 * k] * g, ai = k ? a[2 * k + 1] * g : 0.0f;
		const float br = b ? b[2 * k] * g : 0.0f, bi = b && k ? b[2 * k + 1] * g : 0.0f;
		x[p] = ar - bi; y[p] = ai + br;
		if (k) { x[q] = ar + bi; y[q] = br - ai; }
	}
	x[1] = y[1] = 0.0f;   /* bin 512, reversed: not there (measured) */
	inverse(x, y);
}
#endif
