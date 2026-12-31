/* Play and SetFirstRead on a stream that is playing, in libmstream (host).  The rules are measured on the platform's
 * library (48000 Hz):
 *  - Play starts the playing buffer again; the sound that was playing crosses over into the new one in that period
 *  - SetFirstRead puts the new buffer in the place of the playing one and goes on at the same byte
 *  - a buffer that ends before that byte is over at once: MOREDATA for it, and the queued buffer from its beginning;
 *    without a queued one the old sound fades out and the stream ends
 *  - CELL_MS_ADPCM: the same in whole blocks.  The place inside the block stays, and the history is the one that was
 *    there at the beginning of the block that played.
 * The old buffer belongs to the application again when the call returns.
 * Prints one line per check and exits 1 when one fails. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <cell/cell_audio_out.h>
#include <cell/mstream.h>
#include "ms_api.h"
#include "ms_mix.h"
#include "ms_job.h"
#include "ms_adpcm.h"
#include "ms_lock.h"
#include "ms_fx_plan.h"
#include "worker.h"

int cellAudioOutGetState(uint32_t a, uint32_t b, CellAudioOutState *c) { (void)a; (void)b; (void)c; return -1; }

static int failures;
static void check(int good, const char *what) { printf("  %s %s\n", good ? "PASS" : "FAIL", what); failures += !good; }

enum { FRAMES = MS_PERIOD_FRAMES, UNIT = 28, LONG = 73 * UNIT, SHORT = 21 * UNIT, OTHER = 53 * UNIT, TOTAL = 12 * FRAMES };
static ms_system *const sys = &ms_sys;
static void *memory;
static enum { RENDERER, WORKER, EFFECTS_WORKER } who;
static ms_voice voices[MS_JOB_MAX_VOICES] __attribute__((aligned(128)));
static uint8_t staging[MS_STAGE_BYTES] __attribute__((aligned(128)));
static float period[FRAMES * MS_CHANNELS] __attribute__((aligned(128)));
static void (*during)(void);
static int batches, fail_at;

static int batch(void *ctx, uint32_t count, uint32_t staged, int which, int final)
{
	(void)ctx;
	batches++;
	if (during) { during(); during = 0; }
	if (fail_at && batches == fail_at) return -1;
	if (who == RENDERER) { ms_adpcm_batch(voices, count, staging); ms_render_period(voices, count, staging, period, FRAMES, which); return 0; }
	static ms_job job __attribute__((aligned(128)));
	static ms_done done __attribute__((aligned(128)));
	memset(&job, 0, sizeof job); done.seq = 0;
	job.voices_ea = (uint64_t)(uintptr_t)voices; job.staging_ea = (uint64_t)(uintptr_t)staging; job.period_ea = (uint64_t)(uintptr_t)period;
	job.done_ea = (uint64_t)(uintptr_t)&done; job.fx_ea = (uint64_t)(uintptr_t)ms_fx_current(); job.count = count; job.staging_bytes = staged;
	job.frames = FRAMES; job.batch = (uint32_t)which; job.final = (uint32_t)final; job.seq = 7; job.cmd = MS_JOB_CMD_RUN;
	const char *const wrong = worker_run(&job, who == EFFECTS_WORKER);
	if (wrong) { printf("    worker: %s\n", wrong); failures++; }
	sys->fx_alive = done.alive;
	return 0;
}
static void mix(void)
{
	ms_signal_period(sys, FRAMES, voices, who == EFFECTS_WORKER ? MS_FX_MAX_VOICES : MS_JOB_MAX_VOICES, staging, MS_STAGE_BYTES, batch, 0);
	cellMSSystemGenerateCallbacks();
}
static void setup(int streams)
{
	const ms_config c = { streams, 3, who == EFFECTS_WORKER, 0 };
	free(memory); memory = malloc((size_t)ms_needed_size(&c, 0));
	if (!memory || ms_system_init(sys, memory, &c) != 0) { printf("setup\n"); exit(2); }
	ms_sys_live = 1; sys->fx_ready = who == EFFECTS_WORKER;
	for (int b = 0; b <= 3; b++) for (int i = 0; i < MS_CHANNELS; i++) sys->bus_vol[MS_PATH_DRY][b][i][i] = 1.0f;
}

/* ---- sounds: A, B, C, D, and what each sample is, given the two before it ---- */
static const int size_of[4] = { LONG, OTHER, LONG, OTHER };
static uint32_t seed = 0x1D872B41u;
static uint32_t rnd(void) { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed; }
static uint8_t vag[4][2][LONG / UNIT * 16];     /* one channel each */
static int16_t pcm[4][2][LONG];
static int type, channels;
static int bytes_of(int frames) { return type == CELL_MS_ADPCM ? frames / UNIT * 16 * channels : frames * channels * (type == CELL_MS_32BIT_FLOAT ? 4 : 2); }
static void make_sounds(void)
{
	for (int id = 0; id < 4; id++) for (int c = 0; c < 2; c++) {
		for (int i = 0; i < LONG; i++) pcm[id][c][i] = (int16_t)((int)(rnd() >> 8 & 0x3FFF) - 0x2000);
		for (int b = 0; b < LONG / UNIT; b++) {
			uint8_t *q = vag[id][c] + b * 16;
			for (int i = 1; i < 16; i++) q[i] = (uint8_t)(rnd() >> 11);
			q[0] = (uint8_t)((1 + (int)(rnd() >> 7) % 4) << 4 | (6 + (int)(rnd() >> 9) % 3));
		}
	}
}
/* a buffer of its own for the stream, exactly as long as it is said to be */
static uint8_t *buffer(int id, int frames)
{
	const int n = bytes_of(frames); uint8_t *m = malloc((size_t)(n ? n : 1));
	if (!m) exit(2);
	if (type == CELL_MS_ADPCM) { for (int b = 0; b < frames / UNIT; b++) for (int c = 0; c < channels; c++) memcpy(m + (b * channels + c) * 16, vag[id][c] + b * 16, 16); return m; }
	for (int i = 0; i < frames; i++) for (int c = 0; c < channels; c++) {
		const int16_t v = pcm[id][c][i]; uint8_t *q = m + (i * channels + c) * (type == CELL_MS_32BIT_FLOAT ? 4 : 2);
		if (type == CELL_MS_32BIT_FLOAT) { const float f = (float)v / 32768.0f; uint32_t u; memcpy(&u, &f, 4); for (int k = 0; k < 4; k++) q[k] = (uint8_t)(u >> (24 - 8 * k)); }
		else { q[type == CELL_MS_16BIT_BIG ? 0 : 1] = (uint8_t)((uint16_t)v >> 8); q[type == CELL_MS_16BIT_BIG ? 1 : 0] = (uint8_t)v; }
	}
	return m;
}
typedef struct { double h[2]; } history;
static double sample(int id, int c, int at, history *h)
{
	if (type != CELL_MS_ADPCM) return pcm[id][c][at];
	static const double f0[5] = { 0, 60, 115, 98, 122 }, f1[5] = { 0, 0, -52, -55, -60 };
	const uint8_t *q = vag[id][c] + at / UNIT * 16; int n = q[2 + at % UNIT / 2] >> (at & 1 ? 4 : 0) & 15; if (n > 7) n -= 16;
	const double v = n * 4096.0 / (1 << (q[0] & 15)) + (h->h[0] * f0[q[0] >> 4] + h->h[1] * f1[q[0] >> 4]) / 64.0;
	h->h[1] = h->h[0]; h->h[0] = v; return v;
}
/* the sound from frame `at` of `first` (`first_size` frames), then in turn with `other` (-1: silence) */
static void sound(double *out, int c, int first, int first_size, int at, int other, int other_size, history h)
{
	int id = first, size = first_size; const int skip = type == CELL_MS_ADPCM ? at % UNIT : 0;
	at -= skip;
	for (int i = -skip; i < TOTAL; i++) {
		while (id >= 0 && at >= size) { const int to = id == first && first != other ? other : first; size = to == first ? first_size : other_size; id = other < 0 ? -1 : to; at = 0; }
		const double v = id < 0 ? 0.0 : sample(id, c, at++, &h);
		if (i >= 0) out[i] = v;
	}
}

