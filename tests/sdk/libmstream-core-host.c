/* Host tests for the libmstream core (sdk/libmstream/ms_core.c): sizing, layout,
 * stream numbering and status, buffer consumption and the callback queue.
 * Prints one line per check and "libmstream-core: N passed / M failed". */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "../../sdk/libmstream/ms_core.h"
#include "../../sdk/libmstream/ms_mix.h"
#include "../../sdk/libmstream/ms_job.h"   /* its layout asserts run on the host too */

static int pass, failn;
#define CHECK(name, cond) do { if (cond) { pass++; printf("  PASS %s\n", name); } \
	else { failn++; printf("  FAIL %s\n", name); } } while (0)

static int ncb, last_stream, last_type, last_size;
static const void *last_buf;
static void *last_user;
static void cb(int s, void *user, int type, void *buf, int size)
{
	ncb++; last_stream = s; last_user = user; last_type = type; last_buf = buf; last_size = size;
}

/* handlers telling apart the stream that raised an event from a later one in the same slot */
static int na, nb, na_type;
static void cb_a(int s, void *user, int type, void *buf, int size) { (void)s; (void)user; (void)buf; (void)size; na++; na_type = type; }
static void cb_b(int s, void *user, int type, void *buf, int size) { (void)s; (void)user; (void)type; (void)buf; (void)size; nb++; }

/* a batch renderer that fails on call `fail_at` (0: never) */
static int calls, fail_at;
static int fake_batch(void *ctx, uint32_t count, uint32_t staged, int batch, int final)
{
	(void)ctx; (void)count; (void)staged; (void)batch; (void)final;
	return ++calls == fail_at ? -1 : 0;
}

/* a batch renderer that notes what it was given */
static int seen_batches;
static uint32_t seen_count, seen_staged;
static int seen_batch(void *ctx, uint32_t count, uint32_t staged, int batch, int final)
{
	(void)ctx; (void)batch; (void)final;
	seen_batches++; seen_count = count; seen_staged = staged;
	return 0;
}

/* The batch 1 render tests build streams by hand: give them the path SetInfo and
 * an application would (a gain-1 route to master, master volume = identity). */
static void master_unity(ms_system *sys)
{
	for (int c = 0; c < MS_CHANNELS; c++) sys->bus_vol[MS_PATH_DRY][0][c][c] = 1.0f;
}
static void to_master(ms_stream *st) { st->route_dry[0] = 1.0f; }

/* bus mixing (measured P10): input x stream route x sub-bus volume x bus route x master volume */
static void bus_mixing(void)
{
	ms_config mc = { 4, 4, 0, 0 };
	void *mem = malloc((size_t)ms_needed_size(&mc, 0));
	static ms_system bs;
	ms_system_init(&bs, mem, &mc);
	static uint8_t in[32768];
	for (int k = 0; k < (int)sizeof in; k += 2) { in[k] = 0x20; in[k + 1] = 0x00; }   /* 0x2000 = 0.25 */
	static float o[MS_PERIOD_FRAMES * MS_CHANNELS];
	const int t = ms_stream_open(&bs);
	ms_stream *x = &bs.streams[t];
	x->buf[0] = in; x->size[0] = sizeof in; x->channels = 1; x->pitch = 48000; x->input_type = MS_IN_PCM16_BE;
	x->dry[0][0] = 1.0f;
	ms_stream_route_reset(x, MS_BUS_FLAG, 4);   /* gain 1 to master, as SetInfo leaves it */
	ms_stream_play(&bs, t);
	ms_mix_period(&bs, o, MS_PERIOD_FRAMES);
	CHECK("bus mix: master volume 0 (the default) passes nothing", o[0] == 0.0f);
	bs.bus_vol[MS_PATH_DRY][0][0][0] = 1.0f;
	ms_mix_period(&bs, o, MS_PERIOD_FRAMES);   /* crosses over */
	ms_mix_period(&bs, o, MS_PERIOD_FRAMES);
	CHECK("bus mix: master route 1, master volume 1 -> 0.25", o[0] == 0.25f && o[1] == 0.0f);
	x->route_dry[0] = 0.5f;
	ms_mix_period(&bs, o, MS_PERIOD_FRAMES);   /* crosses over */
	ms_mix_period(&bs, o, MS_PERIOD_FRAMES);
	CHECK("bus mix: the stream's master route gain scales it -> 0.125", o[0] == 0.125f);
	x->route_dry[0] = 1.0f; x->route_dry[1] = 1.0f;
	ms_route_set(&bs, MS_BUS_FLAG | 1, MS_BUS_FLAG, 2, MS_ROUTE_ON, 1.0f, 1.0f);
	ms_mix_period(&bs, o, MS_PERIOD_FRAMES);   /* crosses over */
	ms_mix_period(&bs, o, MS_PERIOD_FRAMES);
	CHECK("bus mix: sub-bus 1 with volume 0 adds nothing -> 0.25", o[0] == 0.25f);
	x->route_dry[0] = 0.0f; x->route_dry[1] = 0.5f;
	ms_route_set(&bs, MS_BUS_FLAG | 1, MS_BUS_FLAG, 2, MS_ROUTE_ON, 0.5f, 0.5f);
	bs.bus_vol[MS_PATH_DRY][1][0][0] = 0.5f;
	ms_mix_period(&bs, o, MS_PERIOD_FRAMES);   /* crosses over */
	ms_mix_period(&bs, o, MS_PERIOD_FRAMES);
	CHECK("bus mix: 0.25 x route 0.5 x sub volume 0.5 x bus route 0.5 x master 1 = 0.03125", o[0] == 0.03125f);
	ms_route_set(&bs, MS_BUS_FLAG | 1, MS_BUS_FLAG, 2, MS_ROUTE_OFF, 1.0f, 1.0f);
	ms_mix_period(&bs, o, MS_PERIOD_FRAMES);   /* crosses over */
	ms_mix_period(&bs, o, MS_PERIOD_FRAMES);
	CHECK("bus mix: sub-bus route off -> silence", o[0] == 0.0f);
	/* a chain sub2 -> sub1 -> master, and a channel moved by a bus matrix */
	ms_route_set(&bs, MS_BUS_FLAG | 1, MS_BUS_FLAG, 2, MS_ROUTE_ON, 1.0f, 1.0f);
	ms_route_set(&bs, MS_BUS_FLAG | 2, MS_BUS_FLAG | 1, 2, MS_ROUTE_ON, 1.0f, 1.0f);
	bs.bus_vol[MS_PATH_DRY][1][0][0] = 1.0f;
	bs.bus_vol[MS_PATH_DRY][2][0][1] = 1.0f;   /* sub2 moves FL to FR */
	bs.bus_vol[MS_PATH_DRY][1][1][1] = 1.0f;
	bs.bus_vol[MS_PATH_DRY][0][1][1] = 1.0f;
	x->route_dry[1] = 0.0f; x->route_dry[2] = 1.0f;
	ms_mix_period(&bs, o, MS_PERIOD_FRAMES);   /* crosses over */
	ms_mix_period(&bs, o, MS_PERIOD_FRAMES);
	/* sub-buses start routed to master (measured, batch 1): sub2 reaches it twice */
	CHECK("bus mix: sub2 -> master and sub2 -> sub1 -> master both count, FL moved to FR", o[0] == 0.0f && o[1] == 0.5f);
	ms_route_set(&bs, MS_BUS_FLAG | 2, MS_BUS_FLAG, 2, MS_ROUTE_OFF, 1.0f, 1.0f);
	ms_mix_period(&bs, o, MS_PERIOD_FRAMES);   /* crosses over */
	ms_mix_period(&bs, o, MS_PERIOD_FRAMES);
	CHECK("bus mix: only the chain sub2 -> sub1 -> master -> 0.25 on FR", o[0] == 0.0f && o[1] == 0.25f);
	/* linear resampling (measured P11): input alternating 0 / 0.5 */
	ms_stream_close(&bs, t);
	static uint8_t alt[16384];
	for (int k = 0; k < (int)sizeof alt; k += 4) { alt[k] = 0; alt[k + 1] = 0; alt[k + 2] = 0x40; alt[k + 3] = 0; }
	const int r = ms_stream_open(&bs);
	ms_stream *y = &bs.streams[r];
	y->buf[0] = alt; y->size[0] = sizeof alt; y->channels = 1; y->input_type = MS_IN_PCM16_BE;
	y->dry[0][0] = 1.0f;
	ms_stream_route_reset(y, MS_BUS_FLAG, 4);
	ms_route_set(&bs, MS_BUS_FLAG | 2, MS_BUS_FLAG | 1, 2, MS_ROUTE_OFF, 1.0f, 1.0f);
	y->pitch = 24000;
	ms_stream_play(&bs, r);
	y->fade_in = 0;   /* this check is about the interpolation, not the start fade */
	ms_mix_period(&bs, o, MS_PERIOD_FRAMES);
	CHECK("resample: half rate interpolates 0 .25 .5 .25",
	      o[0] == 0.0f && o[8] == 0.25f && o[16] == 0.5f && o[24] == 0.25f && o[32] == 0.0f);
	y->pitch = 12000;
	ms_mix_period(&bs, o, MS_PERIOD_FRAMES);
	CHECK("resample: quarter rate interpolates 0 .125 .25 .375 .5",
	      o[0] == 0.0f && o[8] == 0.125f && o[16] == 0.25f && o[24] == 0.375f && o[32] == 0.5f);
	CHECK("resample: the last frame of a period interpolates toward the staged next frame",
	      o[(MS_PERIOD_FRAMES - 1) * MS_CHANNELS] == 0.125f);
	y->pitch = 48000;
	ms_mix_period(&bs, o, MS_PERIOD_FRAMES);
	CHECK("resample: the output rate copies the input", o[0] == 0.0f && o[8] == 0.5f && o[16] == 0.0f);
	free(mem);
}

