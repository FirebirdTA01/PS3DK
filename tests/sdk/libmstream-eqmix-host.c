/* Host test of equalised streams in the mixer: a click of 0.5 against measured
 * samples, and switching, stopping and pausing. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ms_mix.h"

static int failures, checks;
#define CHECK(x) do { checks++; if (!(x)) { failures++; printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)

static ms_system sys;
static void *mem;
static uint8_t in[65536];
static float out[MS_PERIOD_FRAMES * MS_CHANNELS], bands[512], rec[8 * MS_PERIOD_FRAMES];

static ms_stream *start(int streams)
{
	ms_config mc = { streams, 0, 0, 0 };
	free(mem); mem = malloc((size_t)ms_needed_size(&mc, 0));
	ms_system_init(&sys, mem, &mc);
	for (int c = 0; c < MS_CHANNELS; c++) sys.bus_vol[MS_PATH_DRY][0][c][c] = 1.0f;
	ms_stream *x = 0;
	for (int i = 0; i < streams; i++) {
		const int s = ms_stream_open(&sys);
		x = &sys.streams[s];
		x->buf[0] = in; x->size[0] = sizeof in; x->channels = 1; x->pitch = 48000; x->input_type = MS_IN_PCM16_BE;
		x->dry[0][0] = 1.0f; x->route_dry[0] = 1.0f;
		ms_stream_play(&sys, s);
	}
	return x;
}
static void mix(void) { ms_mix_period(&sys, out, MS_PERIOD_FRAMES); }
static void fill(int value) { for (size_t k = 0; k < sizeof in; k += 2) { in[k] = (uint8_t)(value >> 8); in[k + 1] = (uint8_t)value; } }
static void box(int lo, int hi, float v) { for (int i = 0; i < 512; i++) bands[i] = i >= lo && i < hi ? v : 0.0f; }

struct sample { int at; float v; };
static void click(const char *name, int at, int lo, int hi, const struct sample *want, int n, float tolerance)
{
	fill(0); in[2 * at] = 0x40;
	box(lo, hi, 0.01f);
	ms_stream *x = start(1);
	x->eq_bands = bands; x->eq_dry = 1;
	for (int t = 0; t < 8; t++) { mix(); for (int i = 0; i < MS_PERIOD_FRAMES; i++) rec[t * MS_PERIOD_FRAMES + i] = out[i * MS_CHANNELS]; }
	for (int i = 0; i < n; i++) {
		checks++;
		if (!(fabsf(rec[want[i].at] - want[i].v) <= tolerance)) { failures++; printf("FAIL %s sample %d: %g, measured %g\n", name, want[i].at, (double)rec[want[i].at], (double)want[i].v); }
	}
	for (int i = 2048; i < 8 * MS_PERIOD_FRAMES; i++) if (rec[i] != 0.0f) { CHECK(!"silent after the click"); break; }
}

/* the largest distance of the period from v */
static float off(float v)
{
	float w = 0;
	for (int i = 0; i < MS_PERIOD_FRAMES; i++) { const float d = fabsf(out[i * MS_CHANNELS] - v); if (!(d <= w)) w = d; }
	return w;
}