enum { NOTHING, PLAY, FIRST, FIRST_PLAY, FIRST_TWICE, FIRST_PAUSED };
typedef struct { int when, what, size, second, under_way; } call;   /* under_way: while the batch of the period before is with the worker */
static int event_count, event_type[8], event_size[8], event_period[8], now;
static const void *event_buffer[8];
static void told(int s, void *user, int t, void *b, int size) { (void)s; (void)user; if (event_count < 8) { event_type[event_count] = t; event_size[event_count] = size; event_buffer[event_count] = b; event_period[event_count] = now; } event_count++; }

static struct { const call *k; uint8_t *own[4]; int s; } act;   /* own: A, B, D, and the new buffer */
static void do_call(void)
{
	const int what = act.k->what, s = act.s;
	if (what == FIRST_TWICE) cellMSStreamSetFirstRead(s, act.own[2], bytes_of(LONG));
	if (what != PLAY) cellMSStreamSetFirstRead(s, act.own[3], bytes_of(act.k->size));
	if (what == PLAY || what == FIRST_PLAY) cellMSStreamPlay(s);
	/* what the stream does not name any more is the application's again */
	for (int i = 0; i < 3; i++) if (sys->streams[s].buf[0] != act.own[i] && sys->streams[s].buf[1] != act.own[i]) { free(act.own[i]); act.own[i] = 0; }
}

/* One case: the greatest difference between the stream and the rule, 1e9 when places or events are wrong. */
static double run(const call *k)
{
	static double was[2][TOTAL], is[2][TOTAL];
	double worst = 0; const int p = k->when * FRAMES;
	const int in_a = p < LONG, current = in_a ? 0 : 1, other = !k->second ? -1 : !current, place = in_a ? p : p - LONG;
	const int cur_size = size_of[current], new_id = k->what == PLAY ? current : 2, new_size = k->what == PLAY ? cur_size : k->size;
	const int restart = k->what == PLAY || k->what == FIRST_PLAY, block = type == CELL_MS_ADPCM ? place / UNIT * UNIT : place, inside = place - block;
	const int at = restart ? inside : place;
	int over = 0;
	for (int c = 0; c < channels; c++) {
		history h = { { 0, 0 } }; int id = 0, n = 0;
		sound(was[c], c, 0, LONG, 0, k->second ? 1 : -1, OTHER, h);
		for (int i = 0; i < p - inside; i++) { if (n == size_of[id]) { id = !id; n = 0; } (void)sample(id, c, n++, &h); }
		over = !restart && (type == CELL_MS_ADPCM ? block : place) >= new_size;
		if (!over) sound(is[c], c, new_id, new_size, at, other, other < 0 ? 0 : size_of[other], h);
		else if (other < 0) memset(is[c], 0, sizeof is[c]);
		else sound(is[c], c, other, size_of[other], inside, new_size ? new_id : -1, new_size, h);   /* an empty buffer does not queue */
	}
	setup(1); event_count = 0;
	uint8_t *a = buffer(0, LONG), *b = k->second ? buffer(1, OTHER) : 0, *n = k->what == PLAY ? 0 : buffer(2, k->size), *d = buffer(3, LONG);
	CellMSInfo f; memset(&f, 0, sizeof f);
	f.SubBusGroup = CELL_MS_MASTER_BUS; f.FirstBuffer = a; f.FirstBufferSize = (unsigned)bytes_of(LONG); f.SecondBuffer = b; f.SecondBufferSize = b ? (unsigned)bytes_of(OTHER) : 0;
	f.Pitch = 48000; f.numChannels = channels; f.inputType = type;
	const int s = cellMSStreamOpen(); if (cellMSStreamSetInfo(s, &f) != 0) return 1e9;
	cellMSStreamSetCallbackFunc(s, told); for (int c = 0; c < channels; c++) sys->streams[s].dry[c][c] = 1.0f;
	cellMSStreamPlay(s);
	act.k = k; act.s = s; act.own[0] = a; act.own[1] = b; act.own[2] = d; act.own[3] = n;
	for (now = 0; now < k->when + 5; now++) {
		if (now == k->when && k->what != NOTHING) {
			if (!k->under_way) do_call();
		} else if (now == k->when - 1 && k->under_way) during = do_call;
		mix();
		for (int i = 0; i < FRAMES; i++) for (int c = 0; c < channels; c++) {
			const double up = 0.5 - 0.46 * cos(M_PI * i / FRAMES), old = was[c][now * FRAMES + i];
			double want = now < k->when || k->what == NOTHING ? old : is[c][(now - k->when) * FRAMES + i];
			if (now == 0) want *= up; else if (now == k->when && k->what != NOTHING) want = want * up + old * (1.0 - up);
			const double e = fabs(period[i * MS_CHANNELS + c] * 32768.0 - want); if (e > worst) worst = e;
		}
		if (now == k->when && over && k->what != NOTHING) {     /* the event of the buffer that is over at once, and where the stream is */
			const int last = event_count - 1; int pos = -1, addr = 0; const int status = cellMSStreamGetStatus(s);
			cellMSStreamGetCurrentPlayPos(s, &pos, &addr); (void)addr;
			if (last < 0 || last > 7 || event_period[last] != now) worst = 1e9;
			else if (other < 0 ? event_type[last] != CELL_MS_CALLBACK_FINISHSTREAM || status != CELL_MS_STREAM_OFF :
			         event_type[last] != CELL_MS_CALLBACK_MOREDATA || event_buffer[last] != n || event_size[last] != bytes_of(k->size) || status != CELL_MS_STREAM_ON ||
			         pos != bytes_of((inside + FRAMES) / (type == CELL_MS_ADPCM ? UNIT : 1) * (type == CELL_MS_ADPCM ? UNIT : 1))) worst = 1e9;
		}
	}
	for (int i = 0; i < 4; i++) free(act.own[i]);
	return worst;
}
static void rules(void)
{
	static const struct { const char *name; call k; } cases[] = {
		{ "no call: the rule itself", { 5, NOTHING, 0, 1, 0 } }, { "no call, one buffer", { 2, NOTHING, 0, 0, 0 } },
		{ "Play in the first buffer", { 1, PLAY, 0, 1, 0 } }, { "Play in the first buffer, later", { 3, PLAY, 0, 1, 0 } }, { "Play in the second buffer", { 5, PLAY, 0, 1, 0 } },
		{ "Play without a second buffer", { 2, PLAY, 0, 0, 0 } }, { "SetFirstRead goes on at its place", { 1, FIRST, LONG, 1, 0 } }, { "SetFirstRead, later", { 3, FIRST, LONG, 1, 0 } },
		{ "SetFirstRead in the second buffer", { 5, FIRST, LONG, 1, 0 } }, { "SetFirstRead without a second buffer", { 2, FIRST, LONG, 0, 0 } },
		{ "a shorter buffer is over at once", { 2, FIRST, SHORT, 1, 0 } }, { "a shorter buffer, later", { 3, FIRST, SHORT, 1, 0 } }, { "a shorter buffer without a second one", { 3, FIRST, SHORT, 0, 0 } },
		{ "a buffer that ends in this period", { 1, FIRST, SHORT, 1, 0 } }, { "an empty buffer", { 2, FIRST, 0, 1, 0 } }, { "an empty buffer without a second one", { 2, FIRST, 0, 0, 0 } },
		{ "SetFirstRead and Play", { 3, FIRST_PLAY, LONG, 1, 0 } }, { "SetFirstRead twice before a period: the last buffer, one old sound", { 3, FIRST_TWICE, LONG, 1, 0 } },
		{ "Play under way", { 3, PLAY, 0, 1, 1 } }, { "SetFirstRead under way", { 3, FIRST, LONG, 1, 1 } }, { "a shorter buffer under way", { 2, FIRST, SHORT, 1, 1 } } };
	static const struct { int type, channels; const char *name; } forms[] = { { CELL_MS_16BIT_BIG, 1, "PCM big" }, { CELL_MS_16BIT_LITTLE, 2, "PCM little, 2 channels" }, { CELL_MS_32BIT_FLOAT, 1, "float" },
		{ CELL_MS_ADPCM, 1, "VAG" }, { CELL_MS_ADPCM, 2, "VAG, 2 channels" } };
	for (unsigned f = 0; f < sizeof forms / sizeof forms[0]; f++) for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; i++) {
		type = forms[f].type; channels = forms[f].channels;
		const double e = run(&cases[i].k); char t[160]; snprintf(t, sizeof t, "%s: %s", forms[f].name, cases[i].name);
		if (e > 1.6) printf("    differs by %.1f\n", e);
		check(e <= 1.6, t);
	}
}

