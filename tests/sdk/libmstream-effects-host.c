/* The ready-made effects of libmstream on the host: the calls that set them up and the sources of the
 * SPU programs, against references in double precision. */
#define _GNU_SOURCE
#include <complex.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

#include <cell/mstream.h>
#include <cell/mstream_effect.h>

#include "ms_fxlib.h"
#include "ms_names.h"

typedef void setup_fn(CellMSEffect *);
setup_fn setup_distortion, setup_softclip, setup_ringmod, setup_filter, setup_delay, setup_compressor;

static int last, failures;
void ms_set_error(int err) { last = err; }
#define CHECK(c, ...) do { if (!(c)) { failures++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
#define OK(call)  do { last = 1; const int r_ = (call); CHECK(r_ == 0 && last == 0, "%s = %d, error 0x%x", #call, r_, (unsigned)last); } while (0)
#define BAD(call) do { last = 1; const int r_ = (call); CHECK(r_ == -1 && last == CELL_MS_ERROR_INVAL, "%s = %d, error 0x%x", #call, r_, (unsigned)last); } while (0)

#define PI      3.14159265358979323846
#define BLOCKS  220                    /* over two turns of the delay's line */
#define SAMPLES ((BLOCKS + 1) * 512)
#define MEMORY  (8 * MS_FX_DELAY_BYTES)

static uint8_t *memory;                /* at an address that fits 32 bits, with guards */
static char param[256] __attribute__((aligned(16)));
static float in[8][SAMPLES], out[8][BLOCKS][1024] __attribute__((aligned(16)));

static void check_dma(const void *ls, uint32_t ea, uint32_t n)
{
	const uint32_t low = (uint32_t)(uintptr_t)memory;
	const int small = (n == 4 || n == 8) && !(ea & (n - 1)) && !(((uintptr_t)ls ^ ea) & 15);   /* what the SPU can transfer */
	if (((((uintptr_t)ls | ea | n) & 15) && !small) || !n || n > 16384 || ea < low || ea + n > low + MEMORY) { printf("FAIL transfer of %u bytes at +0x%x\n", n, ea - low); exit(1); }
}
static void *late;                    /* a setting that the application changes right after the next read */
static const float changed = -77;
void fx_get(void *ls, uint32_t ea, uint32_t n)
{
	check_dma(ls, ea, n);
	memcpy(ls, (void *)(uintptr_t)ea, n);
	if (late) { memcpy(late, &changed, sizeof changed); late = 0; }
}
void fx_put(const void *ls, uint32_t ea, uint32_t n) { check_dma(ls, ea, n); memcpy((void *)(uintptr_t)ea, ls, n); }

static void noise(float size)
{
	uint32_t x = 12345;
	for (int c = 0; c < 8; c++) for (int i = 0; i < SAMPLES; i++) { x = x * 1664525u + 1013904223u; in[c][i] = size * (float)(int32_t)x / 2147483648.0f; }
}

/* Calls the effect as the mixer does: one parameter block, work memory that does not keep its contents.
 * Only the SPU's part of the parameters is kept between blocks. */
static void run(setup_fn *setup, int blocks, int channels, int stream, int goes_on)
{
	static uint8_t work[40960] __attribute__((aligned(128)));
	static float a[1024] __attribute__((aligned(16)));
	CellMSEffect e;
	memset(&e, 0, sizeof e);
	setup(&e);
	CHECK(e.domain == CELL_MS_EFFECT_TIME && e.apply, "what the set-up fills in");
	for (int b = 0; b < blocks; b++) for (int c = 0; c < channels; c++) {
		char p[256] __attribute__((aligned(16)));
		CellMSEffectInfo info;
		memset(&info, 0, sizeof info);
		info.call = stream ? -1 : c; info.samples = 1024;
		memcpy(p, param, sizeof p);
		memset(work, 0xA5, sizeof work);
		if (!b && !c && e.init) e.init(p, work, &info);
		memcpy(a, in[c] + b * 512, sizeof a);
		memset(out[c][b], 0xFF, sizeof out[c][b]);
		const int r = e.apply(a, out[c][b], p, work, &info);
		CHECK(!r == !goes_on, "block %d returned %d", b, r);
		CHECK(!memcmp(p, param, CELL_MS_EFFECT_PARAM_OWN), "the PPU's part of the parameters changed");
		memcpy(param + CELL_MS_EFFECT_PARAM_OWN, p + CELL_MS_EFFECT_PARAM_OWN, sizeof p - CELL_MS_EFFECT_PARAM_OWN);
	}
}

