/* Host test of rendering with effects (ms_fx_plan.c, ms_fx_render.c): the effects are C functions,
 * main memory and local store are the same memory.  Expected values marked "measured" were
 * recorded from the platform library with effects that write down how they are called. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ms_adpcm.h"
#include "ms_fx_plan.h"
#include "ms_mix.h"

static int checks, failures;
#define CHECK(c) do { checks++; if (!(c)) { failures++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)
#define NEAR(a, b, t) do { const double x_ = (a), y_ = (b); checks++; if (!(fabs(x_ - y_) <= (t))) { failures++; printf("FAIL line %d: %s is %.6f, not %.6f\n", __LINE__, #a, x_, y_); } } while (0)

/* ---- the effects ---- */

enum { PASS_F, PASS_T, GAIN_F, GAIN_T, ONE_F, ONE_T, STEADY_F, STEADY_T, EFFECTS };
typedef struct { float gain; int from, when, single, keep; int pad[27]; int inits, calls; int state[8]; float in[16]; int call; } params;   /* the log starts at byte 128 */
_Static_assert(offsetof(params, inits) == 128 && sizeof(params) <= 248, "the log is in the half that is written back");

/* Every effect here writes over all of its work memory, as one made for the platform may: nothing the
 * renderer still needs can lie there.  As floats the bytes are NaN, so a block that was not saved is heard. */
_Static_assert(MS_FX_WORK_BYTES >= 49408, "a platform reverb's use of the work memory (measured)");
static void use(void *work) { CHECK(!((uintptr_t)work & 127)); memset(work, 0xFF, MS_FX_WORK_BYTES); }

static void init(char *p, void *work, ms_fx_info *i) { use(work); CHECK(i->call == 0); ((params *)(void *)p)->inits++; }
static void note(params *p, const float *in, const ms_fx_info *i)
{
	if (i->call <= 0 && p->calls == p->when) memcpy(p->in, in + p->from, sizeof p->in);
	p->call = i->call;
	if (p->calls < 8) p->state[p->calls] = i->state << 16 | (i->in_mask & 255) << 8 | (i->out_mask & 255);
	p->calls++;
}
static int pass(float *in, float *out, char *q, void *work, ms_fx_info *i)
{
	use(work); note((params *)(void *)q, in, i); memcpy(out, in, 1024 * sizeof(float)); return ((params *)(void *)q)->keep;
}
static int scale(float *in, float *out, char *q, void *work, ms_fx_info *i)
{
	params *p = (params *)(void *)q; use(work); note(p, in, i);
	for (int k = 0; k < 1024; k++) out[k] = in[k] * p->gain;
	return p->keep;
}
static int one(float *in, float *out, char *q, void *work, ms_fx_info *i)
{
	params *p = (params *)(void *)q; use(work); note(p, in, i);
	memset(out, 0, 1024 * sizeof(float)); out[p->single] = 1.0f; return 0;
}
/* What it makes does not depend on what it is given now, like an effect that waits. */
static int steady(float *in, float *out, char *q, void *work, ms_fx_info *i)
{
	params *p = (params *)(void *)q; use(work); note(p, in, i);
	for (int k = 0; k < 1024; k++) out[k] = p->gain;
	return 0;
}
void ms_fx_setup(int page, uint32_t entry, ms_fx_plug *plug)
{
	static int (*const f[4])(float *, float *, char *, void *, ms_fx_info *) = { pass, scale, one, steady };
	CHECK(page == 0 && entry < EFFECTS);
	plug->init = init; plug->apply = f[entry / 2]; plug->domain = (int)(entry & 1u);
}

/* ---- the worker's side ---- */

static uint32_t held[MS_DSP_MAX_PAGES];
void ms_fx_get(void *ls, uint64_t ea, uint32_t n) { CHECK(!((uintptr_t)ls & 15) && !(ea & 15) && !(n & 15) && n <= 32768 + 2048); memcpy(ls, (const void *)(uintptr_t)ea, n); }
void ms_fx_put(const void *ls, uint64_t ea, uint32_t n) { CHECK(!((uintptr_t)ls & 15) && !(ea & 15) && !(n & 15)); memcpy((void *)(uintptr_t)ea, ls, n); }
void ms_fx_put_params(const uint8_t *ls, uint64_t ea) { memcpy((void *)(uintptr_t)(ea + 128), ls + 128, 120); }
void ms_fx_pages(const ms_fx_job *job) { for (uint32_t i = 0; i < job->pages; i++) held[i] = job->page[i].used; }

static ms_system sys;
static void *mem;
static ms_voice voices[64];
static uint8_t staging[MS_STAGE_BYTES] __attribute__((aligned(128)));
static float out[512 * 8], plain[512 * 8];
static int refuse, batches, room, fresh;   /* fresh: the next batch is the first of a new worker */

void spoil_store(void);
static int changing;        /* what another thread changes while the first of several batches is with the SPU */
static void change_it(void)
{
	if (changing == 1) sys.bus_eq_wet[1] = 1;
	if (changing == 2) sys.bus_eq_wet[1] = 0;
	if (changing == 3) sys.bus_eq_bands[1] = 0;
	if (changing == 4) sys.time_buses = 0;
	if (changing == 5) sys.time_buses = 2;
	if (changing == 6) sys.paused = 1;
	if (changing == 7) sys.bus_wet_in_gain[1] = 0.3f;
	if (changing == 8) { ms_stream_keep(&sys.streams[0]); ms_stream_play(&sys, 0); }
}
static int change_now;
static ms_slot *set_again;   /* a cellMSCoreSetDSP that comes while the SPU works */
static int render_fx(void *ctx, uint32_t count, uint32_t staged, int batch, int final)
{
	(void)ctx; (void)staged; batches++;
	if (refuse && --refuse == 0) return -1;
	if (fresh && batch == MS_BATCH_FIRST) batch = MS_BATCH_RESTART;
	fresh = 0;
	const ms_fx_job *const j = ms_fx_current();
	const ms_fx_chain *const c = (const ms_fx_chain *)(uintptr_t)j->chains_ea;
	for (uint32_t i = 0; i < j->stream_chains; i++) CHECK(c[i].first_out + c[i].wet_outs <= MS_FX_MAX_OUTS - MS_MAX_FX_PATHS);   /* the rest is for the buses */
	const float *o = 0;
	spoil_store();
	sys.fx_alive = ms_fx_render(ms_fx_current(), voices, count, (uint64_t)(uintptr_t)staging, &o, batch, final);
	if (change_now) { CHECK(!final); change_now = 0; change_it(); }
	if (set_again) { set_again->flags |= MS_SLOT_START; set_again = 0; }
	CHECK(!o == !final); if (o) memcpy(out, o, sizeof out);
	return 0;
}
static int render_old(void *ctx, uint32_t count, uint32_t staged, int batch, int final)
{
	(void)ctx; (void)staged; (void)final;
	ms_render_period(voices, count, staging, plain, 512, batch);
	return 0;
}
static void period(void) { batches = 0; (void)ms_signal_period(&sys, 512, voices, room ? (uint32_t)room : sys.fx_ready ? MS_FX_MAX_VOICES : 64, staging, sizeof staging, sys.fx_ready ? render_fx : render_old, 0); }