/* ---- Play, pause and Stop, from the measured cases ---- */
/* calls: a digit is the gap before that period, then Y Play, P pause, U pause off, S Stop.  heard, one for each period: '.' silence,
 * u<place> rises, s<place> steady, d<place> falls, x<place> rises over the old sound, which falls from 1024.  Capitals: what Play has
 * started while the stream was on; a VAG stream is 1024 % 28 samples inside its block there. */
static const struct { const char *name, *calls, *heard; int status; } scripts[] = {
	{ "Play ends a pause", "0Y2P3Y", "u0 s512 d1024 U0 S512 S1024", 1 },
	{ "Play long after a pause", "0Y2P5Y", "u0 s512 d1024 . . U0 S512", 1 },
	{ "taking back a pause that Play has ended changes nothing", "0Y2P3Y4U5U", "u0 s512 d1024 U0 S512 S1024", 1 },
	{ "a pause after that Play pauses again", "0Y2P3Y4P6U", "u0 s512 d1024 U0 D512 . U512 S1024", 1 },
	{ "still paused after it", "0Y2P3Y4P", "u0 s512 d1024 U0 D512 . .", 5 },
	{ "pause and Play in one gap", "0Y2PY", "u0 s512 X0 S512 S1024", 1 },
	{ "pause, Play and pause off in one gap", "0Y2PYU", "u0 s512 X0 S512 S1024", 1 },
	{ "Play and pause in one gap", "0Y2YP4U", "u0 s512 d1024 . U0 S512", 1 },
	{ "pause before Play", "0PY", "u0 s512 s1024", 1 },
	{ "pause after the first Play", "0YP3U", ". . . u0 s512", 1 },
	{ "pause after the first Play, then Play", "0YP2Y", ". . u0 s512", 1 },
	{ "Play cancels a Stop of the same gap", "0Y2SY", "u0 s512 X0 S512 S1024", 1 },
	{ "Play and Stop in one gap: the old sound falls, the new one is not heard", "0Y2YS", "u0 s512 d1024 . .", 0 },
	{ "Play and Stop before the first period", "0YS", ". . .", 0 },
	{ "Play and Stop in a pause", "0Y2P3YS", "u0 s512 d1024 . .", 0 },
	{ "Play after a Stop in a pause", "0Y2P3S5Y", "u0 s512 d1024 . . u0 s512", 1 },
	/* not as on the platform, which ends the stream at once and silent; decided so (docs/sdk/libmstream.md) */
	{ "Play after a finished Stop starts", "0Y2S5Y", "u0 s512 d1024 . . u0 s512", 1 } };
static void run_scripts(void)
{
	static const int types[2] = { CELL_MS_16BIT_BIG, CELL_MS_ADPCM };
	static double value[LONG + 28];
	for (int v = 0; v < 2; v++) {
		type = types[v]; channels = 1; uint8_t *b = calloc(1, 2 * LONG); if (!b) exit(2);
		for (int i = 0; i < LONG; i++) {   /* VAG blocks without a filter: a sample does not depend on the ones before it */
			const int q = (int)(rnd() >> 9 & 15) - 8;
			if (v) { b[i / 28 * 16] = 0; b[i / 28 * 16 + 2 + i % 28 / 2] |= (uint8_t)((q & 15) << (i & 1 ? 4 : 0)); value[i] = q * 4096.0; }
			else { const int p = q * 4000 + i; b[2 * i] = (uint8_t)((p & 0xFFFF) >> 8); b[2 * i + 1] = (uint8_t)p; value[i] = p; }
		}
		for (unsigned k = 0; k < sizeof scripts / sizeof scripts[0]; k++) {
			setup(1); CellMSInfo f; memset(&f, 0, sizeof f); f.SubBusGroup = CELL_MS_MASTER_BUS; f.FirstBuffer = b; f.FirstBufferSize = (unsigned)(v ? LONG / 28 * 16 : LONG * 2);
			f.Pitch = 48000; f.numChannels = 1; f.inputType = type; const int s = cellMSStreamOpen(); if (cellMSStreamSetInfo(s, &f) != 0) exit(2);
			sys->streams[s].dry[0][0] = 1.0f; const char *h = scripts[k].heard; double worst = 0;
			for (int t = 0; *h; t++) {
				int gap = -1;
				for (const char *c = scripts[k].calls; *c; c++) {
					if (*c >= '0' && *c <= '9') { gap = *c - '0'; continue; }
					if (gap != t) continue;
					if (*c == 'Y') cellMSStreamPlay(s); else if (*c == 'S') cellMSCoreStop(s, CELL_MS_STOP); else cellMSCoreSetPause(s, *c == 'P' ? CELL_MS_PAUSED : CELL_MS_NOTPAUSED);
				}
				mix();
				char *next; const char way = *h; const int at = (int)strtol(h + 1, &next, 10) + (v && way >= 'A' && way <= 'Z' ? 1024 % 28 : 0);
				for (int i = 0; i < FRAMES; i++) {
					const double up = 0.5 - 0.46 * cos(M_PI * i / FRAMES), new = value[at + i];
					const double want = way == '.' ? 0 : (way | 32) == 'u' ? new * up : (way | 32) == 's' ? new : (way | 32) == 'd' ? new * (1 - up) : new * up + value[1024 + i] * (1 - up);
					const double e = fabs(period[i * 8] * 32768.0 - want); if (e > worst) worst = e;
				}
				if (worst > 1.6 && worst < 1e8) { printf("    period %d (%c%d) differs by %.1f\n", t, way, at, worst); worst = 1e9; }
				h = way == '.' ? h + 1 : next; while (*h == ' ') h++;
			}
			const int status = cellMSStreamGetStatus(s); if (status != scripts[k].status) printf("    status %d\n", status);
			printf("  %s %s: %s\n", worst < 1.6 && status == scripts[k].status ? "PASS" : (failures++, "FAIL"), v ? "VAG" : "PCM", scripts[k].name);
		}
		free(b);
	}
}