static void compare(const char *what, int c, int blocks, const double *want, double allowed)
{
	double worst = 0;
	for (int b = 0; b < blocks; b++) for (int i = 0; i < 1024; i++) {
		const double e = fabs(out[c][b][i] - want[b * 512 + i]);
		if (!isfinite(e)) { CHECK(0, "%s, channel %d: block %d, sample %d is not a number", what, c, b, i); return; }
		if (e > worst) worst = e;
	}
	CHECK(worst <= allowed, "%s, channel %d: off by %g", what, c, worst);
}

static double want[SAMPLES];

static void distortion(void)
{
	static const CellMSFXDistortion set[] = { { 1, 0, 1, 0, 1, 0 }, { 0, 1, 1, 0, 1, 0 }, { 3, 2, 0.4f, 0, 1, 0 }, { 3, 2, 1, 0.3f, 1, 0 }, { 3, 2, 0.8f, 0.1f, 0.5f, 0.25f }, { 10, 10, 1, 0, 4, 1 } };
	noise(1.0f);
	for (size_t k = 0; k < sizeof set / sizeof *set; k++) {
		CellMSFXDistortion s = set[k], got;
		OK(cellMSFXDistortionInit(param, &s));
		OK(cellMSFXDistortionGet(param, &got));
		CHECK(!memcmp(&s, &got, sizeof s), "distortion %zu: get", k);
		run(setup_distortion, 2, 1, 1, 0);
		int near = 0;
		for (int i = 0; i < 1536; i++) {
			const double x = in[0][i], l = fabs(x), p = s.fA * l - s.fB * l * l;
			double w = fabs(p) < s.fGate ? 0 : x >= 0 ? fmin(p, s.fLimit) : p < s.fLimit ? -p : 0;
			want[i] = fmax(-1, fmin(1, w * s.fWetGain + x * s.fDryGain));
			/* on an edge a rounding decides */
			if (fabs(fabs(p) - s.fGate) < 1e-5 || fabs(p - s.fLimit) < 1e-5) { near++; want[i] = out[0][i / 512 > 1 ? 1 : i / 512][i / 512 > 1 ? i - 512 : i % 512]; }
		}
		CHECK(near < 20, "distortion %zu: %d samples on an edge", k, near);
		if (near) for (int i = 0; i < 512; i++) if (out[0][0][512 + i] != out[0][1][i]) CHECK(0, "distortion %zu: the halves differ at %d", k, i);
		compare("distortion", 0, 2, want, 2e-6);
	}
	BAD(cellMSFXDistortionInit(0, (CellMSFXDistortion *)set)); BAD(cellMSFXDistortionSet(param, 0)); BAD(cellMSFXDistortionGet(param, 0));
}

static void softclip(void)
{
	noise(1.5f);
	memset(param, 0, sizeof param);
	OK(cellMSFXSoftClipInit(param, &(CellMSFXSoftClipper){ 1, 1 }, 8));
	for (int c = 0; c < 8; c++) OK(cellMSFXSoftClipSet(param, &(CellMSFXSoftClipper){ 0.25f * (float)(c + 1), 2.0f / (float)(c + 1) }, c));
	run(setup_softclip, 2, 8, 0, 0);
	for (int c = 0; c < 8; c++) {
		for (int i = 0; i < 1536; i++) {
			const double u = fabs(in[c][i]) * 0.25 * (c + 1), v = u < 1.0 / 3 ? 2 * u : u < 2.0 / 3 ? (3 - (2 - 3 * u) * (2 - 3 * u)) / 3 : 1;
			want[i] = copysign(fmin(1, v * 2.0 / (c + 1)), in[c][i]);
		}
		compare("soft clip", c, 2, want, 1e-6);
	}
	OK(cellMSFXSoftClipSet(param, &(CellMSFXSoftClipper){ 3, 4 }, -1));
	for (int c = 0; c < 16; c++) CHECK(((float *)param)[c] == (c & 1 ? 4.0f : 3.0f), "soft clip: -1 sets all channels");
	BAD(cellMSFXSoftClipSet(param, &(CellMSFXSoftClipper){ 1, 1 }, 8)); BAD(cellMSFXSoftClipSet(param, 0, 0)); BAD(cellMSFXSoftClipSet(0, &(CellMSFXSoftClipper){ 1, 1 }, 0));
	BAD(cellMSFXSoftClipInit(param, &(CellMSFXSoftClipper){ 1, 1 }, 0)); BAD(cellMSFXSoftClipInit(param, &(CellMSFXSoftClipper){ 1, 1 }, 9));
}