/* envelopes (measured P7): (0 ms, 0) (100 ms, 1) (300 ms, 0.5); a period is 10.67 ms */
static void envelopes(void)
{
	static ms_stream e;
	memset(&e, 0, sizeof e);
	const uint32_t xs[3] = {0, 100 * 48, 300 * 48};
	const float ys[3] = {0.0f, 1.0f, 0.5f};
	for (int i = 0; i < 3; i++) { e.env_x[i] = xs[i]; e.env_y[i] = ys[i]; }
	e.env_points = 3; e.env_loop = MS_ENV_NO_LOOP; e.env_on = 1;
	CHECK("env: 8 ms into the attack = 0.08", fabsf(ms_env_value(&e, 384) - 0.08f) < 1e-5f);
	CHECK("env: 104 ms = 0.99 (linear decay)", fabsf(ms_env_value(&e, 4992) - 0.99f) < 1e-5f);
	CHECK("env: holds the last point (0.5)", ms_env_value(&e, 1000 * 48) == 0.5f);
	e.env_exp = 1;
	CHECK("env: EXP squares the progress (40 ms = 0.16)", fabsf(ms_env_value(&e, 1920) - 0.16f) < 1e-5f);
	CHECK("env: EXP decay (1 - 0.5 x 0.18^2 = 0.9838)", fabsf(ms_env_value(&e, 4992 + 32 * 48) - 0.9838f) < 1e-4f);
	e.env_exp = 0; e.env_loop = 1;
	CHECK("env: loop wraps to point 1 (328 ms = 0.93)", fabsf(ms_env_value(&e, 15744) - 0.93f) < 1e-4f);
	e.env_loop = MS_ENV_NO_LOOP;
	e.env_x[0] = 20 * 48;
	CHECK("env: before a late first point, its Y", ms_env_value(&e, 0) == 0.0f);

	/* the mixer: one value per 128-frame block, advanced by the period */
	ms_config mc = { 2, 0, 0, 0 };
	void *mem = malloc((size_t)ms_needed_size(&mc, 0));
	static ms_system es;
	ms_system_init(&es, mem, &mc);
	master_unity(&es);
	static uint8_t in[65536];
	for (int k = 0; k < (int)sizeof in; k += 2) { in[k] = 0x40; in[k + 1] = 0x00; }   /* 0.5 */
	static float o[MS_PERIOD_FRAMES * MS_CHANNELS];
	const int s = ms_stream_open(&es);
	ms_stream *x = &es.streams[s];
	x->buf[0] = in; x->size[0] = sizeof in; x->channels = 1; x->pitch = 48000; x->input_type = MS_IN_PCM16_BE;
	x->dry[0][0] = 1.0f;
	to_master(x);
	for (int i = 0; i < 3; i++) { x->env_x[i] = xs[i]; x->env_y[i] = ys[i]; }
	x->env_points = 3; x->env_loop = MS_ENV_NO_LOOP; x->env_on = 1;
	ms_stream_play(&es, s);
	ms_mix_period(&es, o, MS_PERIOD_FRAMES);
	CHECK("env mix: period 0 starts at 0, its last block uses 8 ms (x the start fade: .0384)",
	      o[0] == 0.0f && fabsf(o[511 * 8] - 0.0384f) < 2e-4f);
	CHECK("env mix: GetCurrentEnv = the last block's value", fabsf(x->env_value - 0.08f) < 1e-5f);
	ms_mix_period(&es, o, MS_PERIOD_FRAMES);
	CHECK("env mix: period 1 frame 0 = 0.5 x env(512), frame 511 = 0.5 x env(896)",
	      fabsf(o[0] - 0.5f * 512.0f / 4800.0f) < 1e-5f && fabsf(o[511 * 8] - 0.5f * 896.0f / 4800.0f) < 1e-5f);
	CHECK("env mix: constant within a block", o[100 * 8] == o[0] && o[127 * 8] == o[0] && o[128 * 8] != o[0]);
	x->env_bypass = 1;
	ms_mix_period(&es, o, MS_PERIOD_FRAMES);
	CHECK("env mix: bypassed, the envelope falls and the unchanged sound rises (.96 and .04 at both ends), and the envelope advances",
	      fabsf(o[0] - 0.5f * (0.96f * 1024.0f / 4800.0f + 0.04f)) < 1e-5f && fabsf(o[511 * 8] - 0.5f * (0.04f * 1408.0f / 4800.0f + 0.96f)) < 1e-4f &&
	      fabsf(x->env_value - 1408.0f / 4800.0f) < 1e-5f);
	ms_mix_period(&es, o, MS_PERIOD_FRAMES);
	CHECK("env mix: bypassed, then the sound is unchanged", o[0] == 0.5f && o[511 * 8] == 0.5f);
	free(mem);
}