/* ---- initialOffset: every Play comes that many output samples late ---- */
static double heard[2][2][5 * FRAMES];   /* stream 0 without a delay, stream 1 with one; the channel */
static int late_stream(int number, uint8_t *a, int an, uint8_t *b, int bn, int pitch, int delay)
{
	CellMSInfo f; memset(&f, 0, sizeof f); f.SubBusGroup = CELL_MS_MASTER_BUS; f.FirstBuffer = a; f.FirstBufferSize = (unsigned)bytes_of(an); f.SecondBuffer = b; f.SecondBufferSize = b ? (unsigned)bytes_of(bn) : 0;
	f.Pitch = pitch; f.numChannels = channels; f.inputType = type; f.initialOffset = delay;
	const int s = cellMSStreamOpen(); if (s != number || cellMSStreamSetInfo(s, &f) != 0) exit(2);
	cellMSStreamSetCallbackFunc(s, told); for (int c = 0; c < channels; c++) sys->streams[s].dry[c][2 * number + c] = 1.0f;
	return s;
}
static void listen(int t) { mix(); for (int k = 0; k < 2; k++) for (int c = 0; c < 2; c++) for (int i = 0; i < FRAMES; i++) heard[k][c][t * FRAMES + i] = period[i * 8 + 2 * k + c]; }
static double up(int i) { return i < FRAMES ? 0.5 - 0.46 * cos(M_PI * i / FRAMES) : 1.0; }
/* stream 1 is stream 0 `delay` samples later, from period `from` on; both start there, and fade in over the same samples */
static double apart(int delay, int pitch, int from)
{
	double worst = 0; const int *p = &pitch;
	for (int c = 0; c < channels; c++) for (int i = 0; i < (5 - from) * FRAMES; i++) {
		if (i < delay && *p != 48000 && (int64_t)(delay - i) * *p < 2 * 48000) continue;   /* the curve rises to the first sample there */
		const int j = i - delay; const double want = j < 0 ? 0 : heard[0][c][from * FRAMES + j] / up(j) * up(i), e = fabs(heard[1][c][from * FRAMES + i] - want);
		if (e > worst) worst = e;
	}
	return worst;
}
static void delays(void)
{
	static const int types[3] = { CELL_MS_16BIT_BIG, CELL_MS_ADPCM, CELL_MS_32BIT_FLOAT }, rates[4] = { 48000, 24000, 44100, 96000 }, waits[7] = { 1, 2, 27, 100, 256, 510, 511 };
	static const char *const names[3] = { "PCM", "VAG", "float" };
	for (int k = 0; k < 3; k++) for (channels = 1; channels <= 2; channels++) {
		type = types[k]; char text[120]; int good = 1, place = 1;
		uint8_t *a = buffer(0, SHORT), *b = buffer(1, OTHER);   /* they take turns */
		for (int r = 0; r < 4; r++) for (int w = 0; w < 7; w++) {
			setup(2); const int n = waits[w]; (void)late_stream(0, a, SHORT, b, OTHER, rates[r], 0); const int s = late_stream(1, a, SHORT, b, OTHER, rates[r], n);
			cellMSStreamPlay(0); cellMSStreamPlay(1); int pos, addr; cellMSStreamGetCurrentPlayPos(s, &pos, &addr); place &= pos == 0;
			for (int t = 0; t < 5; t++) {
				listen(t); if (t) continue;
				const uint32_t frames = (uint32_t)(((uint64_t)(FRAMES - n) * (((uint64_t)rates[r] << 16) / 48000)) >> 16); cellMSStreamGetCurrentPlayPos(s, &pos, &addr);
				if (frames < SHORT && pos != bytes_of((int)frames)) { place = 0; printf("    %d Hz, %d late: place %d\n", rates[r], n, pos); }
			}
			const double e = apart(n, rates[r], 0); if (e > 1e-5) { good = 0; printf("    %d Hz, %d late: differs by %g\n", rates[r], n, e); }
		}
		snprintf(text, sizeof text, "initialOffset, %s, %d channels: exactly so many samples late, and only once", names[k], channels); check(good, text);
		snprintf(text, sizeof text, "initialOffset, %s, %d channels: the place counts what has played", names[k], channels); check(place, text);
		free(a); free(b);
		/* each Play again: while the stream plays (the old sound falls meanwhile), after a pause, after a stop; not SetFirstRead */
		a = buffer(0, LONG); static double plain[2][5 * FRAMES]; enum { AGAIN, PAUSED, STOPPED, FIRST_READ, BEFORE };
		static const char *const ways[5] = { "Play while it plays waits again", "Play after a pause waits again", "Play after a stop waits again", "SetFirstRead while it plays does not wait", "SetFirstRead before the first period waits" };
		for (int way = 0; way < 10; way++) {   /* at 44100 Hz the call comes between two frames */
			const int n = 111, rate = way < 5 ? 48000 : 44100, kind = way % 5; setup(2); (void)late_stream(0, a, LONG, 0, 0, rate, 0); (void)late_stream(1, a, LONG, 0, 0, rate, n);
			cellMSStreamPlay(0); for (int t = 0; t < 4; t++) listen(t); memcpy(plain, heard[0], sizeof plain);
			for (int c = 0; c < 2; c++) for (int i = 0; i < FRAMES; i++) plain[c][i] /= up(i);
			cellMSStreamPlay(1); if (kind == BEFORE) cellMSStreamSetFirstRead(1, a, bytes_of(LONG));
			listen(0); listen(1);
			if (kind == PAUSED) { cellMSCoreSetPause(1, CELL_MS_PAUSED); mix(); mix(); }
			if (kind == STOPPED) { cellMSCoreStop(1, CELL_MS_STOP); mix(); mix(); }
			if (kind == AGAIN || kind == PAUSED || kind == STOPPED) cellMSStreamPlay(1);
			if (kind == FIRST_READ) cellMSStreamSetFirstRead(1, a, bytes_of(LONG));
			listen(2); listen(3); double worst = 0;
			for (int c = 0; c < channels; c++) for (int i = 0; i < 2 * FRAMES; i++) {
				if (kind < FIRST_READ && i < n && rate != 48000 && (int64_t)(n - i) * rate < 2 * 48000) continue;   /* the curve rises to the first sample there */
				const double again = (i < n ? 0 : plain[c][i - n]) * up(i), on = plain[c][2 * FRAMES + i - n];
				const double want = kind >= FIRST_READ ? on : again + (kind == AGAIN && i < FRAMES ? on * (1 - up(i)) : 0), e = fabs(heard[1][c][2 * FRAMES + i] - want);
				if (e > worst) worst = e;
			}
			if (worst > 1e-5) printf("    differs by %g\n", worst);
			snprintf(text, sizeof text, "initialOffset, %s, %d channels: %s%s", names[k], channels, ways[kind], way < 5 ? "" : ", 44100 Hz"); check(worst <= 1e-5, text);
		}
		/* one period and more: PCM ends in the first one, silent; CELL_MS_ADPCM is refused (libmstream-adpcm-host.c) */
		static const int wrong[4] = { -1, 512, 5000, -2147483647 - 1 }; good = 1;
		if (type != CELL_MS_ADPCM) {
			for (int w = 0; w < 8; w++) {
				setup(1); const int s = late_stream(0, a, LONG, w & 1 ? a : 0, LONG, 48000, wrong[w / 2]); event_count = 0; cellMSStreamPlay(s); mix();
				for (int i = 0; i < FRAMES * 8; i++) good &= period[i] == 0;
				good &= cellMSStreamGetStatus(s) == CELL_MS_STREAM_OFF && event_count == 1 && event_type[0] == CELL_MS_CALLBACK_FINISHSTREAM; mix(); good &= event_count == 1;
			}
			snprintf(text, sizeof text, "initialOffset, %s, %d channels: outside a period the stream ends at once", names[k], channels); check(good, text);
		}
		free(a);
	}
}

/* ---- a start does not depend on what the stream has played before: at 44100 Hz it stops between two frames ---- */
static void starts(void)
{
	static const int types[2] = { CELL_MS_16BIT_BIG, CELL_MS_ADPCM };
	static const char *const ways[4] = { "after a stop", "after a stop carried out in a pause", "after cellMSCoreInit", "while it plays" };
	for (int k = 0; k < 2; k++) for (int way = 0; way < 4; way++) {
		if (k && way == 3) continue;   /* measured: CELL_MS_ADPCM keeps its place inside the block and the history there */
		type = types[k]; channels = 2; uint8_t *a = buffer(0, LONG); static double first[2][5 * FRAMES], before[2][5 * FRAMES];
		setup(2); (void)late_stream(0, a, LONG, 0, 0, 44100, 0); cellMSStreamPlay(0); for (int t = 0; t < 5; t++) listen(t);
		memcpy(before, heard[0], sizeof before); memcpy(first, heard[0], sizeof first);
		setup(2); const int s = late_stream(0, a, LONG, 0, 0, 44100, 0); cellMSStreamPlay(s); mix(); mix();
		if (way == 1) { cellMSCoreSetPause(s, CELL_MS_PAUSED); mix(); mix(); }
		if (way < 2) { cellMSCoreStop(s, CELL_MS_STOP); mix(); mix(); }
		if (way == 2) { cellMSCoreInit(s); for (int c = 0; c < channels; c++) sys->streams[s].dry[c][c] = 1.0f; mix(); }
		cellMSStreamPlay(s); listen(0); listen(1); double worst = 0;
		for (int c = 0; c < channels; c++) for (int i = 0; i < 2 * FRAMES; i++) {
			const double want = first[c][i] + (way == 3 && i < FRAMES ? before[c][2 * FRAMES + i] * (1 - up(i)) : 0), e = fabs(heard[0][c][i] - want);
			if (e > worst) worst = e;
		}
		char text[96]; snprintf(text, sizeof text, "%s: Play %s sounds like the first one", k ? "VAG" : "PCM", ways[way]);
		if (worst > 1e-5) printf("    differs by %g\n", worst);
		check(worst <= 1e-5, text); free(a);
	}
}