static void ringmod(void)
{
	static const double hz[8] = { 100, 440, 1000, 5000, 11999, 23999, 0.5, 48100 };
	noise(0.5f);
	OK(cellMSFXRingModInit(param, 440, 1));
	for (int c = 0; c < 8; c++) { OK(cellMSFXRingModSetFrequency(param, (float)hz[c], c)); OK(cellMSFXRingModSetAmplitude(param, 0.5f * (float)(c + 1), c)); }
	float f = 0, a = 0;
	OK(cellMSFXRingModGetFrequency(param, &f, 3)); OK(cellMSFXRingModGetAmplitude(param, &a, 3));
	CHECK(f == 5000 && a == 2, "ring modulator: get %g %g", f, a);
	run(setup_ringmod, 40, 8, 0, 0);
	for (int c = 0; c < 8; c++) {
		for (int i = 0; i < 41 * 512; i++) want[i] = fmax(-1, fmin(1, in[c][i] * 0.5 * (c + 1) * sin(2 * PI * fmod(hz[c] * i / 48000, 1))));
		compare("ring modulator", c, 40, want, 4e-2 * 0.5 * (c + 1) * 0.5);
	}
	for (int i = 0; i < 1024; i++) want[i] = fmax(-1, fmin(1, in[0][i] * 0.5 * sin(2 * PI * 100.0 * i / 48000)));
	compare("ring modulator, first block", 0, 1, want, 1e-6);
	static const float odd[] = { NAN, INFINITY, -INFINITY, 1e30f, -1e30f, -100, 4.7e9f };
	for (int k = 0; k < 7; k++) {
		OK(cellMSFXRingModInit(param, odd[k], 1));
		run(setup_ringmod, 2, 1, 1, 0);
		for (int i = 0; i < 1536; i++) want[i] = k < 5 ? 0 : k == 5 ? -in[0][i] * sin(2 * PI * 100.0 * i / 48000) : out[0][i / 512 > 1][i / 512 > 1 ? i - 512 : i];
		compare("ring modulator at an odd frequency", 0, 2, want, k == 6 ? 1 : 1e-5);
	}
	OK(cellMSFXRingModSetFrequency(param, 7, -1)); OK(cellMSFXRingModSetAmplitude(param, 9, -1));
	for (int c = 0; c < 16; c++) CHECK(((float *)param)[c] == (c & 1 ? 9.0f : 7.0f), "ring modulator: -1 sets all channels");
	BAD(cellMSFXRingModInit(0, 1, 1)); BAD(cellMSFXRingModSetFrequency(param, 1, 8)); BAD(cellMSFXRingModSetAmplitude(param, 1, -2));
	BAD(cellMSFXRingModGetFrequency(param, &f, -1)); BAD(cellMSFXRingModGetAmplitude(param, &a, 8)); BAD(cellMSFXRingModGetAmplitude(param, 0, 0));
}

static double size_at(const ms_fx_factors *f, double hz)
{
	const double complex z = cexp(-I * 2 * PI * hz / 48000);
	return cabs((f->b0 + f->b1 * z + f->b2 * z * z) / (1 - f->na1 * z - f->na2 * z * z));
}

static void same(const char *what, double got, double expected) { CHECK(fabs(got - expected) < 2e-3 * (1 + expected), "%s: %g, not %g", what, got, expected); }

static void recursion(const ms_fx_factors *f, const double *x, double *y, int n)
{
	for (int i = 0; i < n; i++)
		y[i] = !f->on ? x[i] : f->b0 * x[i] + (i > 0 ? f->b1 * x[i - 1] + f->na1 * y[i - 1] : 0) + (i > 1 ? f->b2 * x[i - 2] + f->na2 * y[i - 2] : 0);
}

static CellMSFXFilter filter_of(CELL_MSFX_FILTERMODE m, float hz, float q, float db) { return (CellMSFXFilter){ m, hz, q, db }; }

