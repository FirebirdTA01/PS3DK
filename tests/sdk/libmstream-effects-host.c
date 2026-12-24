/* The ready-made effects of libmstream on the host: the calls that set them up and the sources of the
 * SPU programs, against references in double precision. */
#define _GNU_SOURCE
#include <complex.h>
#include <fenv.h>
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
setup_fn setup_distortion, setup_softclip, setup_ringmod, setup_filter, setup_delay, setup_reverb, setup_compressor, setup_multi_compressor, setup_multi_compressor_TD, setup_para_eq, setup_eq, setup_meter, setup_aux_send, setup_aux_return;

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

/* One block with the memory as it is. */
static void run_from(setup_fn *setup, const float *from, int b)
{
	static uint8_t work[40960] __attribute__((aligned(128)));
	static float a[1024] __attribute__((aligned(16)));
	CellMSEffect e;
	CellMSEffectInfo info;
	memset(&e, 0, sizeof e); memset(&info, 0, sizeof info);
	setup(&e); info.samples = 1024;
	memcpy(a, from, sizeof a); memset(work, 0xA5, sizeof work);
	e.apply(a, out[0][b], param, work, &info);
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
	/* z b = b + deep d, z c = -(c + wide d), d = x - b - c */
	const double complex z = cexp(I * 2 * PI * hz / 48000);
	if (hz == 0) return fabs((double)f->low);
	if (hz == 24000) return fabs((double)f->high);
	const double complex b = f->deep / (z - 1), c = -f->wide / (z + 1), d = 1 / (1 + b + c);
	return cabs(d * (f->first + f->low * b + f->high * c));
}

static void same(const char *what, double got, double expected) { CHECK(fabs(got - expected) < 2e-3 * (1 + expected), "%s: %g, not %g", what, got, expected); }

/* one sample; `held` is what the integrators hold */
static double step(const ms_fx_factors *f, double x, double held[2])
{
	if (!f->on) return x;
	const double c = held[0], b = held[1], d = x - b - c;
	held[0] = -(c + f->wide * d); held[1] = b + f->deep * d;
	return f->first * d + f->low * b + f->high * c;
}

