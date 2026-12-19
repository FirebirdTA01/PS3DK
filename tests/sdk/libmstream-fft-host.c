/* Host test of the equaliser's block filter against the plain definition. */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "ms_fft.h"

#define N MS_EQ_BLOCK
static float a[N + 1], b[N + 1], bands[MS_EQ_BANDS];
static double want[N];

/* the filter by definition: the response h of the bands, applied circularly */
static void define(const float *x)
{
	static double h[N], c[N];
	for (int n = 0; n < N; n++) c[n] = cos(2 * M_PI * n / N);
	for (int n = 0; n < N; n++) {
		h[n] = bands[0];
		for (int k = 1; k < MS_EQ_BANDS; k++) h[n] += 2.0 * bands[k] * c[(k * n) % N];
		h[n] /= N;
	}
	for (int n = 0; n < N; n++) {
		want[n] = 0;
		for (int m = 0; m < N; m++) want[n] += x[m] * h[(n - m + N) % N];
	}
}

static double worst(const float *x)
{
	double w = 0;
	for (int n = 0; n < N; n++) { const double d = fabs(x[n] - want[n]); if (!(d <= w)) w = d; }
	return w;
}

int main(void)
{
	int bad = 0;
	unsigned r = 1;
	ms_eq_tables();
	for (int t = 0; t < 4; t++) {
		static float xa[N], xb[N];
		for (int n = 0; n < N; n++) {
			r = r * 1103515245u + 12345u; xa[n] = (float)((int)(r >> 16 & 0x7fff) - 16384) / 16384.0f;
			r = r * 1103515245u + 12345u; xb[n] = t == 1 ? 0.0f : (float)((int)(r >> 16 & 0x7fff) - 16384) / 16384.0f;
		}
		for (int k = 0; k < MS_EQ_BANDS; k++)
			bands[k] = t == 0 ? 1.0f : t == 1 ? (k == 100) : t == 2 ? (float)k / 256.0f : (k % 7 == 0 || k == 511 ? 1.5f : 0.1f);
		memcpy(a, xa, sizeof xa); memcpy(b, xb, sizeof xb); a[N] = b[N] = 77.0f;
		ms_eq_filter(a, b, bands);
		define(xa); const double wa = worst(a);
		define(xb); const double wb = worst(b);
		const int ok = wa < 4e-6 && wb < 4e-6 && a[N] == 77.0f && b[N] == 77.0f;
		printf("%s bands %d: largest difference %.2g and %.2g\n", ok ? "ok  " : "FAIL", t, wa, wb);
		bad += !ok;
	}
	printf("libmstream-fft: %s\n", bad ? "FAIL" : "PASS");
	return bad != 0;
}