/* priority banks (measured P8 / P8b): four playing streams in bank 1 */
static void priority(void)
{
	ms_config mc = { 6, 0, 0, 0 };
	void *mem = malloc((size_t)ms_needed_size(&mc, 0));
	static ms_system ps;
	ms_system_init(&ps, mem, &mc);
	master_unity(&ps);
	static uint8_t in[65536];
	for (int k = 0; k < (int)sizeof in; k += 2) { in[k] = 0x40; in[k + 1] = 0x00; }
	static float o[MS_PERIOD_FRAMES * MS_CHANNELS];
	int id[4];
	for (int i = 0; i < 4; i++) {
		id[i] = ms_stream_open(&ps);
		ms_stream *x = &ps.streams[id[i]];
		x->buf[0] = in; x->size[0] = sizeof in; x->channels = 1; x->pitch = 48000; x->input_type = MS_IN_PCM16_BE;
		x->dry[0][i] = 1.0f;   /* stream i -> speaker i */
		to_master(x);
		x->prio_bank = 1;
		ms_stream_play(&ps, id[i]);
		x->fade_in = i & 1;   /* 1 and 3 have not sounded yet: muted, they stay silent; 0 and 2 are past their start */
	}
	CHECK("prio: defaults (level OFF, threshold 1e7, limit 512)",
	      ps.streams[id[0]].prio_level == MS_PRIORITY_OFF && ps.bank_threshold[5] == 1e7f && ps.bank_limit[5] == 512);
	const float lv[4] = {1, 4, 2, 3};
	for (int i = 0; i < 4; i++) ps.streams[id[i]].prio_level = lv[i];
	ps.bank_limit[1] = 2;
	ms_mix_period(&ps, o, MS_PERIOD_FRAMES);
#define MUTED(i) ((ps.streams[id[i]].status & MS_ST_PRIO_MUTE) != 0)
	CHECK("prio: limit 2 keeps the two lowest levels (1, 2) and mutes 3 and 4",
	      !MUTED(0) && MUTED(1) && !MUTED(2) && MUTED(3));
	CHECK("prio: muted streams are silent", o[0] == 0.5f && o[1] == 0.0f && o[2] == 0.5f && o[3] == 0.0f);
	CHECK("prio: muted streams still advance", ps.streams[id[1]].offset == 1024u);
	ps.bank_limit[1] = 512;
	ps.bank_threshold[1] = 2.5f;
	ms_mix_period(&ps, o, MS_PERIOD_FRAMES);
	CHECK("prio: within the limit the threshold mutes nothing", !MUTED(0) && !MUTED(1) && !MUTED(2) && !MUTED(3));
	ps.bank_limit[1] = 1;
	ps.bank_threshold[1] = 0.5f;
	ms_mix_period(&ps, o, MS_PERIOD_FRAMES);
	CHECK("prio: over the limit, levels above the threshold are muted (all here)",
	      MUTED(0) && MUTED(1) && MUTED(2) && MUTED(3));
	ps.bank_threshold[1] = 1e7f;
	ps.streams[id[2]].prio_level = 1;   /* ties with stream 0 */
	ms_mix_period(&ps, o, MS_PERIOD_FRAMES);
	CHECK("prio: a tie goes to the lower stream number", !MUTED(0) && MUTED(2));
	ps.streams[id[0]].prio_level = MS_PRIORITY_OFF;
	ms_mix_period(&ps, o, MS_PERIOD_FRAMES);
	CHECK("prio: an OFF stream plays and does not count", !MUTED(0) && !MUTED(2) && MUTED(1) && MUTED(3));
	ps.streams[id[3]].prio_bank = 2;
	ms_mix_period(&ps, o, MS_PERIOD_FRAMES);
	CHECK("prio: banks are independent", !MUTED(3));
#undef MUTED
	free(mem);
}

/* the start fade and the KEYOFF release (measured P11b) */
static void fades(void)
{
	ms_config mc = { 2, 0, 0, 0 };
	void *mem = malloc((size_t)ms_needed_size(&mc, 0));
	static ms_system fs;
	ms_system_init(&fs, mem, &mc);
	master_unity(&fs);
	static uint8_t in[65536];
	for (int k = 0; k < (int)sizeof in; k += 2) { in[k] = 0x40; in[k + 1] = 0x00; }   /* 0.5 */
	static float o[MS_PERIOD_FRAMES * MS_CHANNELS];
	const int s = ms_stream_open(&fs);
	ms_stream *x = &fs.streams[s];
	x->buf[0] = in; x->size[0] = sizeof in; x->channels = 1; x->pitch = 48000; x->input_type = MS_IN_PCM16_BE;
	x->dry[0][0] = 1.0f;
	to_master(x);
	ms_stream_play(&fs, s);
	ms_mix_period(&fs, o, MS_PERIOD_FRAMES);
	CHECK("fade: frame 0 = .5 x .04, 128 = .0874, 256 = .25, 511 = .48",
	      fabsf(o[0] - 0.02f) < 1e-4f && fabsf(o[128 * 8] - 0.0874f) < 1e-4f && fabsf(o[256 * 8] - 0.25f) < 1e-4f &&
	          fabsf(o[511 * 8] - 0.48f) < 1e-4f);
	ms_mix_period(&fs, o, MS_PERIOD_FRAMES);
	CHECK("fade: only the first period", o[0] == 0.5f && o[511 * 8] == 0.5f);
	fs.streams[s].paused = 1; fs.streams[s].status |= MS_ST_PAUSE;
	ms_mix_period(&fs, o, MS_PERIOD_FRAMES);
	CHECK("fade: none while paused", fs.streams[s].fade_in == 0);

	/* release: envelope (0, 1) (50, 1), ReleaseRate 200 ms, KEYOFF */
	fs.streams[s].paused = 0; fs.streams[s].status &= ~MS_ST_PAUSE;
	x->env_x[0] = 0; x->env_y[0] = 1.0f; x->env_x[1] = 50 * 48; x->env_y[1] = 1.0f;
	x->env_points = 2; x->env_loop = MS_ENV_NO_LOOP; x->env_on = 1; x->env_release_ms = 200; x->env_value = 1.0f;
	x->releasing = 1; x->release_value = 1.0f;
	ms_mix_period(&fs, o, MS_PERIOD_FRAMES);
	CHECK("release: falls 1/75 per block (.9467 after a period)", fabsf(x->env_value - (1.0f - 4.0f / 75.0f)) < 1e-4f);
	CHECK("release: block gains used in the output, crossing over from the envelope", fabsf(o[511 * 8] - 0.5f * (0.96f * (1.0f - 4.0f / 75.0f) + 0.04f)) < 1e-4f);
	int periods = 1;
	while ((x->status & MS_ST_ON) && periods < 40) { ms_mix_period(&fs, o, MS_PERIOD_FRAMES); periods++; }
	CHECK("release: the stream stops when it reaches 0 (19th period)", !(x->status & MS_ST_ON) && periods == 19);
	free(mem);
}

/* Catmull-Rom above half rate (measured P11b / P11c): two periods at 36000 against
 * a reference computed here; the second period's first frames need the history
 * frame carried across the period boundary. */
static float cr_ref(const int16_t *x, int n, double pos)
{
	const int i = (int)pos;
	const float t = (float)(pos - i);
	const float p0 = i - 1 >= 0 ? x[i - 1] / 32768.0f : 0.0f;
	const float p1 = x[i] / 32768.0f, p2 = x[i + 1] / 32768.0f;
	const float p3 = i + 2 < n ? x[i + 2] / 32768.0f : 0.0f;
	if (t == 0.0f) return p1;
	return p1 + 0.5f * t * ((p2 - p0) + t * ((2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3) + t * (3.0f * (p1 - p2) + p3 - p0)));
}