static void filter(void)
{
	static const double at = 3000, q = 2.5, db = 9;
	const double g = pow(10, db / 20), e = exp(-2 * PI * at / 48000), away = cabs(1 - e * cexp(-I * 2 * PI * at / 48000));
	const ms_fx_filter_channel *ch = (const ms_fx_filter_channel *)memory;
	CHECK(cellMSFXFilterGetNeededMemorySize(1) == 384 && cellMSFXFilterGetNeededMemorySize(8) == 384, "filter memory");
	BAD(cellMSFXFilterGetNeededMemorySize(0)); BAD(cellMSFXFilterGetNeededMemorySize(9));
	noise(0.5f);
	for (int m = 0; m <= CELL_MSFX_FILTERMODE_LOWPASS_RESONANT_NORMALIZED; m++) {
		CellMSFXFilter s = filter_of((CELL_MSFX_FILTERMODE)m, (float)at, (float)q, (float)db), got;
		memset(param, 0xA5, sizeof param);
		OK(cellMSFXFilterInit(param, memory, &s));
		OK(cellMSFXFilterGet(param, &got, 7));
		CHECK(!memcmp(&s, &got, sizeof s), "filter %d: get", m);
		const ms_fx_factors *f = &ch[5].factors;
		const double low = f->on ? size_at(f, 0) : 1, mid = f->on ? size_at(f, at) : 1, top = f->on ? size_at(f, 24000) : 1;
		char name[64];
		double l = 1, c = 1, t = 1;
		switch (m) {
		case CELL_MSFX_FILTERMODE_LOWPASS_RESONANT: c = q; t = 0; break;
		case CELL_MSFX_FILTERMODE_HIGHPASS_RESONANT: l = 0; c = q; break;
		case CELL_MSFX_FILTERMODE_BANDPASS_PEAK: l = t = 0; c = g; break;
		case CELL_MSFX_FILTERMODE_BANDPASS_ZERO: l = t = 0; break;
		case CELL_MSFX_FILTERMODE_NOTCH: c = 0; break;
		case CELL_MSFX_FILTERMODE_PEAK: c = g; break;
		case CELL_MSFX_FILTERMODE_HIGHSHELF: c = sqrt(g); t = g; break;
		case CELL_MSFX_FILTERMODE_LOWSHELF: c = sqrt(g); l = g; break;
		case CELL_MSFX_FILTERMODE_LOWPASS_ONEPOLE: c = (1 - e) / away; t = (1 - e) / (1 + e); break;
		case CELL_MSFX_FILTERMODE_HIGHPASS_ONEPOLE: l = 0; c = (1 + e) * sin(PI * at / 48000) / away; break;
		case CELL_MSFX_FILTERMODE_LOWPASS_RESONANT_NORMALIZED: l = pow(0.7 / q, 0.25); c = q * l; t = 0; break;
		default: break;
		}
		snprintf(name, sizeof name, "filter %d at 0 Hz", m); same(name, low, l);
		snprintf(name, sizeof name, "filter %d at its frequency", m); same(name, mid, c);
		snprintf(name, sizeof name, "filter %d at 24000 Hz", m); same(name, top, t);
		if (m == CELL_MSFX_FILTERMODE_ALLPASS) { same("all-pass", size_at(f, 1000), 1); CHECK(fabs(f->b0 - 1) > 0.05, "the all-pass does nothing"); }
		/* the program against the recursion, with a filter of its own for each channel */
		for (int k = 0; k < 8; k++) { s.fFrequency = 500.0f + 2500.0f * (float)k; OK(cellMSFXFilterSet(param, &s, k)); }
		run(setup_filter, 6, 8, 0, 0);
		for (int k = 0; k < 8; k++) {
			static double x[SAMPLES];
			for (int i = 0; i < 7 * 512; i++) x[i] = in[k][i];
			recursion(&ch[k].factors, x, want, 7 * 512);
			compare("filter", k, 6, want, 6e-5);
		}
	}
	/* a stream is channel 0; -1 sets every channel; a quiet Q of 0.7 or less is not changed */
	CellMSFXFilter s = filter_of(CELL_MSFX_FILTERMODE_LOWPASS_RESONANT_NORMALIZED, 800, 0.7f, 0);
	OK(cellMSFXFilterSet(param, &s, -1));
	for (int k = 0; k < 8; k++) same("-1", size_at(&ch[k].factors, 0), 1);
	/* settings with no meaning do not make the sound grow */
	const float odd[][2] = { { 0, 1 }, { 24000, 1 }, { 30000, 1 }, { -5, 1 }, { 1000, 0 }, { 1000, -1 }, { NAN, 1 }, { 1000, NAN } };
	for (int k = 0; k < 8; k++) {
		s = filter_of(CELL_MSFX_FILTERMODE_LOWPASS_RESONANT, odd[k][0], odd[k][1], 0);
		OK(cellMSFXFilterInit(param, memory, &s));
		run(setup_filter, 40, 1, 1, 0);
		for (int i = 0; i < 1024; i++) if (!(fabsf(out[0][39][i]) < 1000)) { CHECK(0, "filter at %g Hz, Q %g grows", odd[k][0], odd[k][1]); break; }
	}
	/* a change while it plays to the ends of the range, then silence: what was played before dies away */
	static float keep[SAMPLES];
	memcpy(keep, in[0], sizeof keep);
	memset(in[0], 0, sizeof in[0]);
	in[0][511] = 0.5f;
	static const float ends[] = { 0, -1, 1e-6f, 0.01f, 1.92f, 23998.44f, 23999.999f, 24000, 1e9f };
	for (int m = 1; m <= CELL_MSFX_FILTERMODE_LOWPASS_RESONANT_NORMALIZED; m++) for (int k = 0; k < 9; k++) {
		s = filter_of(CELL_MSFX_FILTERMODE_LOWPASS_RESONANT, 2000, 0.7f, 6);
		OK(cellMSFXFilterInit(param, memory, &s));
		run(setup_filter, 1, 1, 1, 0);
		s.FilterMode = (CELL_MSFX_FILTERMODE)m; s.fFrequency = ends[k];
		OK(cellMSFXFilterSet(param, &s, 0));
		const float first = in[0][511];
		in[0][511] = 0;
		run(setup_filter, 100, 1, 1, 0);
		in[0][511] = first;
		float peak = 0;
		for (int i = 0; i < 1024; i++) peak = isfinite(out[0][99][i]) ? fmaxf(peak, fabsf(out[0][99][i])) : INFINITY;
		CHECK(peak < 1e-3f, "filter %d set to %g Hz while it plays still sounds at %g", m, ends[k], peak);
		/* and it is the gain that the filter has there */
		const int low = ends[k] < 12000, pass = m != CELL_MSFX_FILTERMODE_BANDPASS_PEAK && m != CELL_MSFX_FILTERMODE_BANDPASS_ZERO;
		const int lowpass = m == CELL_MSFX_FILTERMODE_LOWPASS_RESONANT || m == CELL_MSFX_FILTERMODE_LOWPASS_ONEPOLE || m == CELL_MSFX_FILTERMODE_LOWPASS_RESONANT_NORMALIZED;
		const int highpass = m == CELL_MSFX_FILTERMODE_HIGHPASS_RESONANT || m == CELL_MSFX_FILTERMODE_HIGHPASS_ONEPOLE;
		double expected = !pass || (low && lowpass) || (!low && highpass) ? 0 : 1;
		if (m == (low ? CELL_MSFX_FILTERMODE_HIGHSHELF : CELL_MSFX_FILTERMODE_LOWSHELF)) expected = pow(10, 6 / 20.0);
		const int onepole = m == CELL_MSFX_FILTERMODE_LOWPASS_ONEPOLE || m == CELL_MSFX_FILTERMODE_HIGHPASS_ONEPOLE;
		if ((low && ends[k] < 1) || !onepole) same("at an end of the range", size_at(&ch[0].factors, 12000), expected);
	}
	for (int k = 1; k <= 150; k++) for (int end = 0; end < 2; end++) for (int q = 0; q < 2; q++) {   /* where the rounding matters */
		s = filter_of(CELL_MSFX_FILTERMODE_LOWPASS_RESONANT, 2000, 0.7f, 0);
		in[0][511] = 0.5f;
		OK(cellMSFXFilterInit(param, memory, &s));
		run(setup_filter, 1, 1, 1, 0);
		s.fFrequency = end ? 24000 - 0.12f * (float)k : 0.12f * (float)k; s.fResonance = q ? 1 : 0.7f;
		OK(cellMSFXFilterSet(param, &s, 0));
		in[0][511] = 0;
		run(setup_filter, 100, 1, 1, 0);
		float peak = 0;
		for (int i = 0; i < 1024; i++) peak = isfinite(out[0][99][i]) ? fmaxf(peak, fabsf(out[0][99][i])) : INFINITY;
		CHECK(peak < 1e-3f, "filter at %g Hz, Q %g still sounds at %g", s.fFrequency, s.fResonance, peak);
	}
	memcpy(in[0], keep, sizeof keep);
	for (int k = 0; k < 2; k++) {
		s = filter_of(CELL_MSFX_FILTERMODE_PEAK, 1000, k ? 1e30f : 1, k ? 3 : 1e9f);      /* no end of resonance, of gain */
		OK(cellMSFXFilterInit(param, memory, &s));
		run(setup_filter, 100, 1, 1, 0);
		for (int i = 0; i < 1024; i++) if (!(fabsf(out[0][99][i]) < (k ? 1000 : 1e11f))) { CHECK(0, "filter with odd settings %d: %g", k, out[0][99][i]); break; }
	}
	s = filter_of(CELL_MSFX_FILTERMODE_LFE_6_POLE, 1000, 1, 0);
	BAD(cellMSFXFilterInit(param, memory, &s)); s.FilterMode = (CELL_MSFX_FILTERMODE)99; BAD(cellMSFXFilterInit(param, memory, &s)); s.FilterMode = CELL_MSFX_FILTERMODE_OFF;
	BAD(cellMSFXFilterInit(0, memory, &s)); BAD(cellMSFXFilterInit(param, 0, &s)); BAD(cellMSFXFilterInit(param, memory, 0));
	OK(cellMSFXFilterInit(param, memory, &s)); BAD(cellMSFXFilterSet(param, &s, 8)); BAD(cellMSFXFilterSet(param, &s, -2)); BAD(cellMSFXFilterGet(param, &s, -1));
}