/* ---- the envelope, its release and Play: the measured cases ---- */
/* A constant sound; the envelope is 0 ms .2, 60 ms 1, 3000 ms 1 and ReleaseRate is 100 ms.  calls: a number is the gap before
 * that period, then Y Play, K key off, S Stop, P pause, U pause off, E EnvSetup, F SetFirstRead.  env: cellMSStreamGetCurrentEnv after each
 * period from period 6 on (or from 0), as measured; the stream is off from period `off` on. */
#define FALL .89333, .78667, .68, .57333, .46667, .36, .25333, .14667, .04, 0
#define RISE .30667, .44889, .59111, .73333, .87556, 1, 1
static const struct { const char *name, *calls; int from, off; double env[14]; } releases[] = {
	{ "KEYOFF", "0Y6K", 6, 15, { FALL } },
	{ "KEYOFF right after Play: the envelope goes on under the release", "0YK", 0, 9, { .27396, .35313, .40196, .42044, .40859, .36, .25333, .14667, .04, 0 } },
	{ "KEYOFF in the middle of the rise", "0Y3K", 3, 12, { .65511, .68877, .68, .57333, .46667, .36, .25333, .14667, .04, 0 } },   /* calculated */
	{ "a second KEYOFF changes nothing", "0Y6K8K", 6, 15, { FALL } },
	{ "a pause holds the release", "0Y6K8P10U", 6, 17, { .89333, .78667, .78667, .78667, .68, .57333, .46667, .36, .25333, .14667, .04, 0 } },
	{ "SetFirstRead does not touch it", "0Y6K8F", 6, 15, { FALL } },
	{ "EnvSetup during it: the envelope from its beginning, the release from 1", "0Y6K8E", 6, 17, { .89333, .78667, .27396, .35313, .40196, .42044, .40859, .36, .25333, .14667, .04, 0 } },
	{ "EnvSetup and Play during it: the envelope from its beginning, the release is over", "0Y6K8EY", 6, 99, { .89333, .78667, RISE } },
	/* the platform lets the gain creep up from 0 in these: not copied (docs/sdk/libmstream.md) */
	{ "Play during it: the same without EnvSetup", "0Y6K8Y", 6, 99, { .89333, .78667, RISE } },
	{ "Play during it, paused: the same", "0Y6K7P9Y", 6, 99, { .89333, .89333, .89333, RISE } },
	{ "Play after it: the same", "0Y6K17Y", 17, 99, { RISE } },
	{ "KEYOFF and Play in one gap: the same", "0Y6KY", 6, 99, { RISE } },
	{ "Play without a release: the same", "0Y6Y", 6, 99, { RISE } },
	{ "Play and KEYOFF in one gap: from the beginning, and released", "0Y6YK", 6, 15, { .27396, .35313, .40196, .42044, .40859, .36, .25333, .14667, .04, 0 } } };
static void set_envelope(int s)
{
	CellMSEnvelope e; memset(&e, 0, sizeof e); e.NumPoints = 3; e.Point[0].Y = 0.2f; e.Point[1].X = 60; e.Point[1].Y = 1.0f; e.Point[2].X = 3000; e.Point[2].Y = 1.0f;
	e.ReleaseRate = 100; e.LoopStart = CELL_MS_ENVELOPE_NO_LOOP; e.Type = CELL_MS_ENVELOPE_LIN; if (cellMSEnvSetup(s, &e) != 0) exit(2);
}
static void envelopes(void)
{
	type = CELL_MS_32BIT_FLOAT; channels = 1; const int frames = 26 * FRAMES; float *one = malloc((size_t)frames * 4); if (!one) exit(2);
	for (int i = 0; i < frames; i++) { const uint8_t b[4] = { 0x3F, 0x80, 0, 0 }; memcpy(one + i, b, 4); }   /* 1.0 */
	for (unsigned k = 0; k < sizeof releases / sizeof releases[0]; k++) {
		setup(1); const int s = late_stream(0, (uint8_t *)one, frames, 0, 0, 48000, 0); set_envelope(s); event_count = 0; int good = 1; float last = 0;
		for (int t = 0; t < 24; t++) {
			int gap = -1, played = 0;
			for (const char *c = releases[k].calls; *c; c++) {
				if (*c >= '0' && *c <= '9') { gap = (int)strtol(c, (char **)&c, 10); c--; continue; }
				if (gap != t) continue;
				if (*c == 'Y') { cellMSStreamPlay(s); played = 1; } else if (*c == 'K') cellMSCoreStop(s, CELL_MS_KEYOFF); else if (*c == 'E') set_envelope(s);
				else if (*c == 'F') cellMSStreamSetFirstRead(s, one, frames * 4); else cellMSCoreSetPause(s, *c == 'P' ? CELL_MS_PAUSED : CELL_MS_NOTPAUSED);
			}
			mix(); const double now_env = (double)cellMSStreamGetCurrentEnv(s); const int i = t - releases[k].from;
			if (i >= 0 && i < 14 && (releases[k].env[i] > 0 || t == releases[k].off) && fabs(now_env - releases[k].env[i]) > 1e-4) { good = 0; printf("    period %d: %.5f, not %.5f\n", t, now_env, releases[k].env[i]); }
			good &= (cellMSStreamGetStatus(s) == CELL_MS_STREAM_OFF) == (t >= releases[k].off || (!strcmp(releases[k].calls, "0Y6K17Y") && t >= 15 && t < 17));
			/* the sound that Play replaces keeps its own envelope while it falls: no step where the period begins */
			if (played && t && fabsf(period[0] - last) > 0.05f) { good = 0; printf("    period %d: a step from %f to %f\n", t, (double)last, (double)period[0]); }
			last = period[511 * 8];
		}
		good &= event_count == (releases[k].off < 99 || !strcmp(releases[k].calls, "0Y6K17Y")); check(good, releases[k].name);
	}
	/* heard, as measured in the period of EnvSetup and Play: from sample 128 on (the platform is silent before that where an envelope is set) */
	setup(1); const int s = late_stream(0, (uint8_t *)one, frames, 0, 0, 48000, 0); set_envelope(s); cellMSStreamPlay(s); for (int t = 0; t < 8; t++) mix();
	cellMSCoreStop(s, CELL_MS_KEYOFF); mix(); mix(); set_envelope(s); cellMSStreamPlay(s); mix();
	static const struct { int at; float gain; } want[6] = { { 128, .646f }, { 255, .486f }, { 256, .489f }, { 383, .348f }, { 384, .372f }, { 511, .322f } };
	int good = 1; for (int i = 0; i < 6; i++) if (fabsf(period[want[i].at * 8] - want[i].gain) > 0.001f) { good = 0; printf("    sample %d: %.4f, not %.3f\n", want[i].at, (double)period[want[i].at * 8], (double)want[i].gain); }
	check(good, "EnvSetup and Play during a release: the sound of that period, as measured"); free(one);
}