static int events[8], event_count, last_type;
static void heard(int s, void *u, int type, void *b, int size) { (void)s; (void)u; (void)b; (void)size; last_type = type; if (event_count < 8) events[event_count] = type; event_count++; }

static void system_of(int streams, int subs, int fx)
{
	ms_config mc = { streams, subs, 1, 0 };
	free(mem); mem = malloc((size_t)ms_needed_size(&mc, 0)); fresh = 1;
	memset(mem, 0x3e, (size_t)ms_needed_size(&mc, 0));   /* as left by an earlier user of the memory */
	CHECK(ms_system_init(&sys, mem, &mc) == 0);
	for (int e = 0; e < EFFECTS; e++) sys.dsp.page[0].effects[e] = (ms_dsp_effect){ e, 128, (uint32_t)e, 0, 128 };
	sys.fx_ready = fx; sys.global_callback = heard; event_count = 0;
	for (int b = 0; b <= subs; b++) for (int c = 0; c < 8; c++) sys.bus_vol[MS_PATH_DRY][b][c][c] = 1.0f;
}
static params *put(ms_slot *slots, int n, int effect)
{
	slots[n].handle = effect; slots[n].flags = MS_SLOT_START;
	params *p = (params *)(void *)slots[n].param; memset(p, 0, sizeof *p); p->gain = 1.0f; return p;
}
static uint8_t in[1 << 18];
static void samples(int at, float v) { const int q = (int)(v * 32768.0f); in[2 * at] = (uint8_t)(q >> 8); in[2 * at + 1] = (uint8_t)q; }
static void fill(int click) { memset(in, 0, sizeof in); if (click >= 0) samples(click, 0.5f); else for (size_t i = 0; i < sizeof in / 2; i++) samples((int)i, 0.5f); }
static ms_stream *stream(int bus, int wet)
{
	const int s = ms_stream_open(&sys);
	ms_stream *x = &sys.streams[s];
	x->buf[0] = in; x->size[0] = sizeof in; x->channels = 1; x->pitch = 48000; x->input_type = MS_IN_PCM16_BE; x->subbus = bus;
	x->route_dry[bus] = x->route_wet[bus] = 1.0f;
	if (wet) x->wet[0][0] = 1.0f; else x->dry[0][0] = 1.0f;
	ms_stream_play(&sys, s);
	return x;
}

static unsigned seed;
static float rnd(void) { seed = seed * 1103515245u + 12345u; return (float)(seed >> 16 & 0x7fff) / 32768.0f; }
static int pick(int n) { return (int)(rnd() * (float)n); }

/* A random scene; `effects`: every choice of an effect is one that passes the sound on. */
static float bands[4][512];
static void scene(unsigned id, int fx, int effects, int equalisers)
{
	seed = id * 7919u + 1u;
	const int streams = 1 + pick(9), subs = pick(5);
	system_of(streams, subs, fx);
	sys.time_buses = (uint32_t)(pick(32) & 30);
	for (int k = 0; k < 4; k++) for (int i = 0; i < 512; i++) bands[k][i] = equalisers ? 0.2f + rnd() : 1.0f;
	for (int b = 0; b <= subs; b++) {
		for (int w = 0; w < 2; w++) for (int k = 0; k < 4; k++) sys.bus_vol[w][b][pick(8)][pick(8)] = rnd();
		sys.bus_wet_in_gain[b] = rnd();
		if (equalisers && pick(2)) { sys.bus_eq_bands[b] = bands[pick(4)]; sys.bus_eq_dry[b] = pick(2); sys.bus_eq_wet[b] = pick(2); }
		if (b > 1 && pick(2)) { const int d = pick(b); ms_route_set(&sys, b, d, 2, MS_ROUTE_ON, rnd(), rnd()); }
		const int s1 = pick(4), s2 = 4 + pick(4), use = pick(3), kind = pick(2);   /* drawn in every case: the scene must not depend on `effects` */
		if (effects && use) { put(ms_bus_slots(&sys, b), s1, (int)(sys.time_buses >> b & 1u)); if (use == 2) put(ms_bus_slots(&sys, b), s2, kind); }
	}
	for (int s = 0; s < streams; s++) {
		ms_stream *x = stream(pick(subs + 1), 1);
		x->channels = 1 + pick(8); x->pitch = 6000 + pick(150000); x->offset = (uint32_t)(pick(100) * 2 * x->channels);
		for (int w = 0; w < 2; w++) for (int k = 0; k < 3; k++) (w ? x->wet : x->dry)[pick(8)][pick(8)] = rnd();
		for (int b = 0; b <= subs; b++) if (pick(2) && (sys.time_buses >> b & 1u) == (sys.time_buses >> x->subbus & 1u)) { x->route_dry[b] = rnd(); x->route_wet[b] = rnd(); }
		for (int c = 0; c < 8; c++) x->wet_in_gains[c] = rnd();
		if (equalisers && pick(2)) { x->eq_bands = bands[pick(4)]; x->eq_dry = pick(2); x->eq_wet = pick(2); }
		const int use = pick(2), slot = pick(8), kind = pick(2);
		if (effects && use) put(ms_stream_slots(&sys, s), slot, kind);
	}
}
/* halfway, something changes */
static void change(int t)
{
	if (t == 3) { sys.bus_vol[0][0][0][0] = 0.3f; sys.streams[0].bypass_wet ^= 1; }
	if (t == 5) { sys.streams[0].paused = 1; sys.streams[0].fade_out = 1; }
	if (t == 7) { sys.streams[0].paused = 0; sys.streams[0].fade_in = 1; }
	if (t == 8) sys.streams[0].stop_pending = 1;
}
static void compare(const char *what, int effects, int equalisers, float tolerance)
{
	static float first[10][512 * 8];
	float worst = 0.0f, loud = 0.0f; int at = -1;
	for (int id = 0; id < 60; id++) {
		scene((unsigned)id, 0, 0, equalisers);
		for (int t = 0; t < 10; t++) { change(t); period(); memcpy(first[t], plain, sizeof plain); }
		scene((unsigned)id, 1, effects, equalisers);
		for (int t = 0; t < 10; t++) {
			change(t); period();
			for (int i = 0; i < 512 * 8; i++) { const float e = fabsf(out[i] - first[t][i]), a = fabsf(first[t][i]); if (a > loud) loud = a; if (e > worst) { worst = e; at = id; } }
		}
	}
	checks++;
	if (!(worst <= tolerance * loud) || loud < 0.5f) { failures++; printf("FAIL %s: largest difference %g in scene %d, loudest sample %g\n", what, (double)worst, at, (double)loud); }
}