static CellMSFXDelay delay_of(float a, float b, float c, float d)
{
	CellMSFXDelay s;
	memset(&s, 0, sizeof s);
	s.TapDelayMs[0] = a; s.TapDelayMs[1] = b; s.TapDelayMs[2] = c; s.TapDelayMs[3] = d;
	s.InputVolume = 1;
	for (int t = 0; t < 4; t++) { s.TapVolume[t] = 0.2f + 0.1f * (float)t; s.TapFeedback[t] = 0.3f - 0.1f * (float)t; }
	return s;
}

static void step(const ms_fx_factors *f, const double *x, double *y, int i)
{
	y[i] = !f->on ? x[i] : f->b0 * x[i] + (i > 0 ? f->b1 * x[i - 1] + f->na1 * y[i - 1] : 0) + (i > 1 ? f->b2 * x[i - 2] + f->na2 * y[i - 2] : 0);
}

/* one sample after the other, with the filters' factors from the memory */
static void delay_reference(int c, const CellMSFXDelay *s, int n)
{
	static double x[SAMPLES], f1[SAMPLES], f2[SAMPLES], line[SAMPLES], old[4][SAMPLES], tap[4][SAMPLES];
	const ms_fx_delay_set *set = &((const ms_fx_delay_head *)memory)[c].set;
	for (int i = 0; i < n; i++) {
		x[i] = (double)in[c][i] * s->InputVolume;
		step(&set->in[0], x, f1, i); step(&set->in[1], f1, f2, i);
		line[i] = f2[i]; want[i] = (double)in[c][i] * s->DryVolume;
		for (int t = 0; t < 4; t++) {
			const int d = (int)(s->TapDelayMs[t] * 48) / 4 * 4;
			old[t][i] = i >= d ? line[i - d] : 0;
			step(&set->tap[t], old[t], tap[t], i);
			want[i] += tap[t][i] * s->TapVolume[t];
			line[i] += tap[t][i] * s->TapFeedback[t];
		}
	}
}