/* ---- the pool of the old sounds ---- */
static uint8_t *loud;      /* 16-bit: 0x2000 for ever */
static int open_loud(int number, int channels_, int pitch, int float_)
{
	CellMSInfo f; memset(&f, 0, sizeof f);
	f.SubBusGroup = CELL_MS_MASTER_BUS; f.FirstBuffer = f.SecondBuffer = loud; f.FirstBufferSize = f.SecondBufferSize = 1 << 18;
	f.Pitch = pitch; f.numChannels = channels_; f.inputType = float_ ? CELL_MS_32BIT_FLOAT : CELL_MS_16BIT_BIG;
	const int s = cellMSStreamOpen(); if (cellMSStreamSetInfo(s, &f) != 0) exit(2);
	sys->streams[s].dry[0][number % 8] = 1.0f; cellMSStreamPlay(s); return s;
}
static void pool(void)
{
	enum { MANY = 40 };
	type = CELL_MS_16BIT_BIG; channels = 1; loud = malloc(1 << 18); uint8_t *quiet = calloc(1, 1 << 18); if (!loud || !quiet) exit(2);
	for (int i = 0; i < 1 << 18; i += 2) { loud[i] = 0x20; loud[i + 1] = 0; }
	/* more old sounds than there is room for: the first 31 fall, the others are cut, all new ones rise */
	setup(MANY); for (int i = 0; i < MANY; i++) (void)open_loud(0, 1, 48000, 0);
	mix(); mix();
	const float all = period[0]; int good = fabsf(all - MANY * 0.25f) < 1e-4f;
	for (int i = 0; i < MANY; i++) cellMSStreamSetFirstRead(i, quiet, 1 << 18);
	good &= ms_old_free() == 0; mix();
	good &= fabsf(period[0] - 31 * 0.25f * 0.96f) < 1e-3f && fabsf(period[511 * 8] - 31 * 0.25f * 0.04f) < 1e-2f && ms_old_free() == 31;
	mix(); for (int i = 0; i < FRAMES * MS_CHANNELS; i++) good &= period[i] == 0.0f;
	check(good, "a full pool: 31 old sounds fall, the others are cut, and the pool is free again");
	for (int i = 0; i < MANY; i++) cellMSStreamSetFirstRead(i, loud, 1 << 18);
	mix(); mix(); check(fabsf(period[0] - all) < 1e-4f, "a full pool: every new sound is there");
	/* too long for the pool: 192000 Hz, 8 channels, float; the new sound rises, nothing is read behind the copy */
	setup(1); (void)open_loud(0, 8, 192000, 1); mix(); cellMSStreamSetFirstRead(0, quiet, 1 << 18);
	check(ms_old_free() == 31 && sys->streams[0].old.what == MS_OLD_CUT, "an old sound that is too long takes no room"); mix();
	/* no room for the copy, and another volume in the same gap: the old volume's part is cut as well */
	setup(1); (void)open_loud(0, 1, 48000, 0); mix(); mix();
	const uint32_t every = ms_old_take(MS_OLD_BYTES); cellMSStreamSetFirstRead(0, loud, 1 << 18); sys->streams[0].dry[0][0] = 0.5f; mix();
	good = every && fabsf(period[0] - 0.125f * 0.04f) < 1e-4f && fabsf(period[511 * 8] - 0.125f * 0.96f) < 1e-3f; ms_old_give(every); mix();
	check(good && ms_old_free() == 31 && fabsf(period[0] - 0.125f) < 1e-4f, "a full pool and another volume: only the new sound, rising");
	/* the pitch that is set together with the new buffer is not the old sound's */
	setup(1); for (int i = 0; i < 8192; i++) { const int v = i * 8 - 32000; loud[2 * i] = (uint8_t)((v & 0xFFFF) >> 8); loud[2 * i + 1] = (uint8_t)v; }
	(void)open_loud(0, 1, 48000, 0); mix(); cellMSStreamSetFirstRead(0, quiet, 1 << 18); cellMSStreamSetPitch(0, 12000);
	cellMSStreamSetFirstRead(0, quiet, 1 << 18); mix(); good = 1;   /* the second call keeps the first copy as it is */
	for (int i = 0; i < FRAMES; i++) good &= fabs(period[i * 8] * 32768.0 - ((FRAMES + i) * 8 - 32000) * (0.5 + 0.46 * cos(M_PI * i / FRAMES))) < 1.0;
	check(good, "a change of pitch in the same gap is not the old sound's");
	for (int i = 0; i < 1 << 18; i += 2) { loud[i] = 0x20; loud[i + 1] = 0; }
	/* a thousand times each way out while a copy waits */
	setup(4); good = 1;
	for (int i = 0; i < 1000; i++) {
		const int s = open_loud(0, 1, 48000, 0); mix();
		cellMSStreamSetFirstRead(s, quiet, 1 << 18); good &= ms_old_free() == 30;
		if (i % 4 == 1) cellMSCoreStop(s, CELL_MS_STOP);
		if (i % 4 == 2) { cellMSCoreSetPause(s, CELL_MS_PAUSED); mix(); good &= ms_old_free() == 31; }
		if (i % 4 == 3) { cellMSStreamSetFirstRead(s, 0, 0); mix(); mix(); }
		if (i % 4 == 1) { mix(); good &= cellMSStreamGetStatus(s) == CELL_MS_STREAM_OFF; }
		cellMSStreamClose(s); good &= ms_old_free() == 31;
	}
	check(good, "Close, Stop, pause and an empty buffer, a thousand times: nothing stays taken");
	setup(2); (void)open_loud(0, 1, 48000, 0); mix(); cellMSStreamPlay(0); good = ms_old_free() == 30; setup(2);
	check(good && ms_old_free() == 31, "a new system begins with a free pool");
	/* paused in the same gap: the old sound fades out, the new one waits at its beginning */
	setup(1); (void)open_loud(0, 1, 48000, 0); mix(); cellMSStreamSetFirstRead(0, quiet, 1 << 18); cellMSStreamPlay(0); cellMSCoreSetPause(0, CELL_MS_PAUSED); mix();
	good = fabsf(period[0] - 0.24f) < 1e-3f && fabsf(period[511 * 8]) < 0.02f && sys->streams[0].offset == 0; mix();
	for (int i = 0; i < FRAMES * MS_CHANNELS; i++) good &= period[i] == 0.0f;
	check(good, "SetFirstRead, Play and a pause before one period: the old sound fades out");
	free(quiet); free(loud);
}

/* ---- a stream whose period takes several batches, with a call between them ---- */
static uint8_t *between_buffer; static uint32_t between_free, between_batches; static int between_call;
static void between(void)
{
	between_batches++; between_free = ms_old_free();
	if (between_call) { cellMSStreamSetFirstRead(0, between_buffer, 1 << 18); between_free = ms_old_free(); }
}
/* The stream under way is closed and its number used again; the planner still has the old copy.  The neighbour, whose
 * period is planned already, and the new stream make copies too. */
static void swapped(void)
{
	cellMSStreamClose(1); between_free = ms_old_free();
	cellMSStreamSetFirstRead(0, between_buffer, 1 << 18);
	if (open_loud(0, 1, 48000, 0) != 1) exit(2);
	sys->streams[1].fade_in = 0;   /* as if it had sounded already: its call makes a copy as well */
	cellMSStreamSetFirstRead(1, between_buffer, 1 << 18);
	between_batches = ms_old_free();
}
static void spans(void)
{
	static float bands[512]; for (int i = 0; i < 512; i++) bands[i] = 1.0f;
	uint8_t *a = calloc(1, 1 << 18), *b = calloc(1, 1 << 18), *c = calloc(1, 1 << 18); if (!a || !b || !c) exit(2);
	for (int i = 0; i < 1 << 18; i += 2) { a[i] = 0x10; b[i] = 0x20; c[i] = 0x08; }
	for (between_call = 0; between_call < 2; between_call++) {
		setup(1); loud = a; (void)open_loud(0, 1, 48000, 0);
		/* to the master bus as it is, and through three buses with equalisers: with two voices in a batch, the old and
		 * the new sound fill the first batch and each bus needs another one */
		ms_stream *const st = &sys->streams[0];
		for (int b = 1; b <= 3; b++) { st->route_dry[b] = 1.0f; sys->bus_eq_bands[b] = bands; sys->bus_eq_dry[b] = 1; }
		mix(); mix(); cellMSStreamSetFirstRead(0, b, 1 << 18); between_buffer = c; between_batches = 0;
		batches = 0; during = between; ms_signal_period(sys, FRAMES, voices, 2, staging, MS_STAGE_BYTES, batch, 0);
		int good = batches >= 2 && between_batches == 1 && between_free == (between_call ? 29 : 30) && ms_old_free() == 31;   /* the planner has one, the call another */
		if (!good) printf("    %d batches, %u free between them, %u after\n", batches, (unsigned)between_free, (unsigned)ms_old_free());
		if (between_call) good &= st->buf[0] == c && st->old.what == MS_OLD_CUT;
		mix(); good &= ms_old_free() == 31 && st->old.what == 0;
		mix(); good &= fabsf(period[8 * 300] - 4.0f * (between_call ? 0.0625f : 0.25f)) < 1e-3f;
		check(good, between_call ? "a call while the period is planned: the last buffer plays, nothing stays taken" : "a period in several batches: the copy is given back once");
	}
	/* no copy waits, and the call comes between the batches: what it copied is the period that plays already */
	setup(1); loud = a; (void)open_loud(0, 1, 48000, 0); ms_stream *st = &sys->streams[0];
	/* the buses with equalisers are heard in the last channel, so that the first one has the direct part alone */
	for (int k = 1; k <= 3; k++) { st->route_dry[k] = 1.0f; sys->bus_eq_bands[k] = bands; sys->bus_eq_dry[k] = 1; memset(sys->bus_vol[MS_PATH_DRY][k], 0, sizeof sys->bus_vol[MS_PATH_DRY][k]); sys->bus_vol[MS_PATH_DRY][k][0][7] = sys->bus_vol[MS_PATH_DRY][k][7][0] = 1.0f; }
	mix(); mix(); between_call = 1; between_buffer = b; batches = 0; during = between;
	ms_signal_period(sys, FRAMES, voices, 1, staging, MS_STAGE_BYTES, batch, 0);
	int good = batches >= 2 && between_free == 30 && ms_old_free() == 31 && st->old.what == MS_OLD_CUT; mix();
	const float first = period[0]; good &= fabsf(first - 0.25f * 0.04f) < 1e-3f && fabsf(period[511 * 8] - 0.25f * 0.96f) < 1e-3f && st->old.what == 0; mix();
	check(good || !printf("    %d batches, free %u then %u, first sample %f\n", batches, (unsigned)between_free, (unsigned)ms_old_free(), (double)first), "a call between the batches without a waiting copy: the new sound only rises");
	/* Close, and the number and the room of the copy are taken again while the worker is held */
	setup(2); (void)open_loud(1, 1, 48000, 0); (void)open_loud(0, 1, 48000, 0); st = &sys->streams[1];
	for (int k = 1; k <= 3; k++) { st->route_dry[k] = 1.0f; sys->bus_eq_bands[k] = bands; sys->bus_eq_dry[k] = 1; }
	mix(); mix(); cellMSStreamSetFirstRead(1, b, 1 << 18); between_buffer = c; during = swapped;
	ms_signal_period(sys, FRAMES, voices, 3, staging, MS_STAGE_BYTES, batch, 0);
	good = between_free == 30 && between_batches == 28 && (sys->streams[0].old.what & ~MS_OLD_CUT) && ms_old_free() == 31 - (sys->streams[1].old.what & ~MS_OLD_CUT ? 2 : 1); mix();
	for (int i = 0; i < FRAMES; i++) good &= fabs(period[i * 8 + 1] - (0.125 * (0.5 + 0.46 * cos(M_PI * i / FRAMES)) + 0.0625 * (0.5 - 0.46 * cos(M_PI * i / FRAMES)))) < 1e-4;   /* the neighbour: a to c */
	check(good && ms_old_free() == 31, "closed and the number used again under way: the neighbour's old sound is whole, all given back once");
	free(a); free(b); free(c);
}