static float block[1536];   /* what a first block gives: two periods of channel 0 */
static void two(void) { for (int t = 0; t < 2; t++) { period(); for (int i = 0; i < 512; i++) block[t * 512 + i] = out[8 * i]; } }

/* ---- VAG streams: the same scene with the sound as VAG blocks and as 16-bit PCM is the same, bit by bit ---- */

enum { STREAMS = 20, GROUPS = 240 };
static uint8_t vag[STREAMS][GROUPS * 32], pcm[STREAMS][GROUPS * 28 * 4];
static float heard_pcm[7][512 * 8];
static void vag_sound(int s, int channels, int groups)
{
	static struct { ms_adpcm r; uint8_t data[GROUPS * 32 + GROUPS * 28 * 4 + 16]; } one_record __attribute__((aligned(16)));
	uint8_t *const blocks = one_record.data;
	for (int i = 0; i < groups * channels * 16; i++) vag[s][i] = (uint8_t)(rnd() * 256.0f);
	for (int i = 0; i < groups * channels; i++) { vag[s][16 * i] = (uint8_t)(pick(5) << 4 | (3 + pick(5))); }
	memset(&one_record.r, 0, sizeof one_record.r); memcpy(blocks, vag[s], (size_t)(groups * channels * 16));
	for (int i = 0; i < groups * channels; i++) blocks[16 * i + 1] = 28;
	one_record.r.groups = one_record.r.keep = (uint32_t)groups; one_record.r.channels = (uint32_t)channels;
	ms_adpcm_decode(&one_record.r);
	memcpy(pcm[s], blocks + groups * channels * 16 + 2 * channels, (size_t)(groups * channels * 56));
}
static ms_stream *vag_stream(int as_vag, int s, int channels, uint32_t groups, int pitch)
{
	ms_stream *x = stream(1, 0);
	x->buf[0] = as_vag ? vag[s] : pcm[s]; x->size[0] = groups * (uint32_t)channels * (as_vag ? 16u : 56u);
	x->channels = channels; x->pitch = pitch; x->input_type = as_vag ? MS_IN_ADPCM : MS_IN_PCM16_BE; x->dry[0][0] = 0.0f;
	return x;
}
static void vag_scene(int as_vag, int time, int bus_effect, int equalisers)
{
	static const int pitches[5] = { 48000, 96000, 22050, 44100, 31000 };
	system_of(STREAMS, 1, 1); sys.time_buses = time ? 2 : 0;
	for (int c = 0; c < 8; c++) sys.bus_vol[1][1][c][c] = 0.5f;
	if (equalisers) { sys.bus_eq_bands[1] = bands[1]; sys.bus_eq_dry[1] = sys.bus_eq_wet[1] = 1; }
	for (int s = 0; s < STREAMS; s++) {
		const int ch = 1 + (s & 1);
		ms_stream *x = vag_stream(as_vag, s, ch, s == 7 ? 40 : GROUPS, pitches[s % 5]);
		for (int c = 0; c < ch; c++) { x->dry[c][s % 8] = 0.1f; x->wet[c][(s + 3) % 8] = 0.2f; x->wet_in_gains[c] = 0.7f; }
		if (equalisers && s % 3 == 0) { x->eq_bands = bands[0]; x->eq_dry = x->eq_wet = 1; }
		if (s % 2 == 1) put(ms_stream_slots(&sys, s), 0, time ? GAIN_T : GAIN_F)->gain = 0.5f;
		if (s == 5) { memset(x->dry, 0, sizeof x->dry); memset(x->wet, 0, sizeof x->wet); }   /* silent, its effect runs */
		if (s == 7) { x->flags = MS_STREAM_AUTOCLOSE; ((params *)(void *)ms_stream_slots(&sys, s)->param)->keep = 1; }
	}
	if (bus_effect) put(ms_bus_slots(&sys, 1), 2, time ? GAIN_T : GAIN_F)->gain = 0.5f;
}
static int same_log(const params *a, const params *b) { return a->calls == b->calls && !memcmp(a->state, b->state, sizeof a->state) && !memcmp(a->in, b->in, sizeof a->in); }
static void vag_streams(void)
{
	seed = 77; for (int k = 0; k < 4; k++) for (int i = 0; i < 512; i++) bands[k][i] = 0.2f + rnd();
	for (int s = 0; s < STREAMS; s++) vag_sound(s, 1 + (s & 1), GROUPS);
	for (int c = 0; c < 8; c++) {
		params log[2][2]; int same = 1, loud = 0;
		for (int as_vag = 0; as_vag < 2; as_vag++) {
			vag_scene(as_vag, c & 1, c >> 1 & 1, c >> 2);
			for (int t = 0; t < 7; t++) {
				if (t == 3 || t == 5) for (int s = 2; s < 5; s += 2) sys.streams[s].bypass_dry = sys.streams[s].bypass_wet = t == 3;   /* only decoded, beside others */
				period(); CHECK(batches > 1);
				if (!as_vag) memcpy(heard_pcm[t], out, sizeof out);
				else {
					/* a silent PCM stream takes no voice, a silent VAG stream does: the batches end at other streams then,
					 * and the last bit of a sum depends on the order */
					float most = 0.0f; for (int i = 0; i < 512 * 8; i++) most = fmaxf(most, fabsf(out[i] - heard_pcm[t][i]));
					if (most > (t >= 3 && t <= 5 ? 1e-6f : 0.0f)) { printf("VAG scene %d: period %d differs by %g\n", c, t, (double)most); same = 0; }
				}
				for (int i = 0; i < 512 * 8; i++) if (fabsf(out[i]) > 0.001f) loud = 1;
			}
			log[as_vag][0] = *(params *)(void *)ms_stream_slots(&sys, 5)->param; log[as_vag][1] = *(params *)(void *)ms_stream_slots(&sys, 7)->param;
		}
		CHECK(same && loud);
		CHECK(log[0][0].calls == 7 && same_log(&log[0][0], &log[1][0]));
		CHECK(log[0][1].state[6] >> 16 > 0 && same_log(&log[0][1], &log[1][1]));   /* the data ended, the effect goes on */
	}
	/* the largest record: twice the rate, two channels, and a buffer that gives two blocks for 30 samples */
	for (int k = 0; k < 2; k++) vag[0][16 * k] = 4;
	vag[0][32] = 4; vag[0][34] = 0x35; vag[0][35] = 0x77;
	{
		static struct { ms_adpcm r; uint8_t data[64 + 58 * 4 + 16]; } r __attribute__((aligned(16)));
		memset(&r, 0, sizeof r); memcpy(r.data, vag[0], 35); r.data[1] = 28; r.data[33] = 2; r.r.groups = r.r.keep = 2; r.r.channels = 2;
		ms_adpcm_decode(&r.r); memcpy(pcm[0], r.data + 64 + 4, 30 * 4);
	}
	int same = 1, loud = 0;
	for (int as_vag = 0; as_vag < 2; as_vag++) {
		system_of(2, 1, 1); ms_stream *x = vag_stream(as_vag, 0, 2, 1, 96000);
		x->buf[1] = x->buf[0]; x->size[0] = x->size[1] = as_vag ? 35 : 120;
		x->dry[0][0] = x->dry[1][1] = 1.0f; x->eq_bands = bands[0]; x->eq_dry = 1; put(ms_stream_slots(&sys, 0), 0, PASS_F);
		for (int t = 0; t < 4; t++) {
			period(); if (!as_vag) memcpy(heard_pcm[t], out, sizeof out); else if (memcmp(heard_pcm[t], out, sizeof out)) same = 0;
			for (int i = 0; i < 512 * 8; i++) if (fabsf(out[i]) > 0.001f) loud = 1;
		}
	}
	CHECK(same && loud);
}