static void cubic(void)
{
	ms_config mc = { 2, 0, 0, 0 };
	void *mem = malloc((size_t)ms_needed_size(&mc, 0));
	static ms_system cs;
	ms_system_init(&cs, mem, &mc);
	master_unity(&cs);
	enum { N = 8192 };
	static int16_t x[N];
	static uint8_t in[N * 2];
	for (int n = 0; n < N; n++) {
		x[n] = (int16_t)(((n * 37) % 11 - 5) * 1000);
		in[2 * n] = (uint8_t)((uint16_t)x[n] >> 8); in[2 * n + 1] = (uint8_t)x[n];
	}
	static float o[MS_PERIOD_FRAMES * MS_CHANNELS];
	const int s = ms_stream_open(&cs);
	ms_stream *y = &cs.streams[s];
	y->buf[0] = in; y->size[0] = sizeof in; y->channels = 1; y->pitch = 36000; y->input_type = MS_IN_PCM16_BE;
	y->dry[0][0] = 1.0f;
	to_master(y);
	ms_stream_play(&cs, s);
	y->fade_in = 0;
	float worst = 0.0f;
	for (int per = 0; per < 2; per++) {
		ms_mix_period(&cs, o, MS_PERIOD_FRAMES);
		for (int f = 0; f < MS_PERIOD_FRAMES; f++) {
			const double pos = (per * MS_PERIOD_FRAMES + f) * 0.75;
			const float d = fabsf(o[f * MS_CHANNELS] - cr_ref(x, N, pos));
			if (d > worst) worst = d;
		}
	}
	CHECK("cubic: two periods at 3/4 rate match Catmull-Rom (history kept across the boundary)", worst < 1e-5f);
	y->pitch = 24000;
	ms_mix_period(&cs, o, MS_PERIOD_FRAMES);
	const double base = 2 * MS_PERIOD_FRAMES * 0.75;
	const float lin = x[(int)base] / 32768.0f + (x[(int)base + 1] - x[(int)base]) / 32768.0f * (float)(base + 0.5 - (int)base);
	CHECK("cubic: half rate stays linear", fabsf(o[1 * MS_CHANNELS] - lin) < 1e-5f);
	free(mem);
}

/* fade-outs (measured P12): pause sounds one more period without advancing; STOP
 * sounds one more period, advancing, then finishes */
static void fade_outs(void)
{
	ms_config mc = { 2, 0, 0, 0 };
	void *mem = malloc((size_t)ms_needed_size(&mc, 0));
	static ms_system zs;
	ms_system_init(&zs, mem, &mc);
	master_unity(&zs);
	static uint8_t in[65536];
	for (int k = 0; k < (int)sizeof in; k += 2) { in[k] = 0x40; in[k + 1] = 0x00; }   /* 0.5 */
	static float o[MS_PERIOD_FRAMES * MS_CHANNELS];
	const int s = ms_stream_open(&zs);
	ms_stream *x = &zs.streams[s];
	x->buf[0] = in; x->size[0] = sizeof in; x->channels = 1; x->pitch = 48000; x->input_type = MS_IN_PCM16_BE;
	x->dry[0][0] = 1.0f;
	to_master(x);
	ms_stream_play(&zs, s);
	ms_mix_period(&zs, o, MS_PERIOD_FRAMES);
	ms_mix_period(&zs, o, MS_PERIOD_FRAMES);
	const uint32_t at = x->offset;
	/* pause as cellMSCoreSetPause does */
	x->paused = 1; x->status |= MS_ST_PAUSE; x->fade_out = 1;
	ms_mix_period(&zs, o, MS_PERIOD_FRAMES);
	CHECK("pause: one more period fades out (.48 -> .0244 at frame 480)",
	      fabsf(o[0] - 0.48f) < 1e-4f && fabsf(o[480 * 8] - 0.0244f) < 2e-4f);
	CHECK("pause: the position does not move", x->offset == at);
	ms_mix_period(&zs, o, MS_PERIOD_FRAMES);
	CHECK("pause: silent after", o[0] == 0.0f && o[511 * 8] == 0.0f && x->offset == at);
	x->paused = 0; x->status &= ~MS_ST_PAUSE; x->fade_in = 1;
	ms_mix_period(&zs, o, MS_PERIOD_FRAMES);
	ms_events_deliver(&zs);
	const int before = ncb;
	zs.global_callback = cb;
	x->stop_pending = 1;
	ms_mix_period(&zs, o, MS_PERIOD_FRAMES);
	CHECK("stop: one more period fades out", fabsf(o[0] - 0.48f) < 1e-4f && fabsf(o[480 * 8] - 0.0244f) < 2e-4f);
	CHECK("stop: that period advances", x->offset == at + 2u * 1024u);
	CHECK("stop: then OFF", x->status == MS_ST_OFF);
	ms_events_deliver(&zs);
	CHECK("stop: FINISHSTREAM raised", ncb == before + 1 && last_type == MS_CB_FINISHSTREAM);
	ms_mix_period(&zs, o, MS_PERIOD_FRAMES);
	CHECK("stop: silent after", o[0] == 0.0f);
	ncb = 0; last_type = 0; last_stream = 0; last_size = 0; last_buf = 0; last_user = 0;   /* later checks count from 0 */
	free(mem);
}

