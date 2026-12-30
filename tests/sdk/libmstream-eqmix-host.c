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

static ms_stream *start_buses(int streams, int subs)
{
	ms_config mc = { streams, subs, 0, 0 };
	free(mem); mem = malloc((size_t)ms_needed_size(&mc, 0));
	ms_system_init(&sys, mem, &mc);
	for (int b = 0; b <= subs; b++) for (int c = 0; c < MS_CHANNELS; c++) sys.bus_vol[MS_PATH_DRY][b][c][c] = 1.0f;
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
static ms_stream *start(int streams) { return start_buses(streams, 0); }
static void mix(void) { ms_mix_period(&sys, out, MS_PERIOD_FRAMES); }
static void fill(int value) { for (size_t k = 0; k < sizeof in; k += 2) { in[k] = (uint8_t)(value >> 8); in[k + 1] = (uint8_t)value; } }
static void box(int lo, int hi, float v) { for (int i = 0; i < 512; i++) bands[i] = i >= lo && i < hi ? v : 0.0f; }

static void range(float *b, const int *r, float v) { for (int i = 0; i < 512; i++) b[i] = i >= r[0] && i < r[1] ? v : 0.0f; }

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

/* renders every batch but number fail_at, which fails before it is rendered */
static ms_voice bv[64];
static uint8_t bstage[MS_STAGE_BYTES] __attribute__((aligned(16)));
static int fail_at, batches;
static int failing(void *ctx, uint32_t count, uint32_t staged, int batch, int final)
{
	(void)ctx; (void)staged; (void)final;
	if (++batches == fail_at) return -1;
	ms_render_period(bv, count, bstage, out, MS_PERIOD_FRAMES, batch);
	return 0;
}
static int signal_failing(int at) { batches = 0; fail_at = at; return ms_signal_period(&sys, MS_PERIOD_FRAMES, bv, 64, bstage, sizeof bstage, failing, 0); }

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

	/* started again and muted before the next period: what sounded fades out, then it is silent */
	x = start(1); mix(); mix(); ms_stream_play(&sys, 0); x->bypass_dry = 1;
	mix(); CHECK(fabsf(out[0] - 0.48f) < tol && fabsf(out[511 * 8] - 0.02f) < 1e-4f); mix(); CHECK(off(0.0f) == 0.0f);

	/* started again after its end and muted before the next period: silent, also in the period after */
	x = start(1); mix(); mix(); x->status = MS_ST_OFF; mix(); ms_stream_play(&sys, 0); x->bypass_dry = 1;
	mix(); CHECK(off(0.0f) == 0.0f); mix(); CHECK(off(0.0f) == 0.0f);

	/* a new system starts without the old one's kept half block */
	x = start(1); x->eq_bands = bands; x->eq_dry = 1; mix();
	x = start(1); mix(); CHECK(fabsf(out[0] - 0.02f) < tol && fabsf(out[256 * 8] - 0.25f) < tol);

	/* equalised buses, measured: the factors of the stream, its bus and master multiply */
	static const struct { int own[2], sub[2], master[2]; struct sample s[9]; } paths[] = {
		{ { 0, 0 }, { 0, 128 }, { 0, 0 }, { { 700, 2.441407e-04f }, { 990, 7.955248e-03f }, { 999, 5.609693e-02f }, { 1000, 6.225582e-02f }, { 1001, 5.609691e-02f }, { 1023, -2.615083e-03f }, { 1024, -2.331594e-04f }, { 1100, 2.331588e-04f }, { 1400, -2.331604e-04f } } },
		{ { 0, 0 }, { 0, 0 }, { 0, 128 }, { { 700, 2.441407e-04f }, { 990, 7.955248e-03f }, { 999, 5.609693e-02f }, { 1000, 6.225582e-02f }, { 1001, 5.609691e-02f }, { 1023, -2.615083e-03f }, { 1024, -2.331594e-04f }, { 1100, 2.331588e-04f }, { 1400, -2.331604e-04f } } },
		{ { 0, 200 }, { 100, 512 }, { 0, 0 }, { { 700, -7.441491e-05f }, { 990, -5.670681e-04f }, { 999, 1.461080e-02f }, { 1000, 2.441405e-02f }, { 1001, 1.461078e-02f }, { 1023, -1.516890e-03f }, { 1024, -2.794365e-03f }, { 1100, 4.201951e-04f }, { 1400, 3.880356e-05f } } },
		{ { 0, 0 }, { 0, 200 }, { 100, 512 }, { { 700, -7.441491e-05f }, { 990, -5.670681e-04f }, { 999, 1.461080e-02f }, { 1000, 2.441405e-02f }, { 1001, 1.461078e-02f }, { 1023, -1.516890e-03f }, { 1024, -2.794365e-03f }, { 1100, 4.201951e-04f }, { 1400, 3.880356e-05f } } },
		{ { 0, 300 }, { 100, 512 }, { 0, 200 }, { { 700, -3.720745e-05f }, { 990, -2.835340e-04f }, { 999, 7.305400e-03f }, { 1000, 1.220702e-02f }, { 1001, 7.305391e-03f }, { 1023, -7.584448e-04f }, { 1024, -1.397183e-03f }, { 1100, 2.100975e-04f }, { 1400, 1.940178e-05f } } } };
	static float bus1[512], bus2[512], master[512];
	for (int c = 0; c < 5; c++) {
		fill(0); in[2000] = 0x40;
		x = start_buses(1, 2); x->route_dry[0] = 0.0f; x->route_dry[1] = 1.0f;
		range(bands, paths[c].own, 0.5f); range(bus1, paths[c].sub, 0.5f); range(master, paths[c].master, 0.5f);
		x->eq_bands = bands; x->eq_dry = paths[c].own[1] != 0;
		sys.bus_eq_bands[1] = bus1; sys.bus_eq_dry[1] = paths[c].sub[1] != 0;
		sys.bus_eq_bands[0] = master; sys.bus_eq_dry[0] = paths[c].master[1] != 0;
		for (int t = 0; t < 4; t++) { mix(); for (int i = 0; i < MS_PERIOD_FRAMES; i++) rec[t * MS_PERIOD_FRAMES + i] = out[i * MS_CHANNELS]; }
		for (int i = 0; i < 9; i++) CHECK(fabsf(rec[paths[c].s[i].at] - paths[c].s[i].v) < 3e-7f);
	}

	/* the same sound by two ways, one of them equalised, and by two equalised ones */
	const float flat = 1e-5f;
	const int all[2] = { 0, 512 };
	fill(0x2000);
	x = start_buses(1, 2); x->route_dry[1] = x->route_dry[2] = 1.0f;
	range(bus1, all, 0.5f); range(bus2, all, 0.25f); range(master, all, 2.0f);
	sys.bus_eq_bands[1] = bus1; sys.bus_eq_bands[2] = bus2; sys.bus_eq_bands[0] = master;
	mix(); mix(); CHECK(off(0.75f) == 0.0f);
	sys.bus_eq_dry[1] = 1; mix(); mix(); CHECK(off(0.625f) < flat);
	sys.bus_eq_dry[2] = 1; mix(); mix(); CHECK(off(0.4375f) < flat);
	sys.bus_eq_dry[0] = 1; mix(); mix(); CHECK(off(0.875f) < flat);
	CHECK(ms_route_set(&sys, 0x80001, 0x80002, 2, MS_ROUTE_ON, 1.0f, 1.0f) == 0);   /* bus 1 through bus 2 as well: + 0.25 x 0.5 x 0.25 x 2 */
	mix(); mix(); CHECK(off(0.9375f) < flat);
	sys.bus_eq_dry[0] = sys.bus_eq_dry[1] = sys.bus_eq_dry[2] = 0; mix(); mix(); CHECK(off(1.0f) == 0.0f);

	/* switching a bus's equaliser on and off does not disturb a steady sound */
	x = start_buses(1, 2); range(bus1, all, 1.0f); sys.bus_eq_bands[1] = bus1; x->route_dry[0] = 0.0f; x->route_dry[1] = 1.0f;
	mix(); mix(); sys.bus_eq_dry[1] = 1; mix(); CHECK(off(0.25f) < flat); mix(); CHECK(off(0.25f) < flat);
	sys.bus_eq_dry[1] = 0; mix(); CHECK(off(0.25f) < flat); mix(); CHECK(off(0.25f) == 0.0f);

	/* a stream whose parts do not fit in one batch goes on in the next and advances once */
	x = start_buses(40, 2);
	for (int i = 0; i < 40; i++) sys.streams[i].route_dry[1] = sys.streams[i].route_dry[2] = 1.0f;
	fill(0x0100); range(bus1, all, 1.0f); range(bus2, all, 1.0f);
	sys.bus_eq_bands[1] = bus1; sys.bus_eq_bands[2] = bus2; sys.bus_eq_dry[1] = sys.bus_eq_dry[2] = 1;
	mix(); mix(); CHECK(off(3.0f * 40 / 128) < 1e-4f && sys.streams[21].offset == 2048 && sys.streams[39].offset == 2048);
	x->env_on = 1; x->releasing = 1; x->release_value = 1.0f; x->env_release_ms = 200;
	sys.streams[21].env_on = 1; sys.streams[21].releasing = 1; sys.streams[21].release_value = 1.0f; sys.streams[21].env_release_ms = 200;
	mix(); CHECK(fabsf(sys.streams[21].release_value - (1.0f - 4.0f / 75.0f)) < 1e-4f && sys.streams[21].offset == 3072);

	/* a period that fails between the batches of one stream leaves nothing behind for the next try */
	{
		static uint8_t half[1 << 18];
		for (size_t i = 0; i < sizeof half; i += 4) half[i] = 0x3f;   /* 0.5f, big-endian */
		for (int at = 1; at <= 3; at++) {   /* of four: with the last one the stream is committed */
			x = start_buses(1, 7); range(bus1, all, 1.0f);
			x->buf[0] = half; x->size[0] = sizeof half; x->channels = 8; x->input_type = MS_IN_FLOAT32; x->pitch = MS_MAX_PITCH; x->route_dry[0] = 0.0f;
			for (int b = 1; b <= 7; b++) { x->route_dry[b] = 0.125f; sys.bus_eq_bands[b] = bus1; sys.bus_eq_dry[b] = 1; }
			CHECK(signal_failing(at) == -1 && x->offset == 0 && x->fade_in);
			CHECK(signal_failing(0) == 0 && batches == 4 && fabsf(out[0] - 0.0175f) < tol);
		}
	}

	/* more sets than the table holds: every bus still plays, at the right level when the factors are 1 */
	fill(0x2000); x = start_buses(1, 31);
	for (int b = 0; b <= 31; b++) { sys.bus_eq_bands[b] = bus1; sys.bus_eq_dry[b] = 1; }
	for (int b = 2; b <= 31; b++) for (int d = b > 3 ? b - 3 : 1; d < b; d++) CHECK(ms_route_set(&sys, 0x80000 | b, 0x80000 | d, 2, MS_ROUTE_ON, 0.25f, 0.25f) == 0);
	{
		double level[32] = { 1.0, 1.0 };
		for (int b = 2; b <= 31; b++) { level[b] = 1.0; for (int d = b > 3 ? b - 3 : 1; d < b; d++) level[b] += 0.25 * level[d]; }
		x->route_dry[0] = 0.0f; x->route_dry[31] = 1.0f; x->route_dry[12] = 1.0f;
		mix(); mix(); CHECK(off((float)(0.25 * (level[31] + level[12]))) < 2e-3f);
	}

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

	/* the wet path, measured: each case opens one way, dry or wet, at the stream (bit 0), the
	 * bus (bit 1) and the master (bit 2); every factor has a value of its own */
	{
		static const float plain[8] = { 0.1968872f, 0.1806490f, 0.1706167f, 0.1565452f, 0.1914930f, 0.1756997f, 0.1659422f, 0.1522563f };
		static const float gained[8] = { 0.1968872f, 0.1065829f, 0.0904268f, 0.0489517f, 0.0900017f, 0.0487215f, 0.0413362f, 0.0223769f };
		for (int gains = 0; gains < 2; gains++)
			for (int k = 0; k < 9; k++) {
				const int all = k == 8;
				fill(0x4000);
				x = start_buses(1, 1); x->route_dry[0] = 0.0f; x->route_dry[1] = x->route_wet[1] = 1.0f;
				x->dry[0][0] = all || !(k & 1) ? 0.97f : 0.0f; x->wet[0][0] = all || k & 1 ? 0.89f : 0.0f;
				for (int b = 0; b < 2; b++) { memset(sys.bus_vol[0][b], 0, sizeof sys.bus_vol[0][b]); memset(sys.bus_vol[1][b], 0, sizeof sys.bus_vol[1][b]); }
				sys.bus_vol[0][1][0][0] = all || !(k & 2) ? 0.83f : 0.0f; sys.bus_vol[1][1][0][0] = all || k & 2 ? 0.79f : 0.0f;
				sys.bus_vol[0][0][0][0] = all || !(k & 4) ? 0.73f : 0.0f; sys.bus_vol[1][0][0][0] = all || k & 4 ? 0.71f : 0.0f;
				ms_route_set(&sys, 1, 0, 2, MS_ROUTE_ON, 0.67f, 0.61f);
				if (gains) { x->wet_in_gains[0] = 0.59f; sys.bus_wet_in_gain[1] = 0.53f; sys.bus_wet_in_gain[0] = 0.47f; }
				const float want = all ? (gains ? 0.6452848f : 1.3900890f) : (gains ? gained : plain)[k];
				mix(); CHECK(fabsf(out[256 * 8] - 0.5f * want) < 1e-6f); mix(); CHECK(off(want) < 1e-6f);
				/* an equaliser on one way only filters that way: here it takes everything away */
				memset(bus1, 0, sizeof bus1); sys.bus_eq_bands[1] = bus1; sys.bus_eq_dry[1] = 1; sys.bus_eq_wet[1] = 0;
				mix(); mix(); if (!all) CHECK(off(k & 2 ? want : 0.0f) < 1e-6f);
				sys.bus_eq_dry[1] = 0; sys.bus_eq_wet[1] = 1;
				mix(); mix(); if (!all) CHECK(off(k & 2 ? 0.0f : want) < 1e-6f);
				sys.bus_eq_wet[1] = 0; x->eq_bands = bus1; x->eq_dry = 1; x->eq_wet = 0;
				mix(); mix(); if (!all) CHECK(off(k & 1 ? want : 0.0f) < 1e-6f);
				x->eq_dry = 0; x->eq_wet = 1;
				mix(); mix(); if (!all) CHECK(off(k & 1 ? 0.0f : want) < 1e-6f);
			}
		/* a bypass closes one way of the stream; a route that is off closes one way of the bus */
		for (int k = 0; k < 4; k++) {
			fill(0x4000);
			x = start_buses(1, 1); x->route_dry[0] = 0.0f; x->route_dry[1] = x->route_wet[1] = 1.0f; x->dry[0][0] = 0.97f; x->wet[0][0] = k < 2 ? 0.89f : 0.0f; x->wet_in_gains[0] = 0.59f;
			sys.bus_vol[1][1][0][0] = k < 2 ? 0.0f : 0.79f; sys.bus_wet_in_gain[1] = 0.53f;
			if (k == 0) x->bypass_dry = 1;
			if (k == 1) x->bypass_wet = 1;
			if (k >= 2) ms_route_set(&sys, 1, 0, k == 2, MS_ROUTE_OFF, 0.0f, 0.0f);
			static const float want[4] = { 0.5f * 0.89f * 0.59f, 0.485f, 0.485f, 0.485f * 0.79f * 0.53f };
			mix(); mix(); CHECK(off(want[k]) < 1e-6f);
		}
		/* measured: on a bus that works on samples no equaliser acts, its own or a stream's */
		for (int time = 0; time < 2; time++) for (int own = 0; own < 2; own++) {
			fill(0x4000);
			x = start_buses(1, 1); x->route_dry[0] = 0.0f; x->route_dry[1] = x->route_wet[1] = 1.0f; x->wet[0][0] = 1.0f; sys.time_buses = time ? 2u : 1u;
			range(bus1, all, 0.5f);
			if (own) { x->eq_bands = bus1; x->eq_dry = x->eq_wet = 1; } else { sys.bus_eq_bands[1] = bus1; sys.bus_eq_dry[1] = sys.bus_eq_wet[1] = 1; }
			mix(); mix(); CHECK(off(time ? 1.0f : 0.5f) < tol);
		}
		/* bus 1 reaches the master only through its wet way to bus 2 */
		fill(0x4000);
		x = start_buses(1, 2); x->route_dry[0] = 0.0f; x->route_dry[1] = 1.0f;
		memset(sys.bus_vol[0][1], 0, sizeof sys.bus_vol[0][1]); sys.bus_vol[1][1][0][0] = 0.79f;
		ms_route_set(&sys, 1, 0, 2, MS_ROUTE_OFF, 0.0f, 0.0f); ms_route_set(&sys, 1, 2, MS_PATH_WET, MS_ROUTE_ON, 0.0f, 0.61f);
		mix(); mix(); CHECK(off(0.5f * 0.79f * 0.61f) < 1e-6f);
		/* the wet path of a stream is mono, measured: its channels with their gains, then the volumes of channel 0 */
		static uint8_t two[1 << 16];
		for (size_t i = 0; i < sizeof two; i += 4) { two[i] = 0x40; two[i + 2] = 0x20; }   /* 0.5 and 0.25 */
		x = start(1); x->buf[0] = two; x->size[0] = sizeof two; x->channels = 2; x->route_wet[0] = 1.0f;
		memset(x->dry, 0, sizeof x->dry); x->wet[0][0] = 0.89f; x->wet[1][0] = x->wet[1][1] = 0.83f;
		x->wet_in_gains[0] = 0.43f; x->wet_in_gains[1] = 0.41f;
		mix(); mix(); CHECK(off((0.5f * 0.43f + 0.25f * 0.41f) * 0.89f) < 1e-6f && out[1] == 0.0f);
	}

	printf("libmstream-eqmix: %d checks, %d failures\n", checks, failures);
	return failures != 0;
}