/* ---- the ways out of a plan ---- */
static void stop_all(void) { cellMSSystemSetPause(CELL_MS_PAUSED); }
static void start_again(void) { cellMSStreamClose(1); if (open_loud(0, 1, 48000, 0) != 1) exit(2); }
static void ways_out(void)
{
	static float bands[512]; for (int i = 0; i < 512; i++) bands[i] = 1.0f;
	uint8_t *a = calloc(1, 1 << 18), *b = calloc(1, 1 << 18); if (!a || !b) exit(2);
	for (int i = 0; i < 1 << 18; i += 2) { a[i] = 0x10; b[i] = 0x20; }
	for (int way = 0; way < 5; way++) {
		static const char *const what[5] = { "a full batch, and the stream comes in the next one", "the system is paused between two batches", "Close, Open and Play of the number between two batches",
			"a batch fails between two of the stream", "a new system between two batches" };
		setup(2); loud = a; (void)open_loud(1, 1, 48000, 0); (void)open_loud(0, 1, 48000, 0);
		if (way) for (int k = 1; k <= 3; k++) {   /* its equalised parts come in further batches, heard in the last channel */
			sys->streams[1].route_dry[k] = 1.0f; sys->bus_eq_bands[k] = bands; sys->bus_eq_dry[k] = 1;
			memset(sys->bus_vol[MS_PATH_DRY][k], 0, sizeof sys->bus_vol[MS_PATH_DRY][k]); sys->bus_vol[MS_PATH_DRY][k][0][7] = 1.0f;
		}
		mix(); mix(); cellMSStreamSetFirstRead(1, b, 1 << 18); batches = 0; loud = b;
		during = way == 1 ? stop_all : way == 2 ? start_again : 0; fail_at = way == 3;
		int next = 0; uint32_t used = 0;
		const int r = way == 4 ? (int)ms_plan_period(sys, FRAMES, &next, voices, 3, staging, MS_STAGE_BYTES, &used) == 3 && next == 1 :   /* stream 1 is under way */
		              ms_signal_period(sys, FRAMES, voices, way ? 3 : 2, staging, MS_STAGE_BYTES, batch, 0); fail_at = 0;
		int good = batches >= 2 || way >= 3; good &= (r != 0) == (way >= 3);
		if (way == 0) good &= batches == 2 && fabsf(period[0] - (0.125f * 0.96f + 0.25f * 0.04f)) < 1e-4f && fabsf(period[511 * 8] - 0.25f) < 0.01f;
		if (way == 4) { setup(2); (void)open_loud(1, 1, 48000, 0); (void)open_loud(0, 1, 48000, 0); }   /* the last one's plan is not at its end */
		if (way == 4) { const uint32_t mine = ms_old_take(1); mix(); good &= mine && ms_old_free() == 30; ms_old_give(mine); }   /* and gives nothing back here */
		if (way == 2) good &= fabsf(period[511 * 8] - 2 * 0.25f * 0.96f) < 0.01f;   /* the new stream rises, over what the first batch has mixed */
		good &= ms_old_free() == 31; if (!good) printf("    %d batches, result %d, %u free, first %f\n", batches, r, (unsigned)ms_old_free(), (double)period[0]);
		if (way == 1) {   /* the period is whole, in the next one only the window of the equalised sound falls (channel 7), and then it goes on */
			good &= fabsf(period[0] - (0.125f * 0.96f + 0.25f * 0.04f)) < 1e-4f && fabsf(period[511 * 8] - 0.25f) < 0.01f; mix();
			for (int i = 0; i < FRAMES * 8; i++) if ((i % 8 == 7 ? i >= FRAMES * 8 - 8 && fabsf(period[i]) > 0.05f : period[i] != 0.0f) && good) { good = 0; printf("    paused: sample %d of channel %d is %g\n", i / 8, i % 8, (double)period[i]); }
		}
		cellMSSystemSetPause(CELL_MS_NOTPAUSED); mix();
		if (way == 1) good &= fabsf(period[0] - 0.25f) < 1e-4f;
		if (way == 3) good &= fabsf(period[0] - 0.25f * 0.04f) < 1e-4f;   /* the new sound rises */
		mix(); mix(); good &= ms_old_free() == 31 && fabsf(period[8 * 300] - 0.25f) < 1e-4f && !(sys->streams[1].old.what);
		check(good, what[way]);
	}
	free(a); free(b);
}

/* ---- the end of the data of a VAG stream whose new buffer is shorter than its place ---- */
static void last_data(void)
{
	/* SetFirstRead in mid-block: the new buffer is over at once, also where fewer samples are left than the place inside the block */
	static const int sizes[4] = { 16, 32, 292, 293 };
	int good = 1;
	for (int i = 0; i < 4; i++) {
		uint8_t *a = calloc(1, 4096), *b = calloc(1, (size_t)sizes[i]); if (!a || !b) exit(2);
		setup(1); CellMSInfo f; memset(&f, 0, sizeof f); f.SubBusGroup = CELL_MS_MASTER_BUS; f.FirstBuffer = a; f.FirstBufferSize = 4096; f.Pitch = 48000; f.numChannels = 1; f.inputType = CELL_MS_ADPCM;
		const int s = cellMSStreamOpen(); if (cellMSStreamSetInfo(s, &f) != 0) exit(2);
		sys->streams[s].dry[0][0] = 1.0f; cellMSStreamPlay(s); mix(); cellMSStreamSetFirstRead(s, b, sizes[i]);   /* 512 samples: byte 288, 8 samples inside */
		const uint64_t left = ms_adpcm_left(&sys->streams[s]); if (left != 0) { printf("    %d bytes: %llu samples left\n", sizes[i], (unsigned long long)left); good = 0; }
		mix(); good &= cellMSStreamGetStatus(s) == CELL_MS_STREAM_OFF; free(a); free(b);
	}
	check(good, "VAG: nothing is left of a new buffer that ends before the place");
}