static void delay(void)
{
	CHECK(cellMSFXDelayGetNeededMemorySize(1) == 192960 && cellMSFXDelayGetNeededMemorySize(8) == 8 * 192960, "delay memory");
	BAD(cellMSFXDelayGetNeededMemorySize(0)); BAD(cellMSFXDelayGetNeededMemorySize(9));
	noise(0.5f);
	CellMSFXDelay s[8] = {
		delay_of(5.4f, 5.4f, 5.5f, 6), delay_of(10, 10.6f, 10.7f, 11), delay_of(21.3f, 21.4f, 5.4f, 16.1f), delay_of(12, 17.3f, 22.6f, 27.9f),
		delay_of(1000, 999.9f, 500, 7), delay_of(5.4f, 1000, 8, 9), delay_of(13, 14, 15, 16), delay_of(250, 300, 350, 400) };
	s[3].InFilters[0] = filter_of(CELL_MSFX_FILTERMODE_LOWPASS_RESONANT, 2000, 1, 0);
	s[3].InFilters[1] = filter_of(CELL_MSFX_FILTERMODE_HIGHPASS_RESONANT, 500, 1, 0);
	s[3].TapFilters[2] = filter_of(CELL_MSFX_FILTERMODE_PEAK, 3000, 2, 6); s[3].TapFeedback[2] = 0.05f;
	s[3].DryVolume = 0.5f; s[3].InputVolume = 0.7f;
	s[5].TapFilters[0] = filter_of(CELL_MSFX_FILTERMODE_LOWPASS_ONEPOLE, 2000, 1, 0);
	s[6].DryVolume = 1;
	memset(memory, 0xA5, MEMORY);
	OK(cellMSFXDelayInit(param, memory, &s[0], 8));
	for (int c = 1; c < 8; c++) OK(cellMSFXDelaySetParams(memory, &s[c], c));
	run(setup_delay, BLOCKS, 8, 0, 1);
	for (int c = 0; c < 8; c++) { delay_reference(c, &s[c], SAMPLES); compare("delay", c, BLOCKS, want, 2e-5); }
	/* channels without a delay pass, and a stream is channel 0 */
	OK(cellMSFXDelayInit(param, memory, &s[3], 1));
	CHECK(((const ms_fx_delay_param *)param)->channels == 1, "delay channels");
	run(setup_delay, 4, 1, 1, 1);
	delay_reference(0, &s[3], 5 * 512); compare("delay of a stream", 0, 4, want, 1e-5);
	/* -1 sets the channels there are */
	OK(cellMSFXDelayInit(param, memory, &s[0], 2));
	uint8_t after[256]; memcpy(after, memory + 2 * sizeof(ms_fx_delay_head), sizeof after);
	OK(cellMSFXDelaySetParams(memory, &s[6], -1));
	for (int c = 0; c < 2; c++) CHECK(((const ms_fx_delay_head *)memory)[c].set.dry == 1, "delay: -1 sets channel %d", c);
	CHECK(!memcmp(after, memory + 2 * sizeof(ms_fx_delay_head), sizeof after), "delay: -1 wrote past the channels");
	BAD(cellMSFXDelaySetParams(memory, &s[6], 2)); BAD(cellMSFXDelaySetParams(memory, &s[6], -2)); BAD(cellMSFXDelaySetParams(0, &s[6], 0)); BAD(cellMSFXDelaySetParams(memory, 0, 0));
	CellMSFXDelay e = delay_of(5.333f, 10, 10, 10); BAD(cellMSFXDelayInit(param, memory, &e, 1));
	CHECK(((const ms_fx_delay_param *)param)->channels == 0, "a delay that was refused does not run");
	e = delay_of(10, 10, 10, 0); e.TapVolume[3] = 0; BAD(cellMSFXDelayInit(param, memory, &e, 1));
	e = delay_of(10, 10, 10, NAN); BAD(cellMSFXDelayInit(param, memory, &e, 1));
	e = delay_of(1001, 10, 10, 5000); OK(cellMSFXDelayInit(param, memory, &e, 1));
	run(setup_delay, 4, 1, 1, 1);
	BAD(cellMSFXDelayInit(param, memory, &e, 0)); BAD(cellMSFXDelayInit(param, memory, &e, 9)); BAD(cellMSFXDelayInit(0, memory, &e, 1)); BAD(cellMSFXDelayInit(param, 0, &e, 1)); BAD(cellMSFXDelayInit(param, memory, 0, 1));
	e = delay_of(10, 10, 10, 10); e.TapFilters[1].FilterMode = CELL_MSFX_FILTERMODE_LFE_8_POLE; BAD(cellMSFXDelayInit(param, memory, &e, 1));
}