int main(void)
{
	static const struct sample low[] = { { 845, 1.015757e-05f }, { 960, -4.882811e-06f }, { 999, 1.121938e-03f }, { 1000, 1.245116e-03f }, { 1001, 1.121938e-03f },
		{ 1023, -5.230166e-05f }, { 1024, -4.663189e-06f }, { 1100, 4.663174e-06f }, { 1147, 1.010620e-05f }, { 1535, -3.064315e-06f } };
	static const struct sample band0[] = { { 0, 2.196232e-07f }, { 511, 2.196232e-07f }, { 512, 4.882811e-06f }, { 1000, 4.882811e-06f }, { 1024, 4.663189e-06f }, { 1535, 4.663189e-06f } };
	static const struct sample band100[] = { { 616, -9.765619e-06f }, { 744, 9.765619e-06f }, { 1000, 9.765619e-06f }, { 1001, 7.984220e-06f }, { 1024, -5.181458e-06f }, { 1400, 8.616444e-06f } };
	static const struct sample at1300[] = { { 512, 4.146348e-06f }, { 1044, 9.765621e-06f }, { 1300, 9.765621e-06f }, { 1535, 9.272732e-06f }, { 1536, 5.198770e-06f }, { 2000, -3.446470e-06f } };
	click("low", 1000, 0, 128, low, 10, 3e-9f);
	click("band 0", 1000, 0, 1, band0, 6, 2e-11f);
	click("band 100", 1000, 100, 101, band100, 6, 2e-11f);
	click("band 100 at 1300", 1300, 100, 101, at1300, 6, 2e-11f);

	/* a constant 0.5 through flat bands of 1 is the plain sound: same fades, no step at a switch */
	const float tol = 1e-5f;
	fill(0x4000); box(0, 512, 1.0f);
	ms_stream *x = start(1);
	x->eq_bands = bands; x->eq_dry = 1;
	mix(); CHECK(fabsf(out[0] - 0.02f) < tol && fabsf(out[256 * 8] - 0.25f) < tol && fabsf(out[511 * 8] - 0.48f) < 1e-4f);
	mix(); CHECK(off(0.5f) < tol);
	x->eq_dry = 0; mix(); CHECK(off(0.5f) < tol);                   /* off: crosses over */
	mix(); CHECK(off(0.5f) == 0.0f);                                /* and is exact afterwards */
	x->eq_dry = 1; mix(); CHECK(off(0.5f) < tol);
	mix(); CHECK(off(0.5f) < tol);
	x->paused = 1; x->fade_out = 1; mix();
	CHECK(fabsf(out[0] - 0.48f) < tol && fabsf(out[256 * 8] - 0.25f) < tol && fabsf(out[511 * 8] - 0.02f) < 1e-4f);
	mix(); CHECK(off(0.0f) == 0.0f);
	x->paused = 0; x->fade_in = 1; mix(); CHECK(fabsf(out[0] - 0.02f) < tol && fabsf(out[256 * 8] - 0.25f) < tol);
	mix(); CHECK(off(0.5f) < tol);
	x->stop_pending = 1; mix(); CHECK(fabsf(out[0] - 0.48f) < tol && fabsf(out[511 * 8] - 0.02f) < 1e-4f && x->status == MS_ST_OFF);
	mix(); CHECK(off(0.0f) == 0.0f);

	/* paused and stopped before the next period: it fades out once and is off */
	for (int eq = 0; eq < 2; eq++) {
		x = start(1); x->eq_bands = bands; x->eq_dry = eq; mix(); mix();
		x->paused = x->fade_out = x->stop_pending = 1; mix();
		CHECK(fabsf(out[0] - 0.48f) < tol && fabsf(out[256 * 8] - 0.25f) < tol && x->status == MS_ST_OFF);
		mix(); CHECK(off(0.0f) == 0.0f && x->status == MS_ST_OFF);
	}

	/* measured: mute, bypass and every volume cross over within one period, with and without
	 * the equaliser, while another stream plays on unchanged */
	for (int eq = 0; eq < 2; eq++)
		for (int how = 0; how < 5; how++) {
			x = start(2); x->eq_bands = bands; x->eq_dry = eq; x->prio_bank = 0; x->prio_level = 1.0f;
			fill(0x2000);                                       /* 0.25 each */
			mix(); mix(); CHECK(off(0.5f) < tol);
			if (how == 0) x->bypass_dry = 1;
			if (how == 1) sys.bank_limit[0] = 0;
			if (how == 2) x->dry[0][0] = 0.0f;
			if (how == 3) x->dry[0][0] = 0.5f;
			if (how == 4) x->route_dry[0] = 0.0f;
			const float to = how == 3 ? 0.375f : 0.25f, d = 0.5f - to;
			mix(); CHECK(fabsf(out[0] - (to + 0.96f * d)) < tol && fabsf(out[256 * 8] - (to + 0.5f * d)) < tol && fabsf(out[511 * 8] - (to + 0.04f * d)) < 1e-4f);
			mix(); CHECK(off(to) < tol);
			mix(); CHECK(off(to) < tol);
			x->bypass_dry = 0; sys.bank_limit[0] = 512; x->dry[0][0] = 1.0f; x->route_dry[0] = 1.0f;
			if (how == 0) x->eq_dry = !eq;                      /* and switched in silence */
			mix(); CHECK(fabsf(out[0] - (to + 0.04f * d)) < tol && fabsf(out[256 * 8] - (to + 0.5f * d)) < tol);
			mix(); CHECK(off(0.5f) < tol);
		}
	x = start(1); mix(); mix(); CHECK(off(0.25f) == 0.0f);
	for (int c = 0; c < MS_CHANNELS; c++) sys.bus_vol[MS_PATH_DRY][0][c][c] = 0.5f;     /* the master volume */
	mix(); CHECK(fabsf(out[0] - 0.245f) < tol && fabsf(out[128 * 8] - 0.22815f) < 1e-4f);
	mix(); CHECK(off(0.125f) == 0.0f);
	fill(0x4000);

	/* a new system starts without the old one's kept half block */
	x = start(1); x->eq_bands = bands; x->eq_dry = 1; mix();
	x = start(1); mix(); CHECK(fabsf(out[0] - 0.02f) < tol && fabsf(out[256 * 8] - 0.25f) < tol);

	/* the largest equalised voice fits: 8 float channels at 4x pitch (silent input) */
	fill(0);
	x = start(1); x->eq_bands = bands; x->eq_dry = 1; x->channels = 8; x->input_type = MS_IN_FLOAT32; x->pitch = MS_MAX_PITCH;
	{
		static ms_voice v[4]; static uint8_t stage[MS_STAGE_BYTES]; int next = 0; uint32_t used = 0;
		CHECK(ms_plan_period(&sys, MS_PERIOD_FRAMES, &next, v, 4, stage, sizeof stage, &used) == 1 && used <= sizeof stage);
	}

	/* stream 65 of 65 comes in a second batch: its stop, its fade and its start must survive */
	fill(0x0100);                                                   /* 1/128 each */
	x = start(65);
	mix(); CHECK(fabsf(out[0] - 0.04f * 65 / 128) < tol);
	mix(); CHECK(off(65.0f / 128) < tol);
	x->stop_pending = 1; mix();
	CHECK(fabsf(out[0] - (64 + 0.96f) / 128) < tol && x->status == MS_ST_OFF);
	mix(); CHECK(off(64.0f / 128) < tol);

	printf("libmstream-eqmix: %d checks, %d failures\n", checks, failures);
	return failures != 0;
}