int main(void)
{
	vag_streams();
	/* smooth sound: what effects on frequencies lose at 24 kHz is not in it */
	for (size_t i = 0; i < sizeof in / 2; i++) samples((int)i, (float)(0.25 * sin((double)i * 0.011) + 0.2 * sin((double)i * 0.0037 + 1.0)));
	compare("no effects, no equalisers", 0, 0, 1e-6f);
	compare("no effects, equalisers", 0, 1, 2e-6f);
	compare("effects that pass the sound on", 1, 0, 2e-4f);
	compare("the same with equalisers", 1, 1, 2e-4f);

	/* what an effect on frequencies reads and writes (measured) */
	ms_stream *x; params *p;
	fill(512); system_of(1, 1, 1); stream(0, 1); p = put(ms_stream_slots(&sys, 0), 2, PASS_F); two();
	for (int k = 0; k < 8; k++) { NEAR(p->in[2 * k], k & 1 ? -0.48 : 0.48, 1e-5); NEAR(p->in[2 * k + 1], 0.0, 1e-5); }
	NEAR(block[512], 0.5, 1e-3);
	fill(256); system_of(1, 1, 1); stream(0, 1); p = put(ms_stream_slots(&sys, 0), 0, PASS_F); two();
	{ static const float w[8] = { 0.25f, 0, 0, -0.25f, -0.25f, 0, 0, 0.25f }; for (int k = 0; k < 8; k++) NEAR(p->in[k], w[k], 1e-5); }
	fill(-1); system_of(1, 1, 1); x = stream(0, 1); x->wet_in_gains[0] = 0.5f; p = put(ms_stream_slots(&sys, 0), 0, PASS_F); two();
	NEAR(p->in[0], 128.0, 1e-3); NEAR(p->in[1], 0.0, 1e-3); NEAR(p->in[2], -58.88, 1e-3); NEAR(p->in[4], 0.0, 1e-3);
	{ static const float w[6] = { 0.01f, 0.01875f, 0.04368f, 0.08099f, 0.125f, 0.16901f }; for (int k = 0; k < 6; k++) NEAR(block[64 * k], w[k], 1e-5); }
	for (int n = 0; n < 4; n++) {
		static const float at0[4] = { 0.00098f, 0, 0.00195f, 0 }, at64[4] = { 0.00098f, 0, 0.0018f, -0.00075f }, at256[4] = { 0.00098f, 0, 0, -0.00195f }, at512[4] = { 0.00195f, 0, 0, 0 };
		system_of(1, 1, 1); stream(0, 1); p = put(ms_stream_slots(&sys, 0), 0, ONE_F); p->single = n; two();
		NEAR(block[0], at0[n], 6e-6); NEAR(block[64], at64[n], 6e-6); NEAR(block[256], at256[n], 6e-6); NEAR(block[512], at512[n], 6e-6);
	}
	/* on samples: no window before, the window after (measured) */
	fill(700); system_of(1, 1, 1); sys.time_buses = 2; stream(1, 1); p = put(ms_stream_slots(&sys, 0), 0, PASS_T); p->from = 690; two();
	for (int k = 0; k < 16; k++) NEAR(p->in[k], k == 10 ? 0.5 : 0.0, 1e-6);
	NEAR(block[700], 0.5, 1e-6);
	for (int n = 0; n < 2; n++) {
		system_of(1, 1, 1); sys.time_buses = 2; stream(1, 1); p = put(ms_stream_slots(&sys, 0), 0, ONE_T); p->single = 512 * n; two();
		NEAR(block[0], n ? 0.0 : 0.04, 1e-6); NEAR(block[512], n ? 0.96 : 0.04, 1e-6);
	}
	/* another envelope, a release, the bypass and the end: with an effect that passes the sound on, on frequencies and on samples, it
	 * crosses over as without one (measured there: libmstream-envelope-host.c) */
	for (int time = 0; time < 2; time++) {
		enum { TURNS = 12 }; static float bare[TURNS][512]; float most = 0, step = 0, last = 0; int bad = 0;
		for (int fx = 0; fx < 2; fx++) {
			fill(-1); system_of(1, 1, fx); sys.time_buses = time ? 2 : 0; x = stream(time, fx); if (fx) put(ms_stream_slots(&sys, 0), 0, time ? PASS_T : PASS_F);
			x->env_points = 2; x->env_y[0] = 0.9f; x->env_x[1] = 9600; x->env_y[1] = 0.6f; x->env_loop = MS_ENV_NO_LOOP; x->env_release_ms = 100; x->env_on = 1;
			for (int t = 0; t < TURNS; t++) {
				if (t == 3) { x->env_time = 0; x->env_y[0] = 0.3f; }
				if (t == 5) { x->releasing = 1; x->release_value = 1.0f; }
				if (t == 7) x->env_bypass = 1;
				if (t == 8) x->env_bypass = 0;
				if (t == 10) { x->env_time = 0; x->env_release_ms = 0; }
				period(); const float *const o = fx ? out : plain;
				for (int i = 0; i < 512; i++) {
					if (!fx) { bare[t][i] = o[8 * i]; if (t || i) step = fmaxf(step, fabsf(o[8 * i] - last)); last = o[8 * i]; }
					else if (fabsf(o[8 * i] - bare[t][i]) > most) { most = fabsf(o[8 * i] - bare[t][i]); bad = t; }
				}
			}
			CHECK(x->status == MS_ST_OFF);
		}
		if (most > 2e-4f) printf("%s: %f from the sound without the effect in period %d\n", time ? "samples" : "frequencies", (double)most, bad);
		CHECK(most <= 2e-4f); CHECK(step < 0.04f);
	}
	/* a bus: 8 calls, the masks, its wet input gain before the effect; samples go into a bus on frequencies with the window (measured) */
	for (int time = 0; time < 2; time++) {
		fill(-1); system_of(1, 1, 1); sys.time_buses = time ? 2 : 0; stream(1, 0);
		memset(sys.bus_vol[0][1], 0, sizeof sys.bus_vol[0][1]); for (int c = 0; c < 8; c++) sys.bus_vol[1][1][c][c] = 1.0f;
		sys.bus_wet_in_gain[1] = 0.5f; p = put(ms_bus_slots(&sys, 1), 0, GAIN_F + time); p->gain = 0.5f; two();
		CHECK(p->inits == 1 && p->calls == 16); NEAR(p->in[0], time ? 0.25 : 128.0, 1e-3); NEAR(block[600], 0.125, 1e-5);
		for (int n = 0; n < 8; n++) CHECK(p->state[n] == (1 << n) * 0x101);
	}
	fill(512); system_of(1, 2, 1); sys.time_buses = 2; stream(1, 0); ms_route_set(&sys, 1, 0, 2, MS_ROUTE_OFF, 0, 0); ms_route_set(&sys, 1, 2, 2, MS_ROUTE_ON, 1, 1);
	p = put(ms_bus_slots(&sys, 2), 0, PASS_F); two(); NEAR(p->in[0], 0.48, 1e-5); NEAR(p->in[2], -0.48, 1e-5);
	{	/* the calls of a slot work in place, in order (measured) */
		static const struct { char in[2], out[2]; float want[3]; int calls; } k[4] = {
			{ { 1, 1 }, { 1, 2 }, { 0.25f, 0.125f, 0 }, 4 }, { { 1, 1 }, { 1, 1 }, { 0.125f, 0, 0 }, 4 }, { { 1, 2 }, { 2, 4 }, { 0.5f, 0.25f, 0.125f }, 4 }, { { 1, 0 }, { 0, 0 }, { 0.5f, 0, 0 }, 2 } };
		for (int c = 0; c < 8; c++) {
			fill(-1); system_of(1, 1, 1); sys.time_buses = c & 1 ? 2 : 0; stream(1, 0);
			memset(sys.bus_vol[0][1], 0, sizeof sys.bus_vol[0][1]); for (int n = 0; n < 8; n++) sys.bus_vol[1][1][n][n] = 1.0f;
			p = put(ms_bus_slots(&sys, 1), 3, GAIN_F + (c & 1)); p->gain = 0.5f;
			char (*m)[8] = sys.masks[1 * 8 + 3]; memset(m, 0, 16); memcpy(m[0], k[c / 2].in, 2); memcpy(m[1], k[c / 2].out, 2);
			two(); for (int n = 0; n < 3; n++) NEAR(out[n], k[c / 2].want[n], 1e-5); CHECK(p->calls == k[c / 2].calls && p->call == (c / 2 < 3));   /* the number of the call */
		}
	}
	/* the equaliser acts before the effects, of a stream and of a bus; not on samples (measured) */
	static float half[512]; for (int i = 0; i < 512; i++) half[i] = 0.5f;
	for (int c = 0; c < 4; c++) {
		const int time = c >> 1, bus = c & 1;
		fill(-1); system_of(1, 1, 1); sys.time_buses = time ? 2 : 0; x = stream(1, !bus);
		if (bus) { memset(sys.bus_vol[0][1], 0, sizeof sys.bus_vol[0][1]); sys.bus_vol[1][1][0][0] = 1.0f; sys.bus_eq_bands[1] = half; sys.bus_eq_wet[1] = 1; }
		else { x->eq_bands = half; x->eq_wet = 1; }
		p = put(bus ? ms_bus_slots(&sys, 1) : ms_stream_slots(&sys, 0), 0, time ? PASS_T : PASS_F); two();
		NEAR(p->in[0], time ? 0.5 : 128.0, 1e-3); NEAR(block[600], time ? 0.5 : 0.25, 1e-5);
	}
	/* a bus's equaliser after the effects of a stream */
	fill(-1); system_of(1, 1, 1); stream(1, 1); sys.bus_eq_bands[1] = half; sys.bus_eq_dry[1] = 1; p = put(ms_stream_slots(&sys, 0), 0, PASS_F); two();
	NEAR(p->in[0], 256.0, 1e-3); NEAR(block[600], 0.25, 1e-5);

	/* slots run in order, a bypassed one waits with its init (measured) */
	system_of(1, 1, 1); stream(0, 1); p = put(ms_stream_slots(&sys, 0), 1, GAIN_F); p->gain = 0.5f; params *q = put(ms_stream_slots(&sys, 0), 5, GAIN_F); q->gain = 0.25f;
	sys.slots[1].flags |= MS_SLOT_BYPASS; two(); CHECK(p->inits == 0 && p->calls == 0 && q->inits == 1 && q->calls == 2); NEAR(block[600], 0.125, 1e-5); NEAR(q->in[0], 256.0, 1e-3);
	sys.slots[1].flags &= ~MS_SLOT_BYPASS; q->when = 2; two(); CHECK(p->inits == 1 && p->calls == 2 && q->inits == 1); NEAR(q->in[0], 128.0, 1e-3); NEAR(block[600], 0.0625, 1e-5);
	sys.slots[1].flags |= MS_SLOT_START; two(); CHECK(p->inits == 2);
	system_of(1, 1, 1); stream(0, 1); p = put(ms_stream_slots(&sys, 0), 0, GAIN_F); set_again = ms_stream_slots(&sys, 0); period(); CHECK(p->inits == 1); period(); CHECK(p->inits == 2); period(); CHECK(p->inits == 2);
	/* the wrong kind for its bus is started once and never applied; a handle without an effect does nothing (measured) */
	system_of(1, 1, 1); stream(0, 1); p = put(ms_stream_slots(&sys, 0), 0, GAIN_T); p->gain = 0.0f; sys.slots[1].handle = 77; two(); two();
	CHECK(p->inits == 1 && p->calls == 0); NEAR(block[600], 0.5, 1e-5);
	/* they run whatever the volumes are, once more after STOP, not before play and not in a pause (measured) */
	system_of(1, 1, 1); x = stream(0, 1); p = put(ms_stream_slots(&sys, 0), 0, PASS_F); x->status = MS_ST_OFF; period(); CHECK(p->inits == 0);
	ms_stream_play(&sys, 0); period(); CHECK(p->calls == 1); x->wet[0][0] = 0; period(); CHECK(p->calls == 2); x->route_wet[0] = 0; period(); CHECK(p->calls == 3);
	x->bypass_wet = 1; period(); CHECK(p->calls == 4); x->paused = x->fade_out = 1; period(); period(); CHECK(p->calls == 4); x->paused = 0; x->fade_in = 1; period(); CHECK(p->calls == 5);
	p->when = 5; x->stop_pending = 1; period(); CHECK(p->calls == 6 && p->in[0] == 0.0f); period(); CHECK(p->calls == 6);   /* measured: silence in the last period */
	/* measured: after STOP they get silence once more, and what they make is heard like in every period: one that hands its input on fades
	 * out in that period, one that waits sounds in full and fades out in the next.  The callback and OFF come in the period of the STOP. */
	for (int waits = 0; waits < 2; waits++) {
		fill(-1); system_of(1, 1, 1); sys.time_buses = 2; x = stream(1, 1); p = put(ms_stream_slots(&sys, 0), 0, waits ? STEADY_T : PASS_T); p->gain = 0.5f; two(); NEAR(out[0], 0.5, 1e-5);
		event_count = 0; p->when = 2; x->stop_pending = 1; period(); ms_events_deliver(&sys);
		CHECK(event_count == 1 && events[0] == MS_CB_FINISHSTREAM && x->status == MS_ST_OFF && p->calls == 3 && p->in[0] == 0.0f);
		static const int at[4] = { 0, 127, 256, 511 }; static const float falls[4] = { 0.96f, 0.8273f, 0.5f, 0.04f };
		for (int i = 0; i < 4; i++) NEAR(out[at[i] * 8], waits ? 0.5 : 0.5 * (double)falls[i], 1e-4);
		period(); for (int i = 0; i < 4; i++) NEAR(out[at[i] * 8], waits ? 0.5 * (double)falls[i] : 0.0, 1e-4);
		period(); NEAR(out[0], 0.0, 1e-6); CHECK(p->calls == 3);
	}
	/* one that is muted by its bank stays silent then as well */
	system_of(1, 1, 1); sys.time_buses = 2; x = stream(1, 1); p = put(ms_stream_slots(&sys, 0), 0, STEADY_T); x->prio_bank = 1; x->prio_level = 1; sys.bank_limit[1] = 0; two(); CHECK(x->status & MS_ST_PRIO_MUTE); NEAR(out[0], 0.0, 1e-6); x->stop_pending = 1; period(); NEAR(out[511 * 8], 0.0, 1e-6);
	system_of(1, 1, 1); p = put(ms_bus_slots(&sys, 1), 0, PASS_F); memset(sys.bus_vol, 0, sizeof sys.bus_vol); period(); CHECK(p->inits == 1 && p->calls == 8);
	sys.paused = 1; period(); CHECK(p->calls == 8);

	/* the end of an AUTOCLOSE stream (measured): state 1 in the block that runs out, FINISHEDDRY once, CLOSESTREAM when the effect returns 0 */
	for (int keep = 0; keep < 2; keep++) {
		fill(-1); system_of(1, 1, 1); x = stream(0, 1); x->flags = MS_STREAM_AUTOCLOSE; x->size[0] = 3 * 1024; p = put(ms_stream_slots(&sys, 0), 0, PASS_F); p->keep = keep;
		for (int t = 0; t < 3; t++) { CHECK(event_count == 0 && (x->status & MS_ST_ON)); period(); ms_events_deliver(&sys); }
		CHECK(p->state[0] == 0 && p->state[1] == 0 && p->state[2] == 1 << 16 && event_count == 1);
		if (!keep) { CHECK(events[0] == MS_CB_CLOSESTREAM && x->status == MS_ST_CLOSED); period(); NEAR(out[0], 0.0, 1e-3); period(); NEAR(out[0], 0.0, 1e-6); CHECK(p->calls == 3); continue; }
		CHECK(events[0] == MS_CB_FINISHEDDRY && (x->status & MS_ST_ON)); period(); period(); ms_events_deliver(&sys);
		CHECK(event_count == 1 && p->state[3] == 2 << 16 && p->state[4] == 3 << 16); p->keep = 0; period(); ms_events_deliver(&sys);
		CHECK(event_count == 2 && events[1] == MS_CB_CLOSESTREAM && x->status == MS_ST_CLOSED && p->calls == 6);
	}
	/* a VAG stream goes on 8 samples inside a block of a new buffer that is over: that is the block with the last of the data */
	system_of(1, 1, 1); x = stream(0, 1); x->flags = MS_STREAM_AUTOCLOSE; x->input_type = MS_IN_ADPCM; x->size[0] = 4096; ms_adpcm_reset(x); p = put(ms_stream_slots(&sys, 0), 0, PASS_F); p->keep = 1; period();
	CHECK(x->offset == 288 && x->adpcm_at == 8 && p->state[0] == 0); x->size[0] = 16; x->offset = 16; period(); CHECK(p->state[1] == 1 << 16);   /* as SetFirstRead leaves it */
	/* its slot is emptied while the effect still goes on: the stream closes */
	/* measured: a stop while its effects go on after the data closes it, once */
	system_of(1, 1, 1); x = stream(0, 1); x->flags = MS_STREAM_AUTOCLOSE; x->size[0] = 1024; p = put(ms_stream_slots(&sys, 0), 0, PASS_F); p->keep = 1; period(); period(); ms_events_deliver(&sys);
	event_count = 0; x->stop_pending = 1; period(); ms_events_deliver(&sys); CHECK(event_count == 1 && events[0] == MS_CB_CLOSESTREAM && x->status == MS_ST_CLOSED);
	period(); ms_events_deliver(&sys); CHECK(event_count == 1);
	/* two buffers take turns: the data never ends, also with AUTOCLOSE */
	system_of(1, 1, 1); x = stream(0, 1); x->flags = MS_STREAM_AUTOCLOSE; x->size[0] = x->size[1] = 1024; x->buf[1] = x->buf[0]; p = put(ms_stream_slots(&sys, 0), 0, PASS_F);
	for (int t = 0; t < 6; t++) period();
	CHECK(p->calls == 6 && p->state[5] == 0 && (x->status & MS_ST_ON) && !x->fx_tail);
	system_of(1, 1, 1); x = stream(0, 1); x->flags = MS_STREAM_AUTOCLOSE; x->size[0] = 1024; p = put(ms_stream_slots(&sys, 0), 0, PASS_F); p->keep = 1; period(); CHECK(x->status & MS_ST_ON);
	sys.slots[0].handle = MS_DSP_OFF; period(); CHECK(x->status == MS_ST_CLOSED);

	/* more streams than a batch holds, each with an effect, and a bus effect in the last batch */
	fill(-1); system_of(40, 1, 1); for (int s = 0; s < 40; s++) { x = stream(1, 1); x->wet[0][0] = 0.01f; put(ms_stream_slots(&sys, s), 0, PASS_F); }
	p = put(ms_bus_slots(&sys, 1), 0, PASS_F); sys.bus_vol[1][1][0][0] = 1.0f; two(); CHECK(p->calls == 16); NEAR(block[600], 0.4, 1e-4);
	for (int s = 0; s < 40; s++) CHECK(((params *)(void *)ms_stream_slots(&sys, s)->param)->calls == 2 && !(ms_stream_slots(&sys, s)->flags & MS_SLOT_START));
	/* from a bus on frequencies into one on samples: the window is undone, the second effect gets plain samples (measured) */
	for (int c = 0; c < 12; c++) {   /* who has an effect: bit 0 the stream, bit 1 the first bus; an equaliser of the first bus; its wet way */
		const int own = c & 1, first = c >> 1 & 1, eq = c >= 4, wet = c >= 8;
		if (wet && !first) continue;
		fill(-1); system_of(1, 2, 1); sys.time_buses = 4; stream(1, own);
		ms_route_set(&sys, 1, 0, 2, MS_ROUTE_OFF, 0, 0); ms_route_set(&sys, 1, 2, 2, MS_ROUTE_ON, 1, 1);
		if (own) put(ms_stream_slots(&sys, 0), 0, PASS_F);
		if (first) put(ms_bus_slots(&sys, 1), 0, PASS_F);
		if (wet) { memcpy(sys.bus_vol[1][1], sys.bus_vol[0][1], sizeof sys.bus_vol[0][1]); memset(sys.bus_vol[0][1], 0, sizeof sys.bus_vol[0][1]); }
		if (eq) { sys.bus_eq_bands[1] = half; sys.bus_eq_dry[1] = sys.bus_eq_wet[1] = 1; }
		p = put(ms_bus_slots(&sys, 2), 0, PASS_T); const float want = eq ? 0.25f : 0.5f;
		memcpy(sys.bus_vol[1][2], sys.bus_vol[0][2], sizeof sys.bus_vol[0][2]); memset(sys.bus_vol[0][2], 0, sizeof sys.bus_vol[0][2]);
		p->from = c & 2 ? 0 : 1008; p->when = 8; two();
		for (int k = 0; k < 16; k++) NEAR(p->in[k], want, 2e-5);
		for (int k = 512; k < 1024; k += 32) NEAR(block[k], want, 2e-5);
	}
	/* a wet input gain of 0 silences what goes into a bus's effects, not what they make (measured) */
	system_of(1, 1, 1); sys.time_buses = 2; sys.bus_vol[1][1][0][0] = 1.0f; sys.bus_wet_in_gain[1] = 0.0f; p = put(ms_bus_slots(&sys, 1), 0, ONE_T); p->single = 512; two();
	CHECK(p->calls == 16); NEAR(block[512], 0.96, 1e-5);
	/* buffers far shorter than a period, 33 streams, nobody collects MOREDATA: the end of a stream still arrives */
	fill(-1); system_of(33, 1, 1); for (int s = 0; s < 32; s++) { x = stream(0, 0); x->buf[1] = in + 1024; x->size[0] = x->size[1] = 256; }
	x = stream(0, 1); x->size[0] = 1024; x->flags = MS_STREAM_AUTOCLOSE; p = put(ms_stream_slots(&sys, 32), 0, PASS_F); p->keep = 1;
	period(); period(); CHECK(sys.needed[32] && sys.needed[0]); event_count = 0; CHECK(ms_events_deliver(&sys) == 33);
	p->keep = 0; period(); last_type = 0; CHECK(ms_events_deliver(&sys) == 33 && last_type == MS_CB_CLOSESTREAM && x->status == MS_ST_CLOSED);
	/* between two batches the wet equaliser of a bus is switched on or off or taken away, the bus changes its kind or its input gain, or the system is paused: all
	 * of that is for the next period, as with the same change after this one */
	for (int effect = 0; effect < 3; effect++) for (int c = 1; c <= 7; c++) {   /* effects in the streams, in the bus too, in the bus alone */
		static float kept_out[4][512 * 8];
		for (int after = 0; after < 2; after++) {
			fill(-1); system_of(20, 1, 1); if (c == 4) sys.time_buses = 2;
			for (int s = 0; s < 20; s++) { x = stream(1, 1); if (effect < 2) put(ms_stream_slots(&sys, s), 0, c == 4 ? PASS_T : PASS_F); for (int k = 0; k < 8; k++) x->wet[0][k] *= 0.05f; }
			if (effect) put(ms_bus_slots(&sys, 1), 0, c == 4 ? PASS_T : PASS_F);
			memcpy(sys.bus_vol[1][1], sys.bus_vol[0][1], sizeof sys.bus_vol[0][1]);
			sys.bus_eq_bands[1] = half; sys.bus_eq_wet[1] = c != 1;
			period(); period(); changing = c; change_now = !after; period(); if (after) change_it();
			if (after) CHECK(!memcmp(kept_out[0], out, sizeof out)); else memcpy(kept_out[0], out, sizeof out);
			float top = 0; for (int i = 0; i < 512 * 8; i++) top = fmaxf(top, fabsf(out[i])); CHECK(top > 0.05f);
			if (c == 4 || c == 5) continue;   /* the effects are of the other kind now and stop */
			for (int t = 1; t < 4; t++) { period(); if (after) CHECK(!memcmp(kept_out[t], out, sizeof out)); else memcpy(kept_out[t], out, sizeof out); }
			if (after && (c < 7 || effect)) CHECK(memcmp(kept_out[0], out, sizeof out) != 0);   /* it does change something */
		}
	}
	/* a Stop is pending, and Play comes when the falling sound is with the worker and the effect is not yet: Play takes the
	 * Stop back, so the stream does not end and nobody is told that it has */
	for (int after = 0; after < 2; after++) {
		static float kept_out[3][512 * 8];
		fill(-1); for (int i = 0; i < 4096; i++) samples(i, (float)i / 8192.0f);
		system_of(2, 1, 1); x = stream(0, 1); x->dry[0][0] = 1.0f; p = put(ms_stream_slots(&sys, 0), 0, PASS_F); room = 1; period(); period();
		x->stop_pending = 1; event_count = 0; changing = 8; change_now = !after; period(); CHECK(batches == 2); if (after) change_it();
		ms_events_deliver(&sys); CHECK(event_count == after && (x->status & MS_ST_ON) && !x->stop_pending && x->offset == 0);
		for (int t = 0; t < 3; t++) { period(); if (after) CHECK(!memcmp(kept_out[t], out, sizeof out)); else memcpy(kept_out[t], out, sizeof out); }
		ms_events_deliver(&sys); CHECK(event_count == after); room = 0;
	}
	/* the second batch fails: the streams of the first are done, the others go on where they were */
	for (int keep = 0; keep < 2; keep++) for (int bad = 1; bad < 3; bad++) {
		fill(-1); system_of(17, 1, 1);
		for (int s = 0; s < 17; s++) { x = stream(0, 1); if (s == 0 || s == 16) { x->flags = MS_STREAM_AUTOCLOSE; x->size[0] = 1024; } put(ms_stream_slots(&sys, s), 0, PASS_F)->keep = keep; }
		p = (params *)(void *)ms_stream_slots(&sys, 0)->param; params *const l = (params *)(void *)ms_stream_slots(&sys, 16)->param;
		refuse = bad; period(); ms_events_deliver(&sys);
		CHECK(p->calls == (bad == 2) && l->calls == 0 && event_count == (bad == 2));
		if (bad == 2) CHECK(p->state[0] == 1 << 16 && events[0] == (keep ? MS_CB_FINISHEDDRY : MS_CB_CLOSESTREAM) && (sys.streams[0].status == MS_ST_CLOSED) == !keep);
		else CHECK(sys.streams[0].status & MS_ST_ON);
		CHECK(sys.streams[16].status & MS_ST_ON);
		period(); ms_events_deliver(&sys);
		CHECK(l->calls == 1 && l->state[0] == 1 << 16 && event_count == 2);
		if (bad == 1) CHECK(p->calls == 1 && p->state[0] == 1 << 16);
		else CHECK(p->calls == 1 + keep && (!keep || p->state[1] == 2 << 16));
		CHECK((sys.streams[16].status == MS_ST_CLOSED) == !keep);
	}
	/* one stream in several batches, the second fails: its effect has not run, the next period starts over */
	for (int c = 0; c < 4; c++) {
		const int buses = c & 1 ? 31 : 5, wide = c >> 1;
		fill(-1); system_of(1, buses, 1); x = stream(0, 1); x->dry[0][0] = 1.0f; x->flags = MS_STREAM_AUTOCLOSE; x->size[0] = 1024; room = buses == 31 ? 0 : 3;
		p = put(ms_stream_slots(&sys, 0), 0, PASS_F); p->keep = 1; for (int b = 0; b <= buses; b++) { x->route_dry[b] = 1.0f; put(ms_bus_slots(&sys, b), 0, PASS_F); }
		refuse = wide ? 1 : 2; period(); ms_events_deliver(&sys); CHECK(p->calls == 0 && event_count == 0 && x->offset == 0 && !x->fx_tail);
		period(); ms_events_deliver(&sys); CHECK(batches > 2 && p->calls == 1 && p->state[0] == 1 << 16 && event_count == 1 && events[0] == MS_CB_FINISHEDDRY);
		p->keep = 0; period(); ms_events_deliver(&sys); CHECK(p->calls == 2 && p->state[1] == 2 << 16 && event_count == 2 && x->status == MS_ST_CLOSED); room = 0;
	}
	/* many streams with effects, each with many ways out: no batch has more than its table holds */
	fill(-1); system_of(5, 31, 1); for (int b = 1; b <= 31; b++) put(ms_bus_slots(&sys, b), 0, PASS_F);
	for (int s = 0; s < 5; s++) { x = stream(0, 1); for (int b = 1; b <= 31; b++) x->route_wet[b] = 1.0f; p = put(ms_stream_slots(&sys, s), 0, PASS_F); }
	period(); CHECK(batches == 2 && p->calls == 1 && p->call == -1);   /* -1: an effect of a stream */
	/* two voices are enough for a stream that changes and has an effect */
	fill(-1); system_of(1, 1, 1); x = stream(0, 1); x->dry[0][0] = 1.0f; p = put(ms_stream_slots(&sys, 0), 0, PASS_F); x->wet[0][0] = 0; room = 2; period(); period(); x->dry[0][0] = 0.5f; period(); room = 0;
	CHECK(p->calls == 3); NEAR(out[0], 0.49, 1e-5);
	/* a batch that fails keeps nothing, and its init is called again */
	system_of(1, 1, 1); stream(0, 1); p = put(ms_stream_slots(&sys, 0), 0, PASS_F); refuse = 1; period(); CHECK(p->inits == 0); period(); CHECK(p->inits == 1); NEAR(out[0], 0.02, 1e-5);
	sys.streams[0].stop_pending = 1; refuse = 1; period(); period(); NEAR(out[0], 0.0, 1e-6); period(); NEAR(out[0], 0.0, 1e-6);

	printf("libmstream-fx: %d checks, %d failures\n", checks, failures);
	return failures != 0;
}