/* Runs one block through the measuring and then the changing effect. */
static CellMSFXCompressorInfo *record;
static void compress(float *spectrum, float *result, int channels)
{
	static uint8_t work[4096] __attribute__((aligned(16)));
	char calc[256] __attribute__((aligned(16))) = { 0 }, change[256] __attribute__((aligned(16))) = { 0 };
	CellMSEffect e;
	CellMSEffectInfo info;
	memset(&e, 0, sizeof e); memset(&info, 0, sizeof info); info.samples = 1024;
	const CellMSFXCompressorInfo keep = *record;
	OK(cellMSFXCompressorInitCalc(calc, record)); OK(cellMSFXCompressorInitApply(change, record));
	CHECK(record->CompressorCur == 1 && record->multBy == record->makeupGain, "compressor: a new start");
	record->CompressorCur = keep.CompressorCur;
	setup_compressor(&e);
	CHECK(e.domain == CELL_MS_EFFECT_FREQUENCY && !e.init, "what the compressor's set-up fills in");
	for (int c = 0; c < channels; c++) {
		info.call = c;
		CHECK(e.apply(spectrum, result, calc, work, &info) == 0, "compressor goes on");
		CHECK(!memcmp(spectrum, result, 4096), "the measuring effect changed the sound");
	}
	(void)e.apply(spectrum, result, change, work, &info);
}