int main(void)
{
	bus_mixing();
	envelopes();
	priority();
	fades();
	cubic();
	fade_outs();
	/* sizing: the sizes the platform reports for valid configs */
	static const struct { int ch, sub, dsp, fl; int32_t size; } rows[] = {
		{1, 8, 2, 0, 727027}, {2, 8, 2, 0, 730557}, {32, 8, 2, 0, 836457}, {512, 8, 2, 0, 2530857},
		{32, 1, 2, 0, 355753}, {32, 31, 2, 0, 2415913}, {32, 0, 2, 0, 287081},
		{32, 8, 0, 0, 811497}, {32, 8, 7, 0, 898857}, {32, 8, 2, 1, 837129}, {32, 8, 2, 2, 1098601},
		{32, 8, 2, 3, 1099273}, {8, 1, 0, 0, 246073},
	};
	int ok = 1;
	for (unsigned i = 0; i < sizeof rows / sizeof rows[0]; i++) {
		ms_config c = { rows[i].ch, rows[i].sub, rows[i].dsp, rows[i].fl };
		if (ms_needed_size(&c, 0) != rows[i].size) { ok = 0; printf("    row %u: %d\n", i, ms_needed_size(&c, 0)); }
	}
	CHECK("sizing matches every measured row", ok);
	const char *why = 0;
	ms_config bad = { 0, 8, 2, 0 };
	CHECK("0 streams refused as 'max streams'", ms_needed_size(&bad, &why) == -1 && why && !strcmp(why, "max streams"));
	bad = (ms_config){ 32, 32, 2, 0 };
	CHECK("32 subs refused as 'max subs'", ms_needed_size(&bad, &why) == -1 && !strcmp(why, "max subs"));
	bad = (ms_config){ 32, 8, 8, 0 };
	CHECK("8 dsp pages refused as 'dsp page size'", ms_needed_size(&bad, &why) == -1 && !strcmp(why, "dsp page size"));

	/* layout fits for every valid stream count at the smallest other settings */
	int fits = 1;
	for (int ch = 1; ch <= MS_MAX_STREAMS; ch++) {
		ms_config c = { ch, 0, 0, 0 };
		int32_t n = ms_needed_size(&c, 0);
		void *m = malloc((size_t)n);
		ms_system s;
		if (ms_system_init(&s, m, &c) != 0) { fits = 0; printf("    no fit at %d streams\n", ch); }
		free(m);
	}
	CHECK("layout fits in the published size for 1..512 streams", fits);

	ms_config c = { 8, 1, 0, 0 };
	void *mem = malloc((size_t)ms_needed_size(&c, 0));
	ms_system sys;
	CHECK("init", ms_system_init(&sys, mem, &c) == 0 && sys.memory == mem);
	int fr, us;
	ms_stream_counts(&sys, &fr, &us);
	CHECK("8 free 0 used after init", fr == 8 && us == 0);

	int s0 = ms_stream_open(&sys), s1 = ms_stream_open(&sys);
	ms_stream_counts(&sys, &fr, &us);
	CHECK("first streams are 0 then 1", s0 == 0 && s1 == 1);
	CHECK("6 free 2 used", fr == 6 && us == 2);
	CHECK("status OFF (0) after open", ms_stream_status(&sys, s0) == MS_ST_OFF);
	ms_stream_close(&sys, s0);
	CHECK("a closed number is handed out again first", ms_stream_open(&sys) == 0);

	static uint8_t a[8192], b[8192];
	ms_stream *st = &sys.streams[s0];
	st->buf[0] = a; st->size[0] = sizeof a; st->buf[1] = b; st->size[1] = sizeof b;
	st->callback = cb; st->user = (void *)0x1234;
	ms_stream_play(&sys, s0);
	CHECK("status ON|PENDING (17) after play", ms_stream_status(&sys, s0) == 17);
	ms_stream_mixed(&sys, s0);
	CHECK("status ON (1) once mixed", ms_stream_status(&sys, s0) == MS_ST_ON);

	for (int t = 0; t < 7; t++) ms_stream_consume(&sys, s0, 1024);
	CHECK("no event before the buffer ends", sys.needed[s0] == 0 && sys.events[s0].seq == sys.events[s0].read);
	ms_stream_consume(&sys, s0, 1024);
	CHECK("one event at the buffer end, not yet delivered", sys.events[s0].seq != sys.events[s0].read && ncb == 0);
	CHECK("the stream's needed byte is set while its callback is pending", sys.needed[s0] == 1 && sys.needed[1] == 0);
	CHECK("the stream moved to the queued buffer", st->buf[0] == b && st->offset == 0);
	CHECK("delivery runs it once", ms_events_deliver(&sys) == 1 && ncb == 1);
	CHECK("delivery clears the needed byte", sys.needed[s0] == 0);
	CHECK("MOREDATA with the finished buffer, its size and the user data",
	      last_stream == s0 && last_type == MS_CB_MOREDATA && last_buf == a && last_size == 8192 && last_user == (void *)0x1234);
	CHECK("the two buffers take turns (measured)", ms_stream_consume(&sys, s0, 9000) == 9000 && st->buf[0] == a && st->buf[1] == b && st->offset == 808);

	CHECK("several callbacks nobody collected: the newest is delivered, once (measured)", ms_events_deliver(&sys) == 1 && last_buf == b && ms_events_deliver(&sys) == 0);
	/* the mixer can mark a callback again that this thread has just taken */
	sys.needed[s0] = 1;
	CHECK("a callback is delivered once, also when it is marked twice", ms_events_deliver(&sys) == 0);
	ncb = 0;
	ms_stream_close(&sys, s0);
	ms_events_deliver(&sys);
	CHECK("an explicit close raises no callback", ncb == 0 && ms_stream_status(&sys, s0) == MS_ST_CLOSED);

	/* AUTOCLOSE with nothing queued: one CLOSESTREAM (size 0, no MOREDATA), then closed (measured) */
	int s2 = ms_stream_open(&sys);
	ms_stream *a2 = &sys.streams[s2];
	a2->buf[0] = a; a2->size[0] = 4096; a2->flags = MS_STREAM_AUTOCLOSE;
	a2->callback = cb; a2->user = 0;
	ms_stream_play(&sys, s2);
	ncb = 0;
	ms_stream_consume(&sys, s2, 4096);
	ms_events_deliver(&sys);
	CHECK("AUTOCLOSE end: one CLOSESTREAM with size 0 and no MOREDATA",
	      ncb == 1 && last_type == MS_CB_CLOSESTREAM && last_size == 0 && last_stream == s2);
	CHECK("AUTOCLOSE end: the stream is closed and its number free again",
	      ms_stream_status(&sys, s2) == MS_ST_CLOSED && ms_stream_open(&sys) == s2);

	/* how a stream goes on and ends, all measured: the sound carries the sample's number */
	{
		static uint8_t one[8192], two[8192];
		static float o[MS_PERIOD_FRAMES * MS_CHANNELS];
		for (int i = 0; i < 4096; i++) {
			const int v = 1000 + i, w = -1000 - i;
			one[2 * i] = (uint8_t)(v >> 8); one[2 * i + 1] = (uint8_t)v; two[2 * i] = (uint8_t)(w >> 8); two[2 * i + 1] = (uint8_t)w;
		}
		for (int c = 0; c < 12; c++) {
			/* first and second size in samples; what stops it: 0 the data, 1 STOP in period 2, 2 a release that ends there; AUTOCLOSE */
			static const struct { int first, second, stop, closes, period, size; } k[12] = {
				{ 1536, 0, 0, 0, 2, 0 }, { 700, 0, 0, 0, 1, 0 }, { 200, 0, 0, 0, 0, 0 }, { 1536, 0, 0, 1, 2, 0 }, { 3000, 2500, 1, 0, 2, 5000 },
				{ 512, 2500, 1, 0, 2, 1024 }, { 3000, 0, 1, 0, 2, 0 }, { 3000, 2500, 1, 1, 2, 5000 }, { 3000, 2500, 2, 0, 2, 5000 }, { 3000, 2500, 2, 1, 2, 5000 },
				{ 1300, 2500, 1, 0, 2, 5000 }, { 1300, 2500, 2, 0, 2, 5000 } };   /* the playing buffer runs out in the last period: no MOREDATA */
			ms_config kc = { 1, 0, 0, 0 };
			void *km = malloc((size_t)ms_needed_size(&kc, 0));
			ms_system ks;
			ms_system_init(&ks, km, &kc);
			for (int i = 0; i < MS_CHANNELS; i++) ks.bus_vol[MS_PATH_DRY][0][i][i] = 1.0f;
			ms_stream *x = &ks.streams[ms_stream_open(&ks)];
			x->channels = 1; x->pitch = 48000; x->input_type = MS_IN_PCM16_BE; x->dry[0][0] = 1.0f; x->route_dry[0] = 1.0f; x->callback = cb;
			x->buf[0] = one; x->size[0] = 2u * (uint32_t)k[c].first; x->buf[1] = k[c].second ? two : 0; x->size[1] = 2u * (uint32_t)k[c].second;
			x->flags = k[c].closes ? MS_STREAM_AUTOCLOSE : 0;
			ms_stream_play(&ks, 0);
			ncb = 0;
			for (int t = 0; t <= k[c].period; t++) {
				CHECK("the stream plays up to its end", x->status & MS_ST_ON);
				ncb = 0; last_buf = one;
				if (t == 2 && k[c].stop == 1) x->stop_pending = 1;
				if (t == 2 && k[c].stop == 2) { x->env_on = 1; x->env_release_ms = 1; x->releasing = 1; x->release_value = 1.0f; }
				ms_mix_period(&ks, o, MS_PERIOD_FRAMES);
				ms_events_deliver(&ks);
			}
			const void *queued = k[c].size == 0 ? (const void *)0 : k[c].first == 512 ? one : two;
			CHECK("the end: one event, with the queued buffer and its size",
			      ncb == 1 && last_type == (k[c].closes ? MS_CB_CLOSESTREAM : MS_CB_FINISHSTREAM) && last_size == k[c].size && last_buf == queued);
			if (c == 10) CHECK("the last period goes on into the queued buffer", o[8 * 300] < 0.0f);
			CHECK("the end: off, or closed with AUTOCLOSE", x->status == (k[c].closes ? MS_ST_CLOSED : MS_ST_OFF));
			ms_mix_period(&ks, o, MS_PERIOD_FRAMES);
			CHECK("silent after the end", o[0] == 0.0f && o[8 * 300] == 0.0f && ms_events_deliver(&ks) == 0);
			if (c < 3) {
				CHECK("the end: the place is the beginning of the buffer again", x->offset == 0);
				ms_stream_play(&ks, 0); ms_mix_period(&ks, o, MS_PERIOD_FRAMES);
				CHECK("Play after the end starts the same buffer again", fabsf(o[0] * 32768.0f - 40.0f) < 0.01f);
				CHECK("with the same length", o[8 * 250] == 0.0f || c != 2);
			}
			free(km);
		}
		/* two buffers without any refill, with and without AUTOCLOSE: 1024 and 700 samples by turns */
		for (int closes = 0; closes < 2; closes++) {
			ms_config kc = { 1, 0, 0, 0 };
			void *km = malloc((size_t)ms_needed_size(&kc, 0));
			ms_system ks;
			ms_system_init(&ks, km, &kc);
			for (int i = 0; i < MS_CHANNELS; i++) ks.bus_vol[MS_PATH_DRY][0][i][i] = 1.0f;
			ms_stream *x = &ks.streams[ms_stream_open(&ks)];
			x->channels = 1; x->pitch = 48000; x->input_type = MS_IN_PCM16_BE; x->dry[0][0] = 1.0f; x->route_dry[0] = 1.0f; x->callback = cb;
			x->buf[0] = one; x->size[0] = 2048; x->buf[1] = two; x->size[1] = 1400; x->flags = closes;
			ms_stream_play(&ks, 0);
			int wrong = 0, events = 0;
			for (int t = 0; t < 20; t++) {
				ncb = 0; ms_mix_period(&ks, o, MS_PERIOD_FRAMES); ms_events_deliver(&ks); events += ncb;
				if (ncb) CHECK("each end: MOREDATA with the finished buffer", last_type == MS_CB_MOREDATA && (last_buf == one ? last_size == 2048 : last_buf == two && last_size == 1400));
				for (int i = 0; t && i < MS_PERIOD_FRAMES; i++) {
					const int at = (t * MS_PERIOD_FRAMES + i) % 1724, want = at < 1024 ? 1000 + at : -1000 - (at - 1024);
					wrong += fabsf(o[8 * i] * 32768.0f - (float)want) > 0.01f;
				}
			}
			CHECK("two buffers play by turns for as long as nothing else is set", wrong == 0 && events == 11 && x->status == MS_ST_ON);
			free(km);
		}
		/* buffers shorter than a period: 100 and 60 samples, many turns in one period */
		{
			ms_config kc = { 1, 0, 0, 0 };
			void *km = malloc((size_t)ms_needed_size(&kc, 0));
			ms_system ks;
			ms_system_init(&ks, km, &kc);
			for (int i = 0; i < MS_CHANNELS; i++) ks.bus_vol[MS_PATH_DRY][0][i][i] = 1.0f;
			ms_stream *x = &ks.streams[ms_stream_open(&ks)];
			x->channels = 1; x->pitch = 48000; x->input_type = MS_IN_PCM16_BE; x->dry[0][0] = 1.0f; x->route_dry[0] = 1.0f;
			x->buf[0] = one; x->size[0] = 200; x->buf[1] = two; x->size[1] = 120;
			ms_stream_play(&ks, 0);
			int wrong = 0;
			for (int t = 0; t < 3; t++) {
				ms_mix_period(&ks, o, MS_PERIOD_FRAMES); ms_events_deliver(&ks);
				for (int i = 0; t && i < MS_PERIOD_FRAMES; i++) {
					const int at = (t * MS_PERIOD_FRAMES + i) % 160, want = at < 100 ? 1000 + at : -1000 - (at - 100);
					wrong += fabsf(o[8 * i] * 32768.0f - (float)want) > 0.01f;
				}
				const int last = (t * MS_PERIOD_FRAMES + MS_PERIOD_FRAMES - 1) % 160, kept = last < 100 ? 1000 + last : -1000 - (last - 100);
				CHECK("the last frame read is kept for the interpolation", (int16_t)(uint16_t)(x->hist[0] << 8 | x->hist[1]) == kept);
			}
			CHECK("short buffers repeat inside a period", wrong == 0);
			x->size[0] = x->size[1] = 0; x->offset = 0;
			ms_mix_period(&ks, o, MS_PERIOD_FRAMES);
			CHECK("two empty buffers end the stream", x->status == MS_ST_OFF);
			free(km);
		}
		ncb = 0; last_type = 0; last_stream = 0; last_size = 0; last_buf = 0; last_user = 0;
	}

	/* bus routing (measured on the platform library, P2/P2b/P2c) */
	{
		ms_config rc = { 8, 2, 0, 0 };
		void *rm = malloc((size_t)ms_needed_size(&rc, 0));
		ms_system rs;
		ms_system_init(&rs, rm, &rc);
		int dn = -9, wn = -9; float dv = -9.0f, wv = -9.0f;
		ms_route_get(&rs, 0x80001, 0x80000, &dn, &wn, &dv, &wv);
		CHECK("default: a sub-bus feeds master dry and wet ON at 1.0", dn == 1 && wn == 1 && dv == 1.0f && wv == 1.0f);
		ms_route_get(&rs, 1, 2, &dn, &wn, &dv, &wv);
		CHECK("default: sub-bus to sub-bus is off at 0.0", dn == 0 && wn == 0 && dv == 0.0f && wv == 0.0f);
		CHECK("master as a source is circular", ms_route_set(&rs, 0, 1, 0, MS_ROUTE_ON, 0.5f, 0.25f) == MS_ROUTE_ERR_CIRCULAR);
		CHECK("a bus to itself is circular", ms_route_set(&rs, 1, 1, 0, MS_ROUTE_ON, 1.0f, 1.0f) == MS_ROUTE_ERR_CIRCULAR);
		CHECK("sub1 -> sub2 is accepted", ms_route_set(&rs, 0x80001, 0x80002, 0, MS_ROUTE_ON, 0.5f, 0.25f) == 0);
		ms_route_get(&rs, 1, 2, &dn, &wn, &dv, &wv);
		CHECK("the bus flag is optional and DRY sets only the dry route", dn == 1 && dv == 0.5f && wn == 0 && wv == 0.0f);
		CHECK("then sub2 -> sub1 closes a cycle: circular", ms_route_set(&rs, 2, 1, 0, MS_ROUTE_ON, 1.0f, 1.0f) == MS_ROUTE_ERR_CIRCULAR);
		ms_route_set(&rs, 1, 2, 0, MS_ROUTE_OFF, 0.9f, 0.9f);
		ms_route_get(&rs, 1, 2, &dn, &wn, &dv, &wv);
		CHECK("OFF stores the volume and turns the route off", dn == 0 && dv == 0.9f);
		ms_route_set(&rs, 1, 2, 0, MS_ROUTE_VOLUME_ONLY, 0.4f, 0.4f);
		ms_route_get(&rs, 1, 2, &dn, &wn, &dv, &wv);
		CHECK("VOLUME_ONLY stores the volume and keeps the status", dn == 0 && dv == 0.4f);
		ms_route_set(&rs, 1, 2, 2, MS_ROUTE_ALL_OFF, 0.0f, 0.0f);
		ms_route_get(&rs, 1, 2, &dn, &wn, &dv, &wv);
		CHECK("ALL_OFF keeps the volumes", dn == 0 && wn == 0 && dv == 0.4f);
		CHECK("a bus past the configured sub-buses is invalid", ms_route_get(&rs, 3, 0, &dn, &wn, &dv, &wv) == MS_ROUTE_ERR_INVAL);
		free(rm);
	}

	/* mixer: consumption per period by format (measured on the platform, P1/P1b) */
	{
		ms_config mc = { 48, 0, 0, 0 };
		void *mm = malloc((size_t)ms_needed_size(&mc, 0));
		static ms_system ms;
		ms_system_init(&ms, mm, &mc);
		master_unity(&ms);
		static uint8_t big[6][2][16384];
		static float outp[MS_PERIOD_FRAMES * MS_CHANNELS];
		const struct { int ch, pitch, type; uint32_t after1, after2; } fmt[3] = {
			{ 1, 48000, MS_IN_PCM16_BE, 1024, 2048 }, { 1, 48000, MS_IN_FLOAT32, 2048, 4096 },
			{ 2, 44100, MS_IN_PCM16_BE, 1880, 3760 } };
		int ids[3];
		for (int i = 0; i < 3; i++) {
			ids[i] = ms_stream_open(&ms);
			ms_stream *x = &ms.streams[ids[i]];
			x->buf[0] = big[i][0]; x->size[0] = 16384; x->buf[1] = big[i][1]; x->size[1] = 16384;
			x->channels = fmt[i].ch; x->pitch = fmt[i].pitch; x->input_type = fmt[i].type;
			ms_stream_play(&ms, ids[i]);
		}
		ms_mix_period(&ms, outp, MS_PERIOD_FRAMES);
		int ok1 = 1, ok2 = 1;
		for (int i = 0; i < 3; i++) ok1 &= ms.streams[ids[i]].offset == fmt[i].after1;
		ms_mix_period(&ms, outp, MS_PERIOD_FRAMES);
		for (int i = 0; i < 3; i++) ok2 &= ms.streams[ids[i]].offset == fmt[i].after2;
		CHECK("one period consumes 1024 / 2048 / 1880 bytes (mono16 48k, float 48k, stereo16 44.1k)", ok1);
		CHECK("two periods: 2048 / 4096 / 3760", ok2);
		/* 44.1k moves 470.4 input frames a period: two periods read 940 either way, but by the
		 * third the carried fraction adds a frame (1411.2 -> 1411; dropped, 3 x 470 = 1410) */
		ms_mix_period(&ms, outp, MS_PERIOD_FRAMES);
		CHECK("three periods: the 44.1k fraction is carried (1411 frames = 5644 bytes, not 1410)",
		      ms.streams[ids[0]].offset == 3072 && ms.streams[ids[2]].offset == 5644);
		ms.streams[ids[0]].paused = 1;
		ms_mix_period(&ms, outp, MS_PERIOD_FRAMES);
		CHECK("a paused stream's position holds", ms.streams[ids[0]].offset == 3072);
		ms.streams[ids[0]].paused = 0;

		/* render: a constant 0.5 input reaches only the speaker its matrix names */
		for (int i = 0; i < 3; i++) ms_stream_close(&ms, ids[i]);
		int t = ms_stream_open(&ms);
		ms_stream *x = &ms.streams[t];
		for (int k = 0; k < 16384; k += 2) { big[3][0][k] = 0x40; big[3][0][k + 1] = 0x00; }   /* 0x4000 = 0.5 */
		x->buf[0] = big[3][0]; x->size[0] = 16384; x->channels = 1; x->pitch = 48000; x->input_type = MS_IN_PCM16_BE;
		x->dry[0][1] = 0.5f;   /* channel 0 -> FR at half */
		to_master(x);
		ms_stream_play(&ms, t);
		x->fade_in = 0;
		ms_mix_period(&ms, outp, MS_PERIOD_FRAMES);
		CHECK("render: 0.5 input x 0.5 gain = 0.25 on FR, 0 on FL",
		      outp[1] == 0.25f && outp[0] == 0.0f && outp[(MS_PERIOD_FRAMES - 1) * MS_CHANNELS + 1] == 0.25f);
		ms_stream_close(&ms, t);

		/* batching: 40 streams of 8-channel float at 48 kHz need more than one 128 KiB batch */
		static uint8_t wide[2][65536];
		/* channel 0 of every frame = 0.25f (big-endian 0x3E800000), the other channels 0 */
		for (int b = 0; b < 2; b++)
			for (int k = 0; k < 65536; k += 32) { wide[b][k] = 0x3E; wide[b][k + 1] = 0x80; }
		int all = 1, n = 0, wid[40];
		for (int i = 0; i < 40; i++) {
			wid[i] = ms_stream_open(&ms);
			ms_stream *w = &ms.streams[wid[i]];
			w->buf[0] = wide[0]; w->size[0] = 65536; w->buf[1] = wide[1]; w->size[1] = 65536;
			w->channels = 8; w->pitch = 48000; w->input_type = MS_IN_FLOAT32;
			memset(w->dry, 0, sizeof w->dry);
			w->dry[0][0] = 1.0f;   /* channel 0 -> FL at unity */
			to_master(w);
			ms_stream_play(&ms, wid[i]);
			w->fade_in = 0;
		}
		ms_mix_period(&ms, outp, MS_PERIOD_FRAMES);
		for (int i = 0; i < 40; i++) { all &= ms.streams[wid[i]].offset == 512u * 32u; n++; }
		CHECK("every stream advances when the period needs several staging batches", all && n == 40);
		CHECK("later batches add to the period: 40 streams x 0.25 = 10.0 on FL, 0 on FR",
		      outp[0] == 10.0f && outp[1] == 0.0f && outp[(MS_PERIOD_FRAMES - 1) * MS_CHANNELS] == 10.0f);
		for (int i = 0; i < 40; i++) ms_stream_close(&ms, wid[i]);

		/* one batch that fills the staging area to its last byte: two 8-channel float streams and a mono
		 * 16-bit one, all at four times the output rate.  The last sample of the batch ends the area. */
		static uint8_t narrow[2][8192];
		for (int b = 0; b < 2; b++) for (int k = 0; k < 8192; k += 2) narrow[b][k] = 0x40;   /* 0.5 */
		int fid[3];
		for (int i = 0; i < 3; i++) {
			fid[i] = ms_stream_open(&ms);
			ms_stream *w = &ms.streams[fid[i]];
			if (i < 2) { w->buf[0] = wide[0]; w->size[0] = 65536; w->buf[1] = wide[1]; w->size[1] = 65536; w->channels = 8; w->input_type = MS_IN_FLOAT32; }
			else { w->buf[0] = narrow[0]; w->size[0] = 8192; w->buf[1] = narrow[1]; w->size[1] = 8192; w->channels = 1; w->input_type = MS_IN_PCM16_BE; }
			w->pitch = 4 * MS_OUTPUT_RATE;
			memset(w->dry, 0, sizeof w->dry);
			w->dry[0][i < 2 ? 0 : 1] = 1.0f;   /* the float streams to FL, the 16-bit one to FR */
			to_master(w);
			ms_stream_play(&ms, fid[i]);
			w->fade_in = 0;
		}
		static ms_voice full_v[8];
		static uint8_t full_s[MS_STAGE_BYTES];
		seen_batches = 0; seen_count = seen_staged = 0;
		ms_signal_period(&ms, MS_PERIOD_FRAMES, full_v, 8, full_s, sizeof full_s, seen_batch, 0);
		CHECK("three streams at 4x fill one batch's staging area exactly",
		      seen_batches == 1 && seen_count == 3 && seen_staged == MS_STAGE_BYTES);
		ms_mix_period(&ms, outp, MS_PERIOD_FRAMES);
		CHECK("a full staging area renders: 2 x 0.25 on FL, 0.5 on FR, to the last frame",
		      outp[0] == 0.5f && outp[1] == 0.5f && outp[(MS_PERIOD_FRAMES - 1) * MS_CHANNELS] == 0.5f &&
		      outp[(MS_PERIOD_FRAMES - 1) * MS_CHANNELS + 1] == 0.5f);
		free(mm);
	}

	/* dry bypass keeps transport; opening a stream again drops what its last life left pending;
	 * a failed batch stops the period */
	{
		ms_config mc = { 4, 0, 0, 0 };
		void *rm2 = malloc((size_t)ms_needed_size(&mc, 0));
		ms_system rs;
		ms_system_init(&rs, rm2, &mc);
		static uint8_t b0[1024], b1[1024], b2[1024];
		static float po[MS_PERIOD_FRAMES * MS_CHANNELS];
		for (int k = 0; k < 1024; k += 2) { b0[k] = 0x40; b0[k + 1] = 0; }   /* 0.5 */

		/* mono 16-bit at 48 kHz: one period reads exactly one 1024-byte buffer */
		int s = ms_stream_open(&rs);
		ms_stream *st = &rs.streams[s];
		st->buf[0] = b0; st->size[0] = 1024; st->buf[1] = b1; st->size[1] = 1024;
		st->channels = 1; st->pitch = 48000; st->input_type = MS_IN_PCM16_BE;
		memset(st->dry, 0, sizeof st->dry);
		st->dry[0][0] = 1.0f; st->bypass_dry = 1;
		st->callback = cb; st->user = 0;
		ms_stream_play(&rs, s);
		ncb = 0;
		ms_mix_period(&rs, po, MS_PERIOD_FRAMES);
		CHECK("dry bypass: the stream advances across the buffer end into its queued buffer",
		      st->buf[0] == b1 && st->offset == 0);
		CHECK("dry bypass: the stream reads ON once mixed (pending cleared)", ms_stream_status(&rs, s) == MS_ST_ON);
		CHECK("dry bypass: no dry output", po[0] == 0.0f && po[(MS_PERIOD_FRAMES - 1) * MS_CHANNELS] == 0.0f);
		CHECK("dry bypass: the finished buffer still raises MOREDATA",
		      ms_events_deliver(&rs) == 1 && ncb == 1 && last_type == MS_CB_MOREDATA && last_buf == b0);
		ms_stream_close(&rs, s);
		ms_events_deliver(&rs);

		/* AUTOCLOSE, then the slot is reused before the callback is delivered */
		int a = ms_stream_open(&rs);
		st = &rs.streams[a];
		st->buf[0] = b0; st->size[0] = 2; st->buf[1] = 0; st->size[1] = 0;
		st->channels = 1; st->pitch = 48000; st->input_type = MS_IN_PCM16_BE; st->flags = MS_STREAM_AUTOCLOSE;
		st->callback = cb_a; st->user = 0;
		ms_stream_play(&rs, a);
		ms_mix_period(&rs, po, MS_PERIOD_FRAMES);
		int b = ms_stream_open(&rs);
		const int marked = rs.needed[b];
		rs.streams[b].callback = cb_b; rs.streams[b].user = 0;
		na = nb = 0;
		ms_events_deliver(&rs);
		CHECK("slot reuse after AUTOCLOSE drops the pending CLOSESTREAM (measured)", b == a && na == 0 && nb == 0 && !marked);
		ms_stream_close(&rs, b);

		/* explicit close with a callback still pending, then reuse */
		int c = ms_stream_open(&rs);
		st = &rs.streams[c];
		st->buf[0] = b2; st->size[0] = 1024; st->buf[1] = b2; st->size[1] = 1024;
		st->channels = 1; st->pitch = 48000; st->input_type = MS_IN_PCM16_BE; st->flags = 0;
		st->callback = cb_a; st->user = 0;
		ms_stream_play(&rs, c);
		ms_mix_period(&rs, po, MS_PERIOD_FRAMES);   /* queues MOREDATA for b2 */
		ms_stream_close(&rs, c);
		int d = ms_stream_open(&rs);
		rs.streams[d].callback = cb_b; rs.streams[d].user = 0;
		na = nb = 0;
		ms_events_deliver(&rs);
		CHECK("slot reuse after an explicit close drops the pending MOREDATA (measured)", d == c && na == 0 && nb == 0);
		ms_stream_close(&rs, d);

		/* a failed batch stops the period: three streams, one voice per batch */
		static uint8_t fb[3][1024];
		int ids[3];
		for (int i = 0; i < 3; i++) {
			ids[i] = ms_stream_open(&rs);
			ms_stream *x = &rs.streams[ids[i]];
			x->buf[0] = fb[i]; x->size[0] = 1024; x->buf[1] = 0; x->size[1] = 0;
			x->channels = 1; x->pitch = 24000; x->input_type = MS_IN_PCM16_BE; x->flags = 0; x->callback = 0;
			x->dry[0][0] = 1.0f; to_master(x); rs.bus_vol[MS_PATH_DRY][0][0][0] = 1.0f;   /* a stream without volume takes no voice */
			ms_stream_play(&rs, ids[i]);
		}
		static ms_voice fv[1];
		static uint8_t fs[4096];
		calls = 0; fail_at = 2;
		const int r1 = ms_signal_period(&rs, MS_PERIOD_FRAMES, fv, 1, fs, sizeof fs, fake_batch, 0);
		CHECK("a failed batch returns -1 and plans no later batch", r1 == -1 && calls == 2);
		CHECK("the streams after the failed batch did not advance",
		      rs.streams[ids[0]].offset == 512 && rs.streams[ids[1]].offset == 512 && rs.streams[ids[2]].offset == 0);
		calls = 0; fail_at = 0;
		const int r2 = ms_signal_period(&rs, MS_PERIOD_FRAMES, fv, 1, fs, sizeof fs, fake_batch, 0);
		CHECK("without a failure every batch runs and the period completes", r2 == 0 && calls == 3);
		ms_events_deliver(&rs);

		/* pitch ceiling: 4 x 48000 advances four input frames per output frame; above it, none */
		const int p = ms_stream_open(&rs);
		ms_stream *px = &rs.streams[p];
		static uint8_t pb[65536];
		px->buf[0] = pb; px->size[0] = sizeof pb; px->buf[1] = 0; px->size[1] = 0;
		px->channels = 1; px->input_type = MS_IN_PCM16_BE; px->flags = 0; px->callback = 0;
		ms_stream_play(&rs, p);
		/* a staging area big enough for 8x, so only the ceiling can hold the stream */
		static ms_voice fv4[1];
		static uint8_t fs4[65536];
		px->pitch = 8 * MS_OUTPUT_RATE;
		calls = 0; fail_at = 0;
		ms_signal_period(&rs, MS_PERIOD_FRAMES, fv4, 1, fs4, sizeof fs4, fake_batch, 0);
		CHECK("above 4x the stream does not advance", px->offset == 0 && (px->status & MS_ST_ON));
		px->pitch = MS_MAX_PITCH;
		ms_signal_period(&rs, MS_PERIOD_FRAMES, fv4, 1, fs4, sizeof fs4, fake_batch, 0);
		CHECK("at 4x the stream advances four frames per output frame", px->offset == 4u * 2u * MS_PERIOD_FRAMES);
		free(rm2);
	}

	free(mem);
	printf("libmstream-core: %d passed / %d failed\n", pass, failn);
	return failn != 0;
}