static void recursion(const ms_fx_factors *f, const double *x, double *y, int n)
{
	double held[2] = { 0, 0 };
	for (int i = 0; i < n; i++) y[i] = step(f, x[i], held);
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
		if (m == CELL_MSFX_FILTERMODE_ALLPASS) { same("all-pass", size_at(f, 1000), 1); CHECK(f->first < 0.95, "the all-pass does nothing"); }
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
	/* a new corner while it plays: b stays, and g c */
	{
		static double x[1024];
		double held[2] = { 0, 0 };
		s = filter_of(CELL_MSFX_FILTERMODE_LOWPASS_RESONANT, 6000, 2, 0);
		OK(cellMSFXFilterInit(param, memory, &s));
		for (int i = 0; i < 512; i++) step(&ch[0].factors, in[0][i], held);
		run(setup_filter, 1, 1, 1, 0);
		const double g = ch[0].factors.g;
		s.fFrequency = 300;
		OK(cellMSFXFilterSet(param, &s, 0));
		held[0] *= g / ch[0].factors.g;
		for (int i = 0; i < 1024; i++) x[i] = step(&ch[0].factors, in[0][i], held);
		run(setup_filter, 1, 1, 1, 0);
		double worst = 0;
		for (int i = 0; i < 1024; i++) worst = fmax(worst, fabs(out[0][0][i] - x[i]));
		CHECK(worst < 1e-5, "a new corner while it plays: %g away", worst);
	}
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

/* one sample after the other, with the filters' factors from the memory */
static void delay_reference(int c, const CellMSFXDelay *s, int n)
{
	static double line[SAMPLES];
	double held[6][2] = { { 0 } };
	const ms_fx_delay_set *set = &((const ms_fx_delay_head *)memory)[c].set;
	for (int i = 0; i < n; i++) {
		line[i] = step(&set->in[1], step(&set->in[0], (double)in[c][i] * s->InputVolume, held[0]), held[1]); want[i] = (double)in[c][i] * s->DryVolume;
		for (int t = 0; t < 4; t++) {
			const int d = (int)(s->TapDelayMs[t] * 48) / 4 * 4;
			const double tap = step(&set->tap[t], i >= d ? line[i - d] : 0, held[2 + t]);
			want[i] += tap * s->TapVolume[t];
			line[i] += tap * s->TapFeedback[t];
		}
	}
}

/* The small end of a steep shelf, settled: a steady sound for the high one, one at half the rate for the low one.
 * The other end has up to 1e10 times as much, and none of that may be left.  The SPU rounds towards zero. */
static void ends_of_shelves(void)
{
	static float keep[SAMPLES];
	memcpy(keep, in[0], sizeof keep);
	for (int k = 0; k < 16; k++) {
		const int low = k & 1, minus = k >> 1 & 1, turns = low ^ minus;
		CellMSFXFilter s = filter_of(low ? CELL_MSFX_FILTERMODE_LOWSHELF : CELL_MSFX_FILTERMODE_HIGHSHELF, 12000, 0.7f, (k & 4 ? 120.0f : 200.0f) * (minus ? -1.0f : 1.0f));
		const double gain = minus ? pow(10, s.fGain / 20.0) : 1;
		for (int i = 0; i < SAMPLES; i++) in[0][i] = turns && (i & 1) ? -1 : 1;
		OK(cellMSFXFilterInit(param, memory, &s));
		fesetround(k & 8 ? FE_TOWARDZERO : FE_TONEAREST);
		run(setup_filter, 128, 1, 1, 0);
		fesetround(FE_TONEAREST);
		double worst = 0;
		for (int i = 0; i < 1024; i++) { const double e = fabs(out[0][127][i] - gain * (double)in[0][i]); if (!(e <= worst)) worst = e; }
		CHECK(worst <= 1e-2 * gain, "shelf %d at its small end: %g away from %g", k, worst, gain);
	}
	memcpy(in[0], keep, sizeof keep);
}

/* A filter of the delay that is switched off for a while goes on with what it held. */
static void delay_filters_off(void)
{
	const ms_fx_delay_past *past = &((const ms_fx_delay_head *)memory)->past;
	const ms_fx_past none = { 0, 0, 0, 0 };
	CellMSFXDelay s = delay_of(10, 12, 14, 16);
	noise(0.5f);
	for (int k = 0; k < 2; k++) s.InFilters[k] = filter_of(CELL_MSFX_FILTERMODE_LOWPASS_RESONANT, 12000, 0.7f, 0);
	for (int t = 0; t < 4; t++) s.TapFilters[t] = s.InFilters[0];
	OK(cellMSFXDelayInit(param, memory, &s, 1));
	run(setup_delay, 4, 1, 1, 1);
	const ms_fx_delay_past before = *past;
	for (int k = 0; k < 2; k++) s.InFilters[k].FilterMode = CELL_MSFX_FILTERMODE_OFF;
	for (int t = 0; t < 4; t++) s.TapFilters[t].FilterMode = CELL_MSFX_FILTERMODE_OFF;
	OK(cellMSFXDelaySetParams(memory, &s, 0));
	run(setup_delay, 2, 1, 1, 1);
	CHECK(past->at != before.at, "the delay stands still");
	for (int k = 0; k < 2; k++) CHECK(memcmp(&before.in[k], &none, sizeof none) && !memcmp(&past->in[k], &before.in[k], sizeof none), "input filter %d loses what it held while it is off", k);
	for (int t = 0; t < 4; t++) CHECK(memcmp(&before.tap[t], &none, sizeof none) && !memcmp(&past->tap[t], &before.tap[t], sizeof none), "tap filter %d loses what it held while it is off", t);
}

/* A corner that jumps from one end of the range to the other at every block adds nothing to the sound: after
 * one click it stays small and dies away, in each program that has these filters. */
static void jumping_corners(void)
{
	static const float pair[][2] = { { 20, 23980 }, { 12, 23988 }, { 100, 20000 }, { 500, 2000 } };
	static float keep[SAMPLES];
	memcpy(keep, in[0], sizeof keep);
	memset(in[0], 0, sizeof in[0]);
	for (int fx = 0; fx < 3; fx++) for (int m = 1; m <= CELL_MSFX_FILTERMODE_LOWPASS_RESONANT_NORMALIZED; m++) for (int k = 0; k < 4; k++) {
		double most = 0, end = 0;
		int finite = 1;
		for (int b = 0; b < 160; b++) {
			const CellMSFXFilter f = filter_of((CELL_MSFX_FILTERMODE)m, b < 80 ? pair[k][b & 1] : 2000, 0.7f, 6);
			CellMSFXParaEQ q;
			CellMSFXDelay d = delay_of(10, 10, 10, 10);
			memset(&q, 0, sizeof q); q.Filters[m & 3] = f;
			memset(d.TapFeedback, 0, sizeof d.TapFeedback); d.InFilters[m & 1] = f;
			if (fx == 0) OK(b ? cellMSFXFilterSet(param, &f, 0) : cellMSFXFilterInit(param, memory, &f));
			else if (fx == 1) OK(b ? cellMSFXParaEQSet(param, &q, 0) : cellMSFXParaEQInit(param, memory, &q, 1));
			else OK(b ? cellMSFXDelaySetParams(memory, &d, 0) : cellMSFXDelayInit(param, memory, &d, 1));
			in[0][600] = b == 0; in[0][88] = b == 1;     /* the same click in two blocks */
			run(fx == 0 ? setup_filter : fx == 1 ? setup_para_eq : setup_delay, 1, 1, 1, fx == 2);
			for (int i = 0; i < 1024; i++) {
				const double v = fabsf(out[0][0][i]);
				if (!isfinite(v)) finite = 0;
				if (v > most) most = v;
				if (b >= 150 && v > end) end = v;
			}
		}
		CHECK(finite && most < 8 && end < 1e-3, "program %d, filter %d between %g and %g Hz: %s, reaches %g, then %g", fx, m, pair[k][0], pair[k][1], finite ? "finite" : "not finite", most, end);
	}
	memcpy(in[0], keep, sizeof keep);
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

/* The reverb, one sample at a time: filters, reflections, three all-passes, eight lines that feed each other. */
static double unit_of(double v) { return v > 0 ? v < 1 ? v : 1 : 0; }
static double curve(double v, double at0, double at25, double at50, double at100)
{
	return v < 0.25 ? at0 + (at25 - at0) * v * 4 : v < 0.5 ? at25 + (at50 - at25) * (v - 0.25) * 4 : at50 + (at100 - at50) * (v - 0.5) * 2;
}
static double share(double v) { return v + v * (1 - v) * (1.387 * v - 0.533); }
/* Two poles, no resonance: the cookbook's filter. */
static void corner(double b[5], double hz, int high)
{
	const double w = 2 * PI * fmin(fmax(hz, 1), 23900) / 48000, cs = cos(w), a = sin(w) / (2 * 0.70710678118654752), a0 = 1 + a;
	b[0] = b[2] = (high ? 1 + cs : 1 - cs) / 2 / a0; b[1] = high ? -2 * b[0] : 2 * b[0];
	b[3] = 2 * cs / a0; b[4] = -(1 - a) / a0;
}
static void reverb_reference(int c, const CellMSFXReverbParams *s)
{
	double in2[2][5];
	corner(in2[0], s->fLowPassHz, 0); corner(in2[1], s->fHighPassHz, 1);
	static const int length[8] = { 1031, 1171, 1361, 1531, 1697, 1867, 2039, 2221 }, pass[3] = { 68, 124, 188 };
	static const int sign_in[8] = { 1, 1, -1, -1, -1, -1, 1, 1 }, sign_out[8] = { 1, -1, 1, 1, -1, 1, -1, -1 };
	static const struct { int at; double gain; int side; } tap[7] = {
		{ 1031, 0.188, -1 }, { 1277, -0.144, 1 }, { 1571, 0.166, 0 }, { 1873, -0.133, -1 }, { 3067, 0.221, 1 }, { 3389, -0.210, 0 }, { 5113, 0.210, -1 } };
	static const struct { int at; double gain; } feed[3] = { { 1801, 0.2 }, { 2609, -0.6 }, { 4111, 0.7 } };
	static double x[SAMPLES], v[3][SAMPLES], line[8][SAMPLES];
	const double room = unit_of(s->fRoomSize), damp = unit_of(s->fDamping), mix = unit_of(s->fEarlyLate), fb = unit_of(s->fFrontBack);
	const double pole = damp <= 0.5 ? 0.6 * damp : 0.3 + 0.4 * (damp - 0.5), loss = damp <= 0.5 ? 0 : 120 * (damp - 0.5);
	const int pre = (int)(fmin(fmax(s->fPreDelayMs, 0), 148) * 48), shift = (int)lround((0.5 - unit_of(s->fLeftRight)) * 6);
	const double rate = 1.333 - 1.254 * room;
	const double late = s->fWetVolume * share(mix) * 0.278 * curve(unit_of(s->fDiffusion), 1, 0.60, 0.44, 0.38) * curve(fb, 1.30, 1, 1, 1);
	double low[8] = { 0 }, gain[8], f[2][4] = { { 0 } };
	for (int i = 0; i < 8; i++) gain[i] = pow(10, -(3 * rate + loss / 20) * length[i] / 48000);
	for (int n = 0; n < SAMPLES; n++) {
		double a = in[c][n];
		for (int k = 0; k < 2; k++) {
			const double y = in2[k][0] * a + in2[k][1] * f[k][0] + in2[k][2] * f[k][1] + in2[k][3] * f[k][2] + in2[k][4] * f[k][3];
			f[k][1] = f[k][0]; f[k][0] = a; f[k][3] = f[k][2]; f[k][2] = y; a = y;
		}
		x[n] = a;
		double out1 = s->fDryVolume * (double)in[c][n], sum = 0, r[8];
		for (int t = 0; t < 7; t++) {
			const int at = pre + tap[t].at + tap[t].side * shift;
			if (n >= at) out1 += x[n - at] * tap[t].gain * s->fWetVolume * share(1 - mix) * (tap[t].at < 2400 ? curve(fb, 2.32, 1.57, 1, 1) : curve(fb, 1.42, 1.06, 1, 1));
		}
		a = 0;
		for (int t = 0; t < 3; t++) if (n >= pre + feed[t].at) a += x[n - pre - feed[t].at] * feed[t].gain;
		for (int k = 0; k < 3; k++) {
			const double old = n >= pass[k] ? v[k][n - pass[k]] : 0;
			v[k][n] = a + 0.62 * old;
			a = old - 0.62 * v[k][n];
		}
		for (int i = 0; i < 8; i++) {
			r[i] = low[i] = (1 - pole) * (n >= length[i] ? line[i][n - length[i]] : 0) + pole * low[i];
			sum += r[i];
			out1 += late * sign_out[i] * r[i];
		}
		for (int i = 0; i < 8; i++) line[i][n] = 0.5 * sign_in[i] * a + gain[i] * (r[i] - 0.25 * sum);
		want[n] = out1;
	}
}

static double energy(int c, int from, int to)
{
	double e = 0;
	for (int n = from; n < to; n++) e += (double)out[c][n / 512][n % 512] * out[c][n / 512][n % 512];
	return sqrt(e);
}

static void reverb(void)
{
	CHECK(cellMSFXReverbGetNeededMemorySize(1) == 108160 && cellMSFXReverbGetNeededMemorySize(8) == 865280, "reverb memory");
	BAD(cellMSFXReverbGetNeededMemorySize(0)); BAD(cellMSFXReverbGetNeededMemorySize(9)); BAD(cellMSFXReverbGetNeededMemorySize(-1));
	static const CellMSFXReverbParams base = { 1, 0, 0, 20000, 10, 0.5f, 0, 0, 0.5f, 0.5f, 0.5f }, s[8] = {
		{ 1, 0, 0, 20000, 10, 0.5f, 0, 0, 0.5f, 0.5f, 0.5f }, { 0.7f, 0.4f, 10, 5000, 200, 0, 0.25f, 0.25f, 0.25f, 0.25f, 0.25f },
		{ 1, 1, 148, 10000, 100, 1, 1, 1, 0.75f, 0, 0 }, { 0.5f, 0, 21.34f, 24000, 0, 0.25f, 0.5f, 0.5f, 0, 1, 1 },
		{ 1, 0, 50, 8000, 0, 0.75f, 0.75f, 0.1f, 1, 0.5f, 0.1f }, { 0, 1, 0, 100, 1000, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f },
		{ 1, 0, 1000, 20000, 10, 7, -3, 9, 5, -1, 4 }, { 1, 0, -5, 20000, 10, -1, 3, -1, -2, 8, -2 } };
	noise(0.5f);
	memset(memory, 0x5A, MEMORY);
	OK(cellMSFXReverbInit(param, memory, &s[0], 8));
	CHECK(memory[865280] == 0x5A && memory[MEMORY - 1] == 0x5A, "reverb: Init wrote past its memory");
	for (int c = 1; c < 8; c++) OK(cellMSFXReverbSetParams(memory, &s[c], c));
	run(setup_reverb, BLOCKS, 8, 0, 1);
	for (int c = 0; c < 8; c++) {
		reverb_reference(c, &s[c]);
		compare("reverb", c, BLOCKS, want, 3e-5);
	}
	CHECK(memory[865280] == 0x5A, "reverb: the effect wrote past its memory");
	/* the measured loudness of a click by time, 0 to 50, 50 to 200 and 200 to 900 ms after it, within 1 dB:
	 * the reflections alone, then the tail alone */
	static const double heard[2][3] = { { 0.296, 0.339, 0 }, { 0, 0.506, 0.456 } };
	memset(in, 0, sizeof in); in[0][600] = 1;
	for (int k = 0; k < 2; k++) {
		static const int from[4] = { 600, 3000, 10200, 43800 };
		CellMSFXReverbParams one = base;
		one.fEarlyLate = (float)k;
		OK(cellMSFXReverbInit(param, memory, &one, 1)); run(setup_reverb, 100, 1, 0, 1);
		for (int t = 0; t < 3; t++) {
			const double is = energy(0, from[t], from[t + 1]);
			CHECK(heard[k][t] > 0 ? fabs(20 * log10(is / heard[k][t])) < 1 : is < 0.05, "reverb: loudness %d %d is %g", k, t, is);
		}
	}
	/* the largest room stays bounded and dies away */
	CellMSFXReverbParams e = base; e.fRoomSize = 1; e.fEarlyLate = 1;
	in[0][600] = 0; for (int i = 0; i < 4800; i++) in[0][i] = i & 1 ? 1 : -1;
	OK(cellMSFXReverbInit(param, memory, &e, 1)); run(setup_reverb, BLOCKS, 1, 0, 1);
	const double soon = energy(0, 12000, 36000), later = energy(0, 88000, 112000);
	CHECK(soon > 0 && later < soon && later > soon * 0.2, "reverb: the largest room, %g then %g", soon, later);
	/* channels that are not set up pass, a stream is channel 0 */
	noise(0.5f);
	OK(cellMSFXReverbInit(param, memory, &s[1], 1)); run(setup_reverb, 40, 1, 1, 1);
	reverb_reference(0, &s[1]); compare("reverb of a stream", 0, 40, want, 3e-5);
	((ms_fx_reverb_param *)param)->channels = 0; run(setup_reverb, 2, 2, 0, 0);
	for (int i = 0; i < 1536; i++) want[i] = in[1][i];
	compare("reverb without a channel", 1, 2, want, 0);
	/* -1 is every channel that was set up, and no more */
	memset(memory, 0x5A, MEMORY);
	OK(cellMSFXReverbInit(param, memory, &base, 2)); OK(cellMSFXReverbSetParams(memory, &s[1], -1));
	for (int c = 0; c < 2; c++) CHECK(((const ms_fx_reverb_head *)(memory + c * 108160))->set.dry == 0.4f, "reverb: -1 sets channel %d", c);
	CHECK(memory[2 * 108160] == 0x5A && !memcmp(memory + 2 * 108160, memory + 2 * 108160 + 1, 1000), "reverb: -1 wrote past the channels");
	BAD(cellMSFXReverbSetParams(memory, &base, 2)); BAD(cellMSFXReverbSetParams(memory, &base, -2)); BAD(cellMSFXReverbSetParams(0, &base, 0)); BAD(cellMSFXReverbSetParams(memory, 0, 0));
	BAD(cellMSFXReverbInit(param, memory, &base, 0)); BAD(cellMSFXReverbInit(param, memory, &base, 9)); BAD(cellMSFXReverbInit(0, memory, &base, 1)); BAD(cellMSFXReverbInit(param, 0, &base, 1)); BAD(cellMSFXReverbInit(param, memory, 0, 1));
	/* corners that jump at every block add nothing to the sound, and it dies away */
	memset(in, 0, sizeof in); in[0][600] = 1;
	for (int k = 1; k < 4; k++) {
		e = base; e.fWetVolume = 1; e.fRoomSize = 0;
		OK(cellMSFXReverbInit(param, memory, &e, 1));
		double most = 0, end = 0;
		int finite = 1;
		for (int b = 0; b < 160; b++) {
			const float jump = b < 80 && b & 1 ? 23980 : 20;
			if (k & 1) e.fLowPassHz = b < 80 ? jump : 20000;
			if (k & 2) e.fHighPassHz = b < 80 ? jump : 10;
			OK(cellMSFXReverbSetParams(memory, &e, 0));
			memmove(in[1], in[0] + b * 512, 1024 * sizeof in[1][0]);
			run_from(setup_reverb, in[1], b);
			for (int i = 0; i < 1024; i++) { const double v = fabsf(out[0][b][i]); if (!isfinite(v)) finite = 0; if (v > most) most = v; if (b >= 150 && v > end) end = v; }
		}
		CHECK(finite && most < 2 && end < 0.01, "reverb: jumping corners %d: %s, reach %g, then %g", k, finite ? "finite" : "not finite", most, end);
	}
	/* volumes that are no finite numbers are 0, through both calls; others stay as they are */
	noise(0.5f);
	static const float strange[3] = { NAN, INFINITY, -INFINITY };
	for (int k = 0; k < 12; k++) {
		e = s[1]; e.fDryVolume = 1.5f; e.fWetVolume = -2;
		CellMSFXReverbParams zero = e;
		*(k & 1 ? &zero.fWetVolume : &zero.fDryVolume) = 0;
		const CellMSFXReverbParams good = e;
		*(k & 1 ? &e.fWetVolume : &e.fDryVolume) = strange[k / 4];
		OK(cellMSFXReverbInit(param, memory, k & 2 ? &good : &e, 1));
		if (k & 2) OK(cellMSFXReverbSetParams(memory, &e, 0));
		run(setup_reverb, 30, 1, 0, 1);
		reverb_reference(0, &zero); compare("reverb, a volume that is no number", 0, 30, want, 1e-4);
	}
	/* settings that are no numbers do no harm */
	e = (CellMSFXReverbParams){ 1, 0, NAN, NAN, NAN, NAN, NAN, NAN, NAN, NAN, NAN };
	OK(cellMSFXReverbInit(param, memory, &e, 1)); run(setup_reverb, 40, 1, 0, 1);
	for (int i = 0; i < 40 * 512; i++) if (!(fabsf(out[0][i / 512][i % 512]) < 100)) { CHECK(0, "reverb: NAN settings, sample %d is %g", i, out[0][i / 512][i % 512]); break; }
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
	record->firstBand = 0; record->lastBand = 511;            /* odd bands are for an effect that is set up already */
	OK(cellMSFXCompressorInitCalc(calc, record)); OK(cellMSFXCompressorInitApply(change, record));
	record->firstBand = keep.firstBand; record->lastBand = keep.lastBand;
	CHECK(record->CompressorCur == 1 && record->multBy == keep.multBy, "compressor: a new start, multBy %g", record->multBy);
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
	record->ratio = 0.25f; record->attack = record->release = 0; record->firstBand = 0; record->lastBand = 511;
	/* the effect writes its own fields only: here the application raises the threshold meanwhile */
	char p[256] __attribute__((aligned(16))) = { 0 };
	static uint8_t work[8192] __attribute__((aligned(16)));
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
	/* a set-up that is refused: the slot passes the sound, it does not go on with the record from before */
	for (int k = 0; k < 2; k++) {
		OK(cellMSFXCompressorInitCalc(p, record));
		record->firstBand = 600; if (k) BAD(cellMSFXCompressorInitCalc(p, record)); else BAD(cellMSFXCompressorInitApply(p, record));
		const CellMSFXCompressorInfo before = *record;
		memset(y, 0, sizeof y);
		(void)e.apply(x, y, p, work, &info);
		CHECK(!memcmp(x, y, 4096) && !memcmp(&before, record, sizeof before), "a compressor that was refused works on");
		record->firstBand = 0;
	}
}

/* Set-up with a record whose bands are not 0 <= first <= last <= 511 is refused, whatever else is in it (measured). */
static void bands(void)
{
	static const struct { int first, last, good; } set[] = { { 0, 0, 1 }, { 511, 511, 1 }, { 0, 511, 1 }, { -1, 511, 0 }, { 512, 512, 0 }, { 0, -1, 0 }, { 0, 512, 0 }, { 100, 50, 0 } };
	char p[256] __attribute__((aligned(16)));
	CellMSFXCompressorInfo *const r = (CellMSFXCompressorInfo *)memory;
	for (size_t k = 0; k < sizeof set / sizeof *set; k++) for (int at = 0; at < 2; at++) {
		memset(r, 0, 3 * sizeof *r);
		for (int c = 0; c < 3; c++) { r[c].lastBand = 511; r[c].CompressorCur = 0.5f; }
		r[2].firstBand = -1;                                  /* above the count: not looked at */
		r[at].firstBand = set[k].first; r[at].lastBand = set[k].last;
		if (set[k].good) {
			OK(cellMSFXMultiCompressorInitApply(p, r, 2)); OK(cellMSFXMultiCompressorInitCalc(p, r, 2)); OK(cellMSFXCompressorInitApply(p, r + at)); OK(cellMSFXCompressorInitCalc(p, r + at));
		} else {
			BAD(cellMSFXMultiCompressorInitApply(p, r, 2)); BAD(cellMSFXMultiCompressorInitCalc(p, r, 2)); BAD(cellMSFXCompressorInitApply(p, r + at)); BAD(cellMSFXCompressorInitCalc(p, r + at));
			CHECK(r[0].CompressorCur == 0.5f && r[1].CompressorCur == 0.5f, "a set-up that is refused changes the records");
		}
	}
}

/* One call of an effect on its own buffers. */
static float bus_in[8][1024] __attribute__((aligned(16))), bus_out[8][1024] __attribute__((aligned(16)));
static void bus(setup_fn *setup, const char *params, int c, int samples)
{
	static uint8_t work[8192] __attribute__((aligned(16)));
	CellMSEffect e; CellMSEffectInfo info;
	char p[256] __attribute__((aligned(16)));
	memset(&e, 0, sizeof e); memset(&info, 0, sizeof info); info.samples = samples; info.call = c;
	memset(work, 0xA5, sizeof work); memset(bus_out[c < 0 ? 0 : c], 0xFF, 4096);
	memcpy(p, params, sizeof p);
	setup(&e);
	CHECK(e.apply(bus_in[c < 0 ? 0 : c], bus_out[c < 0 ? 0 : c], p, work, &info) == 0 && !memcmp(p, params, sizeof p), "an effect goes on, parameters unchanged");
}

/* A short block: the effect writes that many samples, `bus` has filled the rest of the output with 0xFF. */
static void rest_untouched(int c, int samples, const char *name)
{
	for (int i = 4 * samples; i < 4096; i++) if (((const uint8_t *)bus_out[c])[i] != 0xFF) { CHECK(0, "%s: writes behind a block of %d samples, byte %d", name, samples, i); break; }
}

static void aux(void)
{
	char s[256] __attribute__((aligned(16))), r[256] __attribute__((aligned(16)));
	uint8_t *const sm = memory, *const rm = memory + 4096, *const other = memory + 65536;
	static double want[8][1024], other_want[1024];
	const float v[3] = { 0.5f, 0.25f, 2.0f }, changed_v[3] = { 1.0f, -0.5f, 0.125f };
	CellMSFXAuxSend a = { 2, 3 };
	noise(0.3f);
	memset(memory, 0xA5, 131072); memset(want, 0, sizeof want); memset(other_want, 0, sizeof other_want);
	for (int c = 1; c <= 8; c++) for (int n = 1; n < 10; n++) { a.nSendChannels = c; a.nSendsPerChannel = n; CHECK(cellMSFXAuxSendGetNeededMemorySize(&a) == (16 + 12 * c * n + 127) / 128 * 128, "aux send size %d %d", c, n); }
	for (int c = 1; c <= 8; c++) CHECK(cellMSFXAuxReturnGetNeededMemorySize(c) == 128 + 4096 * c && last == 0, "aux return size %d", c);
	a = (CellMSFXAuxSend){ 2, 3 };
	OK(cellMSFXAuxSendInit(s, sm, &a)); CHECK(sm[128] == 0xA5, "aux send: the set-up writes behind its memory");
	OK(cellMSFXAuxReturnInit(r, rm, 8, CELL_MS_SUBBUS_1)); CHECK(rm[32896] == 0xA5, "aux return: the set-up writes behind its memory");
	/* a return that is not set up yet, and channels it does not have, are left alone */
	OK(cellMSFXAuxSendSet(sm, 0, 2, other, 0, 1)); memcpy(bus_in[0], in[0], 4096); bus(setup_aux_send, s, 0, 1024);
	for (int i = 0; i < 65536; i++) if (other[i] != 0xA5) { CHECK(0, "aux send: writes to memory that is no return, byte %d", i); break; }
	char r1[256] __attribute__((aligned(16)));
	OK(cellMSFXAuxReturnInit(r1, other, 1, CELL_MS_SUBBUS_1));
	OK(cellMSFXAuxSendSet(sm, 0, 2, other, 1, 1)); bus(setup_aux_send, s, 0, 1024);
	for (int i = 4224; i < 12288; i++) if (other[i] != 0xA5) { CHECK(0, "aux send: writes behind the return, byte %d", i); break; }
	/* two sends of channel 0 go to one buffer, channel 1 goes there and elsewhere */
	for (int n = 6; n < 9; n++) {                             /* what would be channel 2 is in the memory, but not in use */
		const uint32_t to = (uint32_t)(uintptr_t)rm; const float one = 1;
		memcpy(sm + 16 + 8 * n, &to, 4); memcpy(sm + 20 + 8 * n, &one, 4);
	}
	for (int b = 0; b < 6; b++) {
		const int samples = b == 4 ? 512 : 1024;
		const float *vol = b < 2 ? v : changed_v;
		if (!b) { OK(cellMSFXAuxSendSet(sm, 0, 0, rm, 0, v[0])); OK(cellMSFXAuxSendSet(sm, 0, 1, rm, 0, v[1])); OK(cellMSFXAuxSendSet(sm, 0, 2, other, 0, v[2]));
			OK(cellMSFXAuxSendSet(sm, 1, 0, rm, 0, v[0])); OK(cellMSFXAuxSendSet(sm, 1, 1, rm, 7, v[1])); OK(cellMSFXAuxSendSet(sm, 1, 2, 0, 0, v[2])); }
		if (b == 2) { OK(cellMSFXAuxSendSetVolumes(sm, 0, changed_v, 3)); OK(cellMSFXAuxSendSetVolumes(sm, 1, changed_v, 3)); }
		if (b == 3) OK(cellMSFXAuxReturnSetThruMix(r, 7, 0.25f));
		for (int c = 0; c < 3; c++) {
			memcpy(bus_in[c], in[c] + b * 1024, 4096); bus(setup_aux_send, s, c, samples);
			CHECK(!memcmp(bus_in[c], bus_out[c], 4 * (size_t)samples), "aux send: the sound passes, channel %d", c);
			rest_untouched(c, samples, "aux send");
			for (int i = 0; i < samples; i++) {
				if (c == 0) { want[0][i] += (vol[0] + vol[1]) * bus_in[0][i]; other_want[i] += vol[2] * bus_in[0][i]; }
				if (c == 1) { want[0][i] += vol[0] * bus_in[1][i]; want[7][i] += vol[1] * bus_in[1][i]; }
			}
		}
		if (b == 1) continue;                                 /* no return: the next one gets both blocks */
		for (int c = 0; c < 8; c++) {
			memcpy(bus_in[c], in[c] + b * 1024 + 300, 4096); bus(setup_aux_return, r, c, samples);
			for (int i = 0; i < samples; i++) if (!(fabs(bus_out[c][i] - (bus_in[c][i] * (c == 7 && b >= 3 ? 0.25 : 1) + want[c][i])) < 1e-6)) { CHECK(0, "aux return: block %d channel %d sample %d", b, c, i); break; }
			rest_untouched(c, samples, "aux return");
			memset(want[c], 0, sizeof want[c]);
		}
	}
	bus_in[0][0] = 0; memset(bus_in[0], 0, 4096); bus(setup_aux_return, r1, 0, 1024);
	for (int i = 0; i < 1024; i++) if (!(fabs(bus_out[0][i] - other_want[i]) < 3e-6)) { CHECK(0, "aux return: the other return, sample %d", i); break; }
	bus(setup_aux_return, r1, 1, 1024); CHECK(!memcmp(bus_in[1], bus_out[1], 4096), "aux return: a channel it does not have passes");
	for (int i = 4224; i < 12288; i++) if (other[i] != 0xA5) { CHECK(0, "aux return: clears memory behind its own, byte %d", i); break; }
	/* sizes that change, and a block without a send: nothing that was added before a return is heard after it */
	OK(cellMSFXAuxReturnInit(r1, other, 1, CELL_MS_SUBBUS_1));
	OK(cellMSFXAuxSendSet(sm, 0, 0, other, 0, 1)); OK(cellMSFXAuxSendSet(sm, 0, 1, other, 0, 0)); OK(cellMSFXAuxSendSet(sm, 0, 2, other, 0, 0));
	for (int k = 0; k < 4; k++) {
		const int sent = k & 1 ? 512 : 1024, first = k & 2 ? 1024 : 512;
		for (int i = 0; i < 1024; i++) bus_in[0][i] = i < 512 ? 1 : 2;
		bus(setup_aux_send, s, 0, sent); memset(bus_in[0], 0, 4096); bus(setup_aux_return, r1, 0, first);
		for (int i = 0; i < first; i++) if (bus_out[0][i] != (i < 512 ? 1 : i < sent ? 2 : 0)) { CHECK(0, "aux return: %d sent, %d returned, sample %d", sent, first, i); break; }
		bus(setup_aux_return, r1, 0, 1024);
		for (int i = 0; i < 1024; i++) if (bus_out[0][i] != 0) { CHECK(0, "aux return: %d sent, %d returned, then sample %d sounds again", sent, first, i); break; }
	}
	bus(setup_aux_send, s, 5, 512); rest_untouched(5, 512, "aux send, a channel it does not have");
	bus(setup_aux_return, r1, 5, 512); rest_untouched(5, 512, "aux return, a channel it does not have");
	/* refused */
	a.nSendChannels = 0; BAD(cellMSFXAuxSendGetNeededMemorySize(&a)); a.nSendChannels = 9; BAD(cellMSFXAuxSendGetNeededMemorySize(&a));
	a = (CellMSFXAuxSend){ 1, 0 }; BAD(cellMSFXAuxSendGetNeededMemorySize(&a)); a.nSendsPerChannel = INT32_MAX; BAD(cellMSFXAuxSendGetNeededMemorySize(&a)); BAD(cellMSFXAuxSendGetNeededMemorySize(0));
	a = (CellMSFXAuxSend){ 2, 3 };
	BAD(cellMSFXAuxSendInit(0, sm, &a)); BAD(cellMSFXAuxSendInit(s, sm, 0)); BAD(cellMSFXAuxSendInit(s, sm + 4, &a)); BAD(cellMSFXAuxSendInit(s, 0, &a));
	bus(setup_aux_send, s, 0, 1024); CHECK(!memcmp(bus_in[0], bus_out[0], 4096), "aux send that was refused passes the sound");
	BAD(cellMSFXAuxSendSet(0, 0, 0, rm, 0, 1)); BAD(cellMSFXAuxSendSet(sm, 2, 0, rm, 0, 1)); BAD(cellMSFXAuxSendSet(sm, -1, 0, rm, 0, 1)); BAD(cellMSFXAuxSendSet(sm, 0, 3, rm, 0, 1)); BAD(cellMSFXAuxSendSet(sm, 0, -1, rm, 0, 1));
	BAD(cellMSFXAuxSendSet(sm, 0, 0, rm, 8, 1)); BAD(cellMSFXAuxSendSet(sm, 0, 0, rm, -1, 1)); BAD(cellMSFXAuxSendSet(sm, 0, 0, rm + 4, 0, 1));
	BAD(cellMSFXAuxSendSetVolumes(sm, 0, v, 2)); BAD(cellMSFXAuxSendSetVolumes(sm, 0, v, 4)); BAD(cellMSFXAuxSendSetVolumes(sm, 2, v, 3)); BAD(cellMSFXAuxSendSetVolumes(sm, 0, 0, 3)); BAD(cellMSFXAuxSendSetVolumes(0, 0, v, 3)); BAD(cellMSFXAuxSendSetVolumes(sm, 0, v, -1));
	BAD(cellMSFXAuxReturnGetNeededMemorySize(0)); BAD(cellMSFXAuxReturnGetNeededMemorySize(9));
	BAD(cellMSFXAuxReturnSetThruMix(r, -1, 1)); BAD(cellMSFXAuxReturnSetThruMix(r, 8, 1)); BAD(cellMSFXAuxReturnSetThruMix(0, 0, 1));
	BAD(cellMSFXAuxReturnInit(0, rm, 8, CELL_MS_SUBBUS_1)); BAD(cellMSFXAuxReturnInit(r, rm, 9, CELL_MS_SUBBUS_1)); BAD(cellMSFXAuxReturnInit(r, rm, 0, CELL_MS_SUBBUS_1)); BAD(cellMSFXAuxReturnInit(r, rm, 8, 0)); BAD(cellMSFXAuxReturnInit(r, rm, 8, -1)); BAD(cellMSFXAuxReturnInit(r, rm + 8, 8, CELL_MS_SUBBUS_1)); BAD(cellMSFXAuxReturnInit(r, 0, 8, CELL_MS_SUBBUS_1));
	bus(setup_aux_return, r, 0, 1024); CHECK(!memcmp(bus_in[0], bus_out[0], 4096), "aux return that was refused passes the sound");
	BAD(cellMSFXAuxReturnSetThruMix(r, 0, 1));
}

/* The compressor for a bus: `time` on samples, else on bands. */
static void multi(setup_fn *setup, int time)
{
	static char calc[256] __attribute__((aligned(16))), change[256] __attribute__((aligned(16)));
	static const uint8_t mask[8] = { 0x01, 0x03, 0x00, 0x15, 0xff, 0x80, 0x06, 0x40 };
	CellMSFXCompressorInfo *const r = (CellMSFXCompressorInfo *)memory;
	CellMSEffect e; memset(&e, 0, sizeof e); setup(&e);
	CHECK(e.domain == (time ? CELL_MS_EFFECT_TIME : CELL_MS_EFFECT_FREQUENCY) && !e.init, "what the multi compressor's set-up fills in");
	noise(1.0f);
	double now[8];
	memset(r, 0, 9 * sizeof *r);
	for (int c = 0; c < 8; c++) {
		r[c] = (CellMSFXCompressorInfo){ .firstBand = c == 4 ? 10 : 0, .lastBand = c == 4 ? 21 : 511, .ratio = c == 6 ? 1.2f : 0.25f, .threshold = (time ? -20.0f : -40.0f) - (float)c, .attack = c == 5 ? 0 : 0.05f,
			.release = 0.2f, .makeupGain = 1.0f + (float)c / 8, .softKnee = (float)(c % 3) * 5, .flags = c % 4 };
		now[c] = 1;
	}
	memset(calc, 0xA5, sizeof calc); memset(change, 0xA5, sizeof change);
	OK(cellMSFXMultiCompressorInitCalc(calc, r, 8)); OK(cellMSFXMultiCompressorInitApply(change, r, 8));
	for (int c = 0; c < 8; c++) {
		CHECK(r[c].CompressorCur == 1 && r[c].multBy == r[c].makeupGain, "multi compressor: a new start");
		OK(cellMSFXMultiCompressorApplyAddInput(change, c, 7)); OK(cellMSFXMultiCompressorApplyResetInputs(change, c));
		for (int i = 0; i < 8; i++) if (mask[c] >> i & 1) OK(cellMSFXMultiCompressorApplyAddInput(change, c, i));
	}
	for (int b = 0; b < 40; b++) {
		double level[8];
		for (int c = 0; c < 8; c++) {
			double sum = 0, peak = 0;
			const float size = b == 39 ? 0 : (float)((b / 4 * 5 + c * 3) % 11) / 10;
			for (int i = 0; i < 1024; i++) {
				const float x = bus_in[c][i] = size * in[c][b * 7 + i];
				if (time || (i / 2 >= r[c].firstBand && i / 2 <= r[c].lastBand)) sum += (double)x * x;
				peak = fmax(peak, fabs(x));
			}
			level[c] = !time ? 0.00338291 * sqrt(sum) : r[c].flags & CELL_MSFX_COMPRESSOR_PEAK_MODE ? peak : sqrt(sum / 1024);
			bus(setup, calc, c, 1024);
			CHECK(!memcmp(bus_in[c], bus_out[c], 4096), "the measuring effect changed the sound");
			CHECK(fabs(r[c].AnalysisPower - level[c]) <= 3e-6 * (level[c] + 1e-3), "multi compressor %d.%d.%d: level %g, not %g", time, b, c, r[c].AnalysisPower, level[c]);
		}
		for (int c = 0; c < 8; c++) {
			double power = 0; int count = 0;
			for (int i = 0; i < 8; i++) if (mask[c] >> i & 1) { power = r[c].flags & CELL_MSFX_COMPRESSOR_CHAN_VOLUMES_MAX ? fmax(power, level[i]) : power + level[i]; count++; }
			if (count && !(r[c].flags & CELL_MSFX_COMPRESSOR_CHAN_VOLUMES_MAX)) power /= count;
			const double over = power > 0 ? 20 * log10(power) - r[c].threshold : -999, w = r[c].softKnee;
			const double cut = over >= w / 2 ? over : over > -w / 2 ? (over + w / 2) * (over + w / 2) / (2 * w) : 0, target = pow(10, (r[c].ratio - 1) * cut / 20), t = target < now[c] ? r[c].attack : r[c].release;
			now[c] += (target - now[c]) * (t > 0 ? fmin(1, 1024.0 / 48000 / t) : 1);
			bus(setup, change, c, 1024);
			CHECK(fabs(r[c].CompressorCur - now[c]) <= 2e-5 * now[c] && fabs(r[c].multBy - now[c] * r[c].makeupGain) <= 5e-5 * now[c], "multi compressor %d.%d.%d: gain %g, not %g", time, b, c, r[c].CompressorCur, now[c]);
			for (int i = 0; i < 1024; i++) {
				const int inside = time || (i / 2 >= r[c].firstBand && i / 2 <= r[c].lastBand);
				if (bus_out[c][i] != (inside ? bus_in[c][i] * r[c].multBy : bus_in[c][i])) { CHECK(0, "multi compressor %d.%d.%d: value %d", time, b, c, i); break; }
			}
		}
	}
	/* a short block counts its own samples only */
	if (time) {
		double sum = 0;
		for (int i = 0; i < 1024; i++) { bus_in[0][i] = i < 512 ? in[0][i] : 100; if (i < 512) sum += (double)in[0][i] * in[0][i]; }
		bus(setup, calc, 0, 512);
		CHECK(fabs(r[0].AnalysisPower - sqrt(sum / 512)) < 1e-5 && !memcmp(bus_in[0], bus_out[0], 2048), "multi compressor: a short block has the level %g", r[0].AnalysisPower);
		rest_untouched(0, 512, "multi compressor, measuring");
		/* and its gain goes over to the new one step by step */
		const CellMSFXCompressorInfo keep = r[0];
		for (int b = 0; b < 2; b++) {
			const double from = r[0].multBy;
			r[0].AnalysisPower = b ? 1e-4f : 1; r[0].attack = r[0].release = 0.04f;
			bus(setup, change, 0, 512);
			CHECK(fabs(r[0].multBy - from) > 0.02, "multi compressor: the gain stays at %g", from);
			for (int i = 0; i < 512; i++) if (fabs(bus_out[0][i] - bus_in[0][i] * (from + (r[0].multBy - from) * (i + 1) / 512)) > 2e-5) { CHECK(0, "multi compressor: the gain of a short block, sample %d", i); break; }
			rest_untouched(0, 512, "multi compressor");
		}
		r[0] = keep;
	}
	if (time) {                                               /* a channel without a record, both effects */
		OK(cellMSFXMultiCompressorInitCalc(calc, r, 3)); bus(setup, calc, 3, 512); CHECK(!memcmp(bus_in[3], bus_out[3], 2048), "a short block without a record changed"); rest_untouched(3, 512, "multi compressor, measuring, no record");
		OK(cellMSFXMultiCompressorInitApply(change, r, 3)); bus(setup, change, 3, 512); rest_untouched(3, 512, "multi compressor, no record");
	}
	/* a stream is channel 0; channels without a record: the measuring effect passes them, the other one is silent;
	 * an input above the number of changed channels */
	for (int c = 0; c < 8; c++) for (int i = 0; i < 1024; i++) bus_in[c][i] = in[c][i];
	OK(cellMSFXMultiCompressorInitCalc(calc, r, 3)); memset(&r[3], 0xA5, sizeof r[3]);
	bus(setup, calc, -1, 1024); CHECK(r[0].AnalysisPower > 0, "a stream was not measured");
	bus(setup, calc, 3, 1024); CHECK(!memcmp(bus_in[3], bus_out[3], 4096), "a channel without a record changed");
	for (size_t i = 0; i < sizeof *r; i++) if (((uint8_t *)&r[3])[i] != 0xA5) { CHECK(0, "a record that is not there was written"); break; }
	OK(cellMSFXMultiCompressorInitApply(change, r, 3));
	bus(setup, change, 3, 1024); for (int i = 0; i < 1024; i++) if (bus_out[3][i] != 0) { CHECK(0, "a channel without a record is not silent"); break; }
	OK(cellMSFXMultiCompressorApplyAddInput(change, 0, 7)); r[7].AnalysisPower = 1; r[0].CompressorCur = 1; r[0].attack = 0; r[0].softKnee = 0; r[0].threshold = -20; r[0].ratio = 0.5f;
	bus(setup, change, 0, 1024); CHECK(fabs(r[0].CompressorCur - pow(10, -0.5)) < 1e-6, "an input above the changed channels: gain %g", r[0].CompressorCur);
	BAD(cellMSFXMultiCompressorApplyAddInput(change, 3, 0)); BAD(cellMSFXMultiCompressorApplyAddInput(change, -1, 0)); BAD(cellMSFXMultiCompressorApplyAddInput(change, 0, 8)); BAD(cellMSFXMultiCompressorApplyAddInput(change, 0, -1));
	BAD(cellMSFXMultiCompressorApplyAddInput(0, 0, 0)); BAD(cellMSFXMultiCompressorApplyResetInputs(0, 0)); BAD(cellMSFXMultiCompressorApplyResetInputs(change, 3)); BAD(cellMSFXMultiCompressorApplyResetInputs(change, -1));
	/* settings that change meanwhile stay, odd ones leave a sound that is a number */
	void *const all[] = { &r->firstBand, &r->lastBand, &r->ratio, &r->threshold, &r->attack, &r->release, &r->makeupGain, &r->softKnee, &r->flags };
	for (int k = 0; k < 18; k++) {
		const CellMSFXCompressorInfo before = *r;
		late = all[k / 2];
		bus(setup, k & 1 ? change : calc, 0, 1024);
		CHECK(late == 0 && !memcmp(all[k / 2], &changed, sizeof changed), "the effect wrote over setting %d", k);
		*r = before;
	}
	r->threshold = r->ratio = r->attack = r->release = NAN; r[7].AnalysisPower = NAN;
	bus(setup, change, 0, 1024); for (int i = 0; i < 1024; i++) if (!isfinite(bus_out[0][i])) { CHECK(0, "multi compressor with odd settings"); break; }
	BAD(cellMSFXMultiCompressorInitApply(change, r, 9)); CHECK(((const ms_fx_multi_param *)change)->channels == 0, "a compressor that was refused does not run");
	bus(setup, change, 0, 1024); CHECK(!memcmp(bus_in[0], bus_out[0], 4096), "a refused compressor changed the sound");
	BAD(cellMSFXMultiCompressorInitApply(change, r, 0)); BAD(cellMSFXMultiCompressorInitApply(change, 0, 1)); BAD(cellMSFXMultiCompressorInitApply(0, r, 1));
	BAD(cellMSFXMultiCompressorInitCalc(calc, r, 0)); BAD(cellMSFXMultiCompressorInitCalc(calc, r, 9)); BAD(cellMSFXMultiCompressorInitCalc(calc, 0, 1)); BAD(cellMSFXMultiCompressorInitCalc(0, r, 1));
}

static CellMSFXParaEQ four(CellMSFXFilter a, CellMSFXFilter b, CellMSFXFilter c, CellMSFXFilter d) { return (CellMSFXParaEQ){ { a, b, c, d } }; }

static void para_eq(void)
{
	static double line[5][SAMPLES];
	const ms_fx_para_eq_channel *ch = (const ms_fx_para_eq_channel *)memory;
	const CellMSFXFilter off = filter_of(CELL_MSFX_FILTERMODE_OFF, 1000, 1, 0);
	for (int n = 1; n <= 8; n++) CHECK(cellMSFXParaEQGetNeededMemorySize(n) == (n + 1) / 2 * 384, "parametric equaliser memory");
	BAD(cellMSFXParaEQGetNeededMemorySize(0)); BAD(cellMSFXParaEQGetNeededMemorySize(9));
	noise(0.5f);
	CellMSFXParaEQ s = four(filter_of(CELL_MSFX_FILTERMODE_LOWPASS_RESONANT, 3000, 0.7f, 0), filter_of(CELL_MSFX_FILTERMODE_HIGHPASS_RESONANT, 200, 0.7f, 0),
		filter_of(CELL_MSFX_FILTERMODE_PEAK, 1000, 2, 6), filter_of(CELL_MSFX_FILTERMODE_HIGHSHELF, 5000, 1, -6));
	memset(param, 0xA5, sizeof param); memset(memory, 0xA5, 8 * 384);
	OK(cellMSFXParaEQInit(param, memory, &s, 6));
	for (int i = 3 * 384; i < 8 * 384; i++) if (memory[i] != 0xA5) { CHECK(0, "the parametric equaliser wrote past its memory"); break; }
	for (int c = 1; c < 6; c++) {       /* each channel has its own, with a filter in each of the places */
		CellMSFXParaEQ t = s;
		for (int k = 0; k < 4; k++) if (c >> (k & 1) & 1) t.Filters[k] = off;
		t.Filters[c & 3].fFrequency *= 1.5f;
		OK(cellMSFXParaEQSet(param, &t, c));
	}
	run(setup_para_eq, 8, 8, 0, 0);
	for (int c = 0; c < 8; c++) {
		for (int i = 0; i < 9 * 512; i++) line[0][i] = in[c][i];
		for (int k = 0; c < 6 && k < 4; k++) recursion(&ch[c].filter[k].factors, line[k], line[k + 1], 9 * 512);
		compare("parametric equaliser", c, 8, line[c < 6 ? 4 : 0], 6e-5);      /* channels 6 and 7 were not set up: they pass */
	}
	BAD(cellMSFXParaEQSet(param, &s, 6)); BAD(cellMSFXParaEQSet(param, &s, -1)); BAD(cellMSFXParaEQSet(param, 0, 0)); BAD(cellMSFXParaEQSet(0, &s, 0));
	/* the low-pass filters of a bass channel */
	static const struct { double hz, db, allowed; } six[] = { { 1, 0, 0.01 }, { 60, 0, 0.01 }, { 100, -0.63, 0.02 }, { 120, -4.06, 0.02 }, { 160, -18.12, 0.05 }, { 200, -31.31, 0.1 } },
		eight[] = { { 1, -0.1, 0.02 }, { 60, -0.06, 0.02 }, { 115, -0.07, 0.02 }, { 120, -0.1, 0.02 }, { 130, -10.22, 0.05 }, { 160, -44.91, 0.1 } };
	for (int m = 0; m < 2; m++) {
		OK(cellMSFXParaEQInit(param, memory, &s, 1));
		OK(cellMSFXParaEQSetLFE(param, 0, m ? CELL_MSFX_FILTERMODE_LFE_8_POLE : CELL_MSFX_FILTERMODE_LFE_6_POLE));
		for (int k = 0; k < 6; k++) {
			const double hz = m ? eight[k].hz : six[k].hz, db = m ? eight[k].db : six[k].db;
			double size = 1;
			for (int f = 0; f < 4; f++) if (ch->filter[f].factors.on) size *= size_at(&ch->filter[f].factors, hz);
			CHECK(fabs(20 * log10(size) - db) <= (m ? eight[k].allowed : six[k].allowed), "bass filter %d at %g Hz: %g dB", m, hz, 20 * log10(size));
		}
		for (double hz = 400; hz < 24000; hz *= 1.1) {
			double size = 1;
			for (int f = 0; f < 4; f++) if (ch->filter[f].factors.on) size *= size_at(&ch->filter[f].factors, hz);
			CHECK(size < 1e-4, "bass filter %d lets %g Hz through", m, hz);
		}
		run(setup_para_eq, 60, 1, 1, 0);
		for (int i = 0; i < 61 * 512; i++) line[0][i] = in[0][i];
		for (int k = 0; k < 4; k++) recursion(&ch->filter[k].factors, line[k], line[k + 1], 61 * 512);
		compare("bass filter", 0, 60, line[4], 2e-4);
		OK(cellMSFXParaEQSet(param, &s, 0));
		CHECK(ch->filter[3].factors.on && fabs(size_at(&ch->filter[0].factors, 24000)) < 1e-3, "filters after a bass filter");
	}
	for (int m = -1; m < 17; m++) if (m != 13 && m != 14) BAD(cellMSFXParaEQSetLFE(param, 0, (CELL_MSFX_FILTERMODE)m));
	BAD(cellMSFXParaEQSetLFE(param, 1, CELL_MSFX_FILTERMODE_LFE_6_POLE)); BAD(cellMSFXParaEQSetLFE(param, -1, CELL_MSFX_FILTERMODE_LFE_6_POLE)); BAD(cellMSFXParaEQSetLFE(0, 0, CELL_MSFX_FILTERMODE_LFE_6_POLE));
	/* an endless resonance while it plays, then silence: what was played before dies away */
	for (int k = 0; k < 4; k++) {
		CellMSFXParaEQ t = four(off, off, off, off);
		t.Filters[k] = filter_of(CELL_MSFX_FILTERMODE_LOWPASS_RESONANT, 2000, 0.7f, 0);
		memset(in[0], 0, sizeof in[0]); in[0][511] = 0.5f;
		OK(cellMSFXParaEQInit(param, memory, &t, 1));
		run(setup_para_eq, 1, 1, 1, 0);
		t.Filters[k].fFrequency = 6000; t.Filters[k].fResonance = 1e8f;
		OK(cellMSFXParaEQSet(param, &t, 0));
		in[0][511] = 0;
		run(setup_para_eq, 100, 1, 1, 0);
		float peak = 0;
		for (int i = 0; i < 1024; i++) peak = isfinite(out[0][99][i]) ? fmaxf(peak, fabsf(out[0][99][i])) : INFINITY;
		CHECK(peak < 1e-3f, "filter %d with an endless resonance still sounds at %g", k, peak);
	}
	/* refused settings leave the channel as it was; a refused start does not run */
	OK(cellMSFXParaEQInit(param, memory, &s, 1));
	const ms_fx_para_eq_channel before = *ch;
	CellMSFXParaEQ odd = four(off, off, off, filter_of(CELL_MSFX_FILTERMODE_LFE_6_POLE, 100, 1, 0));
	BAD(cellMSFXParaEQSet(param, &odd, 0));
	CHECK(!memcmp(&before, ch, sizeof before), "refused settings changed the filters");
	BAD(cellMSFXParaEQInit(param, memory, &odd, 1));
	CHECK(((const ms_fx_para_eq_param *)param)->channels == 0, "an equaliser that was refused does not run");
	BAD(cellMSFXParaEQInit(param, memory, &s, 0)); BAD(cellMSFXParaEQInit(param, memory, &s, 9)); BAD(cellMSFXParaEQInit(0, memory, &s, 1)); BAD(cellMSFXParaEQInit(param, 0, &s, 1)); BAD(cellMSFXParaEQInit(param, memory, 0, 1));
}

static void eq(void)
{
	static float x[1024] __attribute__((aligned(16))), y[1024] __attribute__((aligned(16)));
	static uint8_t work[4096] __attribute__((aligned(16)));
	float *const a = (float *)memory, *const b = a + 512;
	CellMSEffect e;
	CellMSEffectInfo info;
	memset(&e, 0, sizeof e); memset(&info, 0, sizeof info); info.samples = 1024;
	setup_eq(&e);
	CHECK(e.domain == CELL_MS_EFFECT_FREQUENCY && e.apply && !e.init, "what the equaliser's set-up fills in");
	noise(1.0f);
	memcpy(x, in[0], sizeof x);
	for (int i = 0; i < 512; i++) { a[i] = 1 + (float)i / 512; b[i] = 0.25f * (float)(i % 7); }
	memset(param, 0xA5, sizeof param);
	last = 1; CHECK(cellMSFXEQInit(param, a) == 0 && last == 1, "the equaliser's set-up keeps the last error, 0x%x", (unsigned)last); OK(cellMSFXEQSet(param, b, 3)); OK(cellMSFXEQSet(param, 0, 5));
	for (int c = -1; c < 8; c++) {
		const float *g = c == 3 ? b : c == 5 ? 0 : a;
		info.call = c;
		memset(work, 0xA5, sizeof work);
		CHECK(e.apply(x, y, param, work, &info) == 0, "equaliser goes on");
		for (int i = 0; i < 1024; i++) if (y[i] != (g ? x[i] * g[i / 2] : x[i])) { CHECK(0, "equaliser, channel %d: band %d", c, i / 2); break; }
		if (c >= 0) { last = 1; CHECK(cellMSFXEQGet(param, c) == g && last == 0, "equaliser: get %d", c); }
	}
	OK(cellMSFXEQSet(param, b, -1));
	for (int c = 0; c < 8; c++) CHECK(cellMSFXEQGet(param, c) == b, "equaliser: -1 sets channel %d", c);
	for (int c = -1; c < 9; c += 9) { last = 1; CHECK(!cellMSFXEQGet(param, c) && last == CELL_MS_ERROR_INVAL, "equaliser: get %d", c); }
	last = 1; CHECK(!cellMSFXEQGet(0, 0) && last == CELL_MS_ERROR_INVAL, "equaliser: get without parameters");
	BAD(cellMSFXEQInit(0, a)); BAD(cellMSFXEQSet(0, a, 0)); BAD(cellMSFXEQSet(param, a, 8)); BAD(cellMSFXEQSet(param, a, -2));
}

static void meter(void)
{
	CellMSFXMeter *const m = (CellMSFXMeter *)memory;
	double average[8] = { 0 }, top[8] = { 0 }, top_rms[8] = { 0 };
	int most[8] = { 0 };
	noise(0.9f);
	for (int c = 0; c < 8; c++) for (int i = 0; i < SAMPLES; i++) in[c][i] *= (float)((i / 512 * 7 + c) % 11) / 10.0f;
	memset(memory, 0xA5, 4096); memset(param, 0xA5, sizeof param);
	OK(cellMSFXMeterInit(param, 7, 0.4f, m));
	for (int c = 0; c < 8; c++) for (int i = 0; i < 32; i += 4) { float v; memcpy(&v, (char *)&m[c] + i, 4); if (c < 7 ? v != (i ? 0 : 0.4f) : memory[7 * 32 + i] != 0xA5) CHECK(0, "meter: start of channel %d", c); }
	for (int blocks = 1; blocks <= 12; blocks++) {
		static float keep[8][SAMPLES];
		memcpy(keep, in, sizeof keep);
		for (int c = 0; c < 8; c++) memmove(in[c], in[c] + (blocks - 1) * 512, 1024 * sizeof(float));
		run(setup_meter, 1, 8, 0, 0);
		for (int c = 0; c < 8; c++) {
			CHECK(!memcmp(out[c][0], in[c], 4096), "the meter changed the sound");
			if (c == 7) continue;
			double peak = 0, sum = 0; int over = 0;
			for (int i = 0; i < 512; i++) { const double v = fabs(in[c][i]); peak = fmax(peak, v); sum += v * v; over += v > (double)0.4f; }
			const double rms = sqrt(sum / 512);
			average[c] += (rms - average[c]) * (1 - exp(-PI / 60)); top[c] = fmax(top[c], peak); top_rms[c] = fmax(top_rms[c], rms); if (over > most[c]) most[c] = over;
			CHECK(m[c].fPeakLinearLastFrame == (float)peak && m[c].fMaxPeakLinear == (float)top[c] && m[c].nSampsOverThresholdFrame == over && m[c].nMaxSampsOverThreshold == most[c], "meter %d.%d: peak %g, %d over", blocks, c, m[c].fPeakLinearLastFrame, m[c].nSampsOverThresholdFrame);
			CHECK(fabs(m[c].fRMSLinearLastFrame - rms) < 1e-6 && fabs(m[c].fMaxRMSLinear - top_rms[c]) < 1e-6 && fabs(m[c].fAverageRMS - average[c]) < 1e-6, "meter %d.%d: rms %g, not %g", blocks, c, m[c].fRMSLinearLastFrame, rms);
			CHECK(m[c].fThresholdLinear == 0.4f, "the threshold changed");
		}
		memcpy(in, keep, sizeof keep);
	}
	for (int i = 0; i < 32; i++) if (memory[7 * 32 + i] != 0xA5) { CHECK(0, "a channel without a record was measured"); break; }
	late = &m[0].fThresholdLinear;
	run(setup_meter, 1, 1, 1, 0);
	CHECK(late == 0 && m[0].fThresholdLinear == -77, "the meter wrote over the threshold");
	BAD(cellMSFXMeterInit(param, 0, 1, m));
	CHECK(((const ms_fx_meter_param *)param)->channels == 0, "a meter that was refused does not run");
	BAD(cellMSFXMeterInit(param, 9, 1, m)); BAD(cellMSFXMeterInit(0, 1, 1, m)); BAD(cellMSFXMeterInit(param, 1, 1, 0));
}

int main(void)
{
	void *const at = (void *)(uintptr_t)0x20000000;
	memory = mmap(at, MEMORY, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (memory != at) { printf("SETUP: no memory at a 32-bit address\n"); return 2; }
	distortion(); softclip(); ringmod(); filter(); delay(); delay_filters_off(); ends_of_shelves(); jumping_corners(); reverb(); compressor(); bands(); multi(setup_multi_compressor, 0); multi(setup_multi_compressor_TD, 1); para_eq(); eq(); meter(); aux();
	printf(failures ? "%d checks failed\n" : "effects: all checks passed\n", failures);
	return failures != 0;
}