static void compressor(void)
{
	static const struct { int first, last; float ratio, threshold, attack, release, makeup, knee; } set[] = {
		{ 0, 511, 0.25f, -20, 0, 0, 1, 0 }, { 0, 511, 0.5f, -26, 0.05f, 0.2f, 2, 12 }, { 100, 201, 0, -30, 0, 0.3f, 1.5f, 6 },
		{ 7, 7, 0.25f, -40, 0.01f, 0.01f, 1, 0 }, { 300, 290, 0.25f, -20, 0, 0, 3, 0 }, { 0, 511, 1.5f, -20, 0.03f, 0, 1, 3 }, { -5, 900, 0.25f, -20, 0, 0, 1, 0 } };
	static float x[1024] __attribute__((aligned(16))), y[1024] __attribute__((aligned(16)));
	record = (CellMSFXCompressorInfo *)memory;
	for (size_t k = 0; k < sizeof set / sizeof *set; k++) {
		double now = 1;
		memset(record, 0, sizeof *record);
		record->firstBand = set[k].first; record->lastBand = set[k].last; record->ratio = set[k].ratio; record->threshold = set[k].threshold;
		record->attack = set[k].attack; record->release = set[k].release; record->makeupGain = set[k].makeup; record->softKnee = set[k].knee;
		record->CompressorCur = 1; record->flags = 0x1234567;
		for (int b = 0; b < 60; b++) {
			const double size = b % 30 < 15 ? 0.05 * pow(1.4, b % 15) : 0.02;
			for (int i = 0; i < 1024; i++) x[i] = (float)(size * in[b % 8][b * 31 + i]);
			if (b == 59) memset(x, 0, sizeof x);
			const int channels = b % 3 == 2 ? 2 : 1;
			double sum = 0;
			for (int i = 0; i < 1024; i++) if (i / 2 >= set[k].first && i / 2 <= set[k].last) sum += (double)x[i] * x[i];
			const double power = 0.00338291 * sqrt(sum), over = sum > 0 ? 20 * log10(power) - set[k].threshold : -999, w = set[k].knee;
			const double cut = over >= w / 2 ? over : over > -w / 2 ? (over + w / 2) * (over + w / 2) / (2 * w) : 0, target = pow(10, (set[k].ratio - 1) * cut / 20);
			for (int c = 0; c < channels; c++) { const double t = target < now ? set[k].attack : set[k].release; now += (target - now) * (t > 0 ? fmin(1, 1024.0 / 48000 / t) : 1); }
			compress(x, y, channels);
			CHECK(fabs(record->AnalysisPower - power) <= 3e-6 * (power + 1e-3), "compressor %zu.%d: power %g, not %g", k, b, record->AnalysisPower, power);
			CHECK(fabs(record->CompressorCur - now) <= 1e-5 * now && fabs(record->multBy - now * set[k].makeup) <= 4e-5 * now, "compressor %zu.%d: gain %g, not %g", k, b, record->CompressorCur, now);
			for (int i = 0; i < 1024; i++) {
				const int inside = i / 2 >= set[k].first && i / 2 <= set[k].last;
				if (y[i] != (inside ? x[i] * record->multBy : x[i])) { CHECK(0, "compressor %zu.%d: band %d", k, b, i / 2); break; }
			}
		}
		CHECK(record->flags == 0x1234567 && record->ratio == set[k].ratio, "the settings changed");
	}
	/* settings that are not numbers leave a sound that is one */
	record->threshold = -40; record->ratio = NAN; record->attack = NAN; record->release = NAN;
	for (int i = 0; i < 1024; i++) x[i] = in[0][i];
	compress(x, y, 1);
	for (int i = 0; i < 1024; i++) if (!isfinite(y[i])) { CHECK(0, "compressor with odd settings"); break; }
	record->ratio = 0.25f; record->attack = record->release = 0;
	/* the effect writes its own fields only: here the application raises the threshold meanwhile */
	char p[256] __attribute__((aligned(16))) = { 0 };
	static uint8_t work[4096] __attribute__((aligned(16)));
	CellMSEffect e; CellMSEffectInfo info; memset(&e, 0, sizeof e); memset(&info, 0, sizeof info);
	setup_compressor(&e);
	OK(cellMSFXCompressorInitCalc(p, record));
	late = &record->threshold;
	(void)e.apply(x, y, p, work, &info);
	CHECK(late == 0 && record->threshold == -77, "the effect wrote over a setting");
	/* every setting, also those that share a quadword with what the effect writes */
	void *const all[] = { &record->firstBand, &record->lastBand, &record->ratio, &record->threshold, &record->attack,
		&record->release, &record->makeupGain, &record->softKnee, &record->flags };
	for (int k = 0; k < 9; k++) {
		const CellMSFXCompressorInfo before = *record;
		late = all[k];
		compress(x, y, 1);
		CHECK(late == 0 && memcmp(all[k], &changed, sizeof changed) == 0, "the effect wrote over setting %d", k);
		*record = before;
	}
	BAD(cellMSFXCompressorInitCalc(0, record)); BAD(cellMSFXCompressorInitCalc(p, 0)); BAD(cellMSFXCompressorInitApply(0, record)); BAD(cellMSFXCompressorInitApply(p, 0));
}

int main(void)
{
	void *const at = (void *)(uintptr_t)0x20000000;
	memory = mmap(at, MEMORY, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (memory != at) { printf("SETUP: no memory at a 32-bit address\n"); return 2; }
	distortion(); softclip(); ringmod(); filter(); delay(); compressor();
	printf(failures ? "%d checks failed\n" : "effects: all checks passed\n", failures);
	return failures != 0;
}