/* ---- the planner is held between reading what the old sound is and copying it ----
 * The linker puts these in the place of two functions that the planner calls there (--wrap). */
static void (*held)(void); static int held_at, held_done;
static void hold(int at) { if (held && held_at == at) { void (*const f)(void) = held; held = 0; f(); held_done = 1; } }
int __real___ps3dk_ms_stream_effective(const ms_stream *, const ms_path *, int, int64_t, float (*)[MS_CHANNELS]);
int __wrap___ps3dk_ms_stream_effective(const ms_stream *st, const ms_path *p, int n, int64_t set, float (*out)[MS_CHANNELS]);
int __wrap___ps3dk_ms_stream_effective(const ms_stream *st, const ms_path *p, int n, int64_t set, float (*out)[MS_CHANNELS]) { hold(0); return __real___ps3dk_ms_stream_effective(st, p, n, set, out); }
uint8_t *__real___ps3dk_ms_old_at(uint32_t); uint8_t *__wrap___ps3dk_ms_old_at(uint32_t what);
uint8_t *__wrap___ps3dk_ms_old_at(uint32_t what) { hold(1); return __real___ps3dk_ms_old_at(what); }
static uint8_t *foreign; static int reopen, blocks;
/* A neighbour's copy, as good as a real one: a head that fits the stream, and a loud sound. */
static void neighbours(uint8_t *chunk, uint32_t state)
{
	const uint32_t groups = 20, bytes = blocks ? ms_adpcm_pcm_at(groups, 1) : 514 * 2;
	const ms_old head = { .state = state, .frames = 514, .phase = 0, .step = 65536, .groups = blocks ? groups : 0, .bytes = bytes, .channels = 1, .input_type = blocks ? MS_IN_ADPCM : MS_IN_PCM16_BE,
	                      .gain = { 1.0f, 1.0f, 1.0f, 1.0f } };
	memset(chunk, 0x77, MS_OLD_CHUNK); memcpy(chunk, &head, sizeof head);
	if (!blocks) return;
	ms_adpcm r; memset(&r, 0, sizeof r); r.groups = groups; r.channels = 1; r.stream = -1; memcpy(chunk + sizeof head, &r, sizeof r);
	for (uint32_t i = 0; i < groups; i++) memset(chunk + sizeof head + sizeof r + i * MS_ADPCM_BLOCK, 0, 2);   /* no filter, no shift */
}
/* the stream is closed from outside, and its neighbour takes all the room that is free */
static void taken_over(void)
{
	const uint32_t state = sys->streams[0].adpcm_state;
	cellMSStreamClose(0);
	if (reopen && !blocks) { const int t = type; if (open_loud(0, 1, 48000, 0) != 0) exit(2); type = t; }
	/* in the same format: the lock keeps other threads out here, only this test comes in (from the planner's own thread);
	 * a change of format from another thread is in libmstream-threads-host.c */
	if (reopen && blocks) {
		CellMSInfo f; memset(&f, 0, sizeof f); f.SubBusGroup = CELL_MS_MASTER_BUS; f.FirstBuffer = foreign; f.FirstBufferSize = 1 << 18; f.Pitch = 48000; f.numChannels = 1; f.inputType = CELL_MS_ADPCM;
		if (cellMSStreamOpen() != 0 || cellMSStreamSetInfo(0, &f) != 0) exit(2);
		sys->streams[0].dry[0][0] = 1.0f; cellMSStreamPlay(0);
	}
	uint32_t all = 0, one; while ((one = ms_old_take(1)) != 0) { neighbours(__real___ps3dk_ms_old_at(one), reopen ? sys->streams[0].adpcm_state : state); all |= one; }
	ms_old_give(all);
}
static void window(void)
{
	static const char *const what[2][2] = { { "closed after the planner looked", "closed while the planner copies" }, { "closed and opened again after the planner looked", "closed and opened again while the planner copies" } };
	foreign = calloc(1, 1 << 18); loud = calloc(1, 1 << 18); if (!foreign || !loud) exit(2);
	for (int i = 0; i < 1 << 18; i += 2) loud[i] = 0x20;
	for (reopen = 0; reopen < 2; reopen++) for (int at = 0; at < 2; at++) for (int v = 0; v < 2; v++) {
		blocks = v; setup(1); CellMSInfo f; memset(&f, 0, sizeof f); f.SubBusGroup = CELL_MS_MASTER_BUS; f.FirstBuffer = foreign; f.FirstBufferSize = 1 << 18; f.Pitch = 48000; f.numChannels = 1;
		f.inputType = v ? CELL_MS_ADPCM : CELL_MS_16BIT_BIG; const int s = cellMSStreamOpen(); if (cellMSStreamSetInfo(s, &f) != 0) exit(2);
		sys->streams[s].dry[0][0] = 1.0f; cellMSStreamPlay(s); mix(); mix(); cellMSStreamSetFirstRead(s, foreign, 1 << 18);
		held = taken_over; held_at = at; held_done = 0; mix(); held = 0;
		float top = 0; for (int i = 0; i < FRAMES * 8; i++) top = fmaxf(top, fabsf(period[i]));
		int good = held_done && ms_old_free() == 31 && sys->streams[0].old.what == 0 && top < 0.3f;   /* the neighbour's sound would be louder */
		if (!good) printf("    %u free, loudest %f\n", (unsigned)ms_old_free(), (double)top);
		mix(); mix();
		good &= ms_old_free() == 31 && (!reopen || fabsf(period[8 * 300] - (blocks ? 0.0f : 0.25f)) < 1e-4f) && (!reopen || (sys->streams[0].status & MS_ST_ON));
		char text[96]; snprintf(text, sizeof text, "%s: %s", v ? "VAG" : "PCM", what[reopen][at]); check(good, text);
	}
	free(foreign); free(loud);
}

/* ---- calls from another thread ---- */
#include <pthread.h>
static int go_on, renewed;
static uint8_t *two_buffers[2];
static void *caller(void *x)
{
	int s = (int)(intptr_t)x;
	for (int i = 0; __atomic_load_n(&go_on, __ATOMIC_RELAXED); i++) {
		cellMSStreamSetFirstRead(s, two_buffers[i & 1], 1 << 18); if (!(i & 7)) cellMSStreamPlay(s);
		if (renewed && !(i & 63)) {   /* at any place of a period; the number may be one that another thread has just closed */
			cellMSStreamClose(s); s = open_loud(s, 1, 48000, 0); if (s < 0) exit(2);
		}
	}
	return 0;
}
static void threads(void)
{
	two_buffers[0] = calloc(1, 1 << 18); two_buffers[1] = calloc(1, 1 << 18); loud = two_buffers[0]; if (!two_buffers[0] || !two_buffers[1]) exit(2);
	for (renewed = 0; renewed < 2; renewed++) {
	go_on = 1; setup(4); for (int i = 0; i < 4; i++) (void)open_loud(i, 1 + i % 2, 48000, 0);
	/* two threads for each stream; with Close and Open one, so that nobody closes the stream of another */
	const int many = renewed ? 4 : 8; pthread_t t[8]; for (int i = 0; i < many; i++) pthread_create(&t[i], 0, caller, (void *)(intptr_t)(renewed ? i : i / 2));
	for (int i = 0; i < 3000; i++) mix();
	__atomic_store_n(&go_on, 0, __ATOMIC_RELAXED); for (int i = 0; i < many; i++) pthread_join(t[i], 0);
	mix(); mix(); check(ms_old_free() == 31, renewed ? "four threads, each with a stream of its own, also with Close and Open: nothing stays taken" : "eight threads call for four streams while 3000 periods are mixed: nothing stays taken");
	}
	free(two_buffers[0]); free(two_buffers[1]);
}

int main(int argc, char **argv)
{
	who = argc > 1 && !strcmp(argv[1], "worker") ? WORKER : argc > 1 && !strcmp(argv[1], "effects") ? EFFECTS_WORKER : RENDERER;
	if (ms_lock_make() != 0) return 2;   /* cellMSSystemInit does this */
	make_sounds();
	rules(); run_scripts(); delays(); starts(); envelopes(); pool(); spans(); ways_out(); last_data(); window(); threads();
	free(memory);
	printf("libmstream-play: %d failures\n", failures);
	return failures != 0;
}
