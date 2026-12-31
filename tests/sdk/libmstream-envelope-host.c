/* What changes the gain of a stream that plays: cellMSEnvSetup, KEYOFF and cellMSStreamSetEnvBypass, alone, together and with
 * Play, SetFirstRead, a pause and a Stop, in libmstream (host).  Measured on the platform's library: the sound crosses over in
 * the next period.  The old envelope goes on, with the release it had, and falls; the new one rises.
 * One difference is wanted: after cellMSEnvSetup the platform keeps the new side silent for its first 128 samples, which makes
 * a step.  Here it rises from the first one, so those samples are not compared with the platform's; each case says how many.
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
#include "ms_fx_plan.h"
#include "worker.h"

int cellAudioOutGetState(uint32_t a, uint32_t b, CellAudioOutState *c) { (void)a; (void)b; (void)c; return -1; }
static int failures;
static void check(int good, const char *what) { printf("  %s %s\n", good ? "PASS" : "FAIL", what); failures += !good; }

enum { FRAMES = MS_PERIOD_FRAMES, LAST = 26, SAMPLES = 2 * LAST * FRAMES / 28 * 28 };
static ms_system *const sys = &ms_sys;
static void *memory;
static int worker;
static uint32_t room;
static ms_voice voices[MS_JOB_MAX_VOICES] __attribute__((aligned(128)));
static uint8_t staging[MS_STAGE_BYTES] __attribute__((aligned(128)));
static float period[FRAMES * MS_CHANNELS] __attribute__((aligned(128)));
static int batches, ended; static uint32_t taken;   /* voices of the last batch */
static void (*during)(void);
static int batch(void *ctx, uint32_t count, uint32_t staged, int which, int final)
{
	(void)ctx; batches++; taken = count;
	if (during) { void (*const f)(void) = during; during = 0; f(); }
	if (!worker) { ms_adpcm_batch(voices, count, staging); ms_render_period(voices, count, staging, period, FRAMES, which); return 0; }
	static ms_job job __attribute__((aligned(128)));
	static ms_done done __attribute__((aligned(128)));
	memset(&job, 0, sizeof job); done.seq = 0;
	job.voices_ea = (uint64_t)(uintptr_t)voices; job.staging_ea = (uint64_t)(uintptr_t)staging; job.period_ea = (uint64_t)(uintptr_t)period;
	job.done_ea = (uint64_t)(uintptr_t)&done; job.count = count; job.staging_bytes = staged;
	job.frames = FRAMES; job.batch = (uint32_t)which; job.final = (uint32_t)final; job.seq = 7; job.cmd = MS_JOB_CMD_RUN;
	const char *const wrong = worker_run(&job, 0);
	if (wrong) { printf("    worker: %s\n", wrong); failures++; }
	return 0;
}
static void mix(void)
{
	ms_signal_period(sys, FRAMES, voices, room, staging, MS_STAGE_BYTES, batch, 0);
	cellMSSystemGenerateCallbacks();
}
static void setup(int streams)
{
	const ms_config c = { streams, 3, 0, 0 };
	free(memory); memory = malloc((size_t)ms_needed_size(&c, 0));
	if (!memory || ms_system_init(sys, memory, &c) != 0) { printf("setup\n"); exit(2); }
	ms_sys_live = 1;
	for (int b = 0; b <= 3; b++) for (int i = 0; i < MS_CHANNELS; i++) sys->bus_vol[MS_PATH_DRY][b][i][i] = 1.0f;
}
static void told(int s, void *user, int type, void *buffer, int size) { (void)s; (void)user; (void)buffer; (void)size; ended += type == CELL_MS_CALLBACK_FINISHSTREAM; }

/* ---- the sounds ---- */
enum { LEVEL, NOISE, VAG };
static int16_t *sound[3];
static void sounds(void)
{
	for (int i = 0; i < 3; i++) if (!(sound[i] = malloc(SAMPLES * 2))) exit(2);
	unsigned r = 7;
	for (int i = 0; i < SAMPLES; i++) {
		r = r * 1103515245u + 12345u; const int v = (int)(r >> 16 & 0x3FFF) - 0x2000; uint8_t *const l = (uint8_t *)&sound[LEVEL][i], *const n = (uint8_t *)&sound[NOISE][i];
		l[0] = 0x40; l[1] = 0; n[0] = (uint8_t)((unsigned)v >> 8); n[1] = (uint8_t)v;
	}
	uint8_t *const q = (uint8_t *)sound[VAG];
	for (int b = 0; b < SAMPLES / 28; b++) for (int i = 0; i < 16; i++) { r = r * 1103515245u + 12345u; q[16 * b + i] = i == 0 ? (uint8_t)((1 + b % 4) << 4 | 7) : i == 1 ? 0 : (uint8_t)(r >> 16); }
}

/* ---- the envelopes and the scripts of the measurement ---- */
/* A number is the gap before that period; then Y Play, F SetFirstRead with the same sound, P and U pause on and off, S Stop, K KEYOFF, B and b bypass on
 * and off; E the first envelope again (0 ms .2, 60 ms 1, ReleaseRate 100), N another one (0 ms .9, 50 ms .4, 100), Z that one with
 * ReleaseRate 0, L that one with 40. */
static int is_setup(int c) { return c == 'E' || c == 'N' || c == 'Z' || c == 'L'; }
static double rate_of(int which) { return which == 'Z' ? 0 : which == 'L' ? 40 : 100; }
static double shape(int which, int at)
{
	const double x = at / 48.0, end = which == 'E' ? 60 : 50, a = which == 'E' ? 0.2 : 0.9, b = which == 'E' ? 1.0 : 0.4;
	return x < end ? a + (b - a) * x / end : b;
}
static void call_one(int s, int c, int type)
{
	if (is_setup(c)) {
		CellMSEnvelope e; memset(&e, 0, sizeof e);
		e.NumPoints = 3; e.Point[0].Y = c == 'E' ? 0.2f : 0.9f; e.Point[1].X = c == 'E' ? 60 : 50; e.Point[1].Y = e.Point[2].Y = c == 'E' ? 1.0f : 0.4f; e.Point[2].X = 3000;
		e.ReleaseRate = (unsigned)rate_of(c); e.LoopStart = CELL_MS_ENVELOPE_NO_LOOP; e.Type = CELL_MS_ENVELOPE_LIN;
		if (cellMSEnvSetup(s, &e) != 0) exit(2);
	}
	else if (c == 'Y') cellMSStreamPlay(s); else if (c == 'F') cellMSStreamSetFirstRead(s, sound[type], SAMPLES * 2);
	else if (c == 'P' || c == 'U') cellMSCoreSetPause(s, c == 'P' ? CELL_MS_PAUSED : CELL_MS_NOTPAUSED);
	else if (c == 'B' || c == 'b') cellMSStreamSetEnvBypass(s, c == 'B' ? CELL_MS_BYPASSED : CELL_MS_NOTBYPASSED);
	else cellMSCoreStop(s, c == 'K' ? CELL_MS_KEYOFF : CELL_MS_STOP);
}

/* The rule, calculated on its own: `now` is what the program has set, `before` what sounded, going on as it was. */
typedef struct { int which, time, releasing, bypass, on; double left; } voice;
typedef struct { voice now, before; int paused, stop, over, held, ends; } model;   /* held: it ended in a pause */
static double gain_of(const voice *v, int block)
{
	if (!v->on) return 0;
	double left = 1;
	if (v->releasing) { const double r = rate_of(v->which); left = r > 0 ? fmax(0, v->left - (block + 1) * 128 / 48.0 / r) : 0; }
	return v->bypass ? 1 : shape(v->which, v->time + 128 * block) * left;
}
static void model_call(model *m, int c)
{
	voice *const v = &m->now;
	if (is_setup(c)) { v->which = c; v->time = 0; v->left = 1; }
	if (c == 'Y') { v->on = 1; v->releasing = 0; v->time = 0; m->paused = 0; m->stop = 0; m->over = 0; }
	if (c == 'P' || c == 'U') m->paused = c == 'P';
	if (c == 'B' || c == 'b') v->bypass = c == 'B';
	if (c == 'S' || (c == 'K' && rate_of(v->which) == 0)) m->stop = 1;
	if (c == 'K' && rate_of(v->which) > 0 && !v->releasing) { v->releasing = 1; v->left = 1; }
}
/* what each sample of the next period is multiplied with */
static void model_period(model *m, double *g)
{
	voice up = m->now, *const v = &m->now;
	if (v->on && v->releasing && v->bypass && !m->paused) m->stop = 1;
	if (m->paused || m->stop || m->over) up.on = 0;
	for (int i = 0; i < FRAMES; i++) {
		const double down = 0.04 + 0.92 * (1 + cos(M_PI * i / 512)) / 2;
		g[i] = down * gain_of(&m->before, i / 128) + (1 - down) * gain_of(&up, i / 128);
	}
	if (!m->paused && !m->over) {
		v->time += FRAMES;
		if (v->releasing) { const double r = rate_of(v->which); v->left = r > 0 ? fmax(0, v->left - FRAMES / 48.0 / r) : 0; }
		if (m->stop || (v->releasing && v->left < 1e-9)) { m->ends += !m->over; m->over = 1; v->on = 0; v->releasing = 0; }
	}
	if (m->stop) { m->ends += !m->over; m->held = m->paused; m->over = 1; v->on = 0; m->stop = 0; }
	m->before = *v; if (m->paused || m->over) m->before.on = 0;
}

/* ---- the platform's samples in the period where it turns: 0 64 127 128 192 255 256 320 383 384 448 511; `silent`: not compared before 128 ---- */
static const int places[12] = { 0, 64, 127, 128, 192, 255, 256, 320, 383, 384, 448, 511 };
static const struct { const char *calls; int turn, silent; float at[12]; } measured[] = {
	{ "0Y3N", 3, 1, { .6016, .5796, .5185, .6991, .7306, .7672, .7722, .7984, .8204, .8048, .8135, .8166 } },
	{ "0Y12N", 12, 1, { .9601, .9250, .8272, .9779, .9590, .9370, .9234, .8964, .8737, .8515, .8336, .8271 } },
	{ "0Y3E", 3, 1, { .6014, .5794, .5186, .5875, .5238, .4503, .4842, .4091, .3467, .3810, .3385, .3239 } },
	{ "0Y3Z", 3, 1, { .6016, .5796, .5185, .6991, .7306, .7672, .7722, .7984, .8204, .8048, .8135, .8166 } },
	{ "0YN", 0, 1, { .0001, .0001, .0001, .1527, .2830, .4341, .4234, .5724, .6970, .6768, .7585, .7871 } },
	{ "0Y3EN", 3, 1, { .6016, .5796, .5185, .6991, .7306, .7672, .7722, .7984, .8204, .8048, .8135, .8166 } },
	{ "0Y3NE", 3, 1, { .6014, .5794, .5186, .5875, .5238, .4503, .4842, .4091, .3467, .3810, .3385, .3239 } },
	{ "0Y3N4E", 4, 1, { .7615, .7338, .6563, .6738, .5946, .5027, .5055, .4230, .3540, .3777, .3371, .3230 } },
	{ "0Y3K", 3, 0, { .6259, .6253, .6239, .6559, .6506, .6448, .6697, .6599, .6520, .6686, .6608, .6584 } },
	{ "0Y12K", 12, 0, { .9990, .9981, .9953, .9908, .9828, .9734, .9601, .9460, .9341, .9120, .9014, .8975 } },
	{ "0Y8K10Z", 10, 1, { .7297, .7031, .6286, .6053, .4958, .3687, .3534, .2290, .1248, .1189, .0511, .0271 } },
	{ "0Y8KZ", 8, 1, { .9600, .9250, .8273, .8253, .6760, .5028, .5000, .3240, .1767, .1747, .0750, .0400 } },
	{ "0Y8ZK", 8, 1, { .9600, .9250, .8273, .8253, .6760, .5028, .5000, .3240, .1767, .1747, .0750, .0400 } },
	{ "0Y8K10Z13K", 10, 1, { .7297, .7031, .6286, .6053, .4958, .3687, .3534, .2290, .1248, .1189, .0511, .0271 } },
	{ "0Y8K10ZY", 10, 1, { .7297, .7031, .6286, .7579, .7788, .8028, .7768, .8014, .8218, .7957, .8096, .8143 } },
	{ "0Y8K10Z13N", 10, 1, { .7297, .7031, .6286, .6053, .4958, .3687, .3534, .2290, .1248, .1189, .0511, .0271 } },
	{ "0Y8K10N", 10, 1, { .7298, .7032, .6285, .7498, .7638, .7796, .7430, .7557, .7660, .7235, .7288, .7302 } },
	{ "0Y8K10L", 10, 1, { .7299, .7032, .6285, .7377, .7412, .7448, .6923, .6871, .6823, .6153, .6075, .6042 } },
	{ "0Y8KN", 8, 1, { .9601, .9251, .8272, .9698, .9440, .9138, .8896, .8507, .8179, .7794, .7527, .7431 } },
	{ "0Y8NK", 8, 1, { .9601, .9251, .8272, .9698, .9440, .9138, .8896, .8507, .8179, .7794, .7527, .7431 } },
	{ "0Y3P6N9U", 9, 1, { .0001, .0001, .0001, .1527, .2830, .4341, .4234, .5724, .6970, .6768, .7585, .7871 } },
	{ "0Y3PN9U", 3, 1, { .6015, .5796, .5185, .5464, .4476, .3331, .3488, .2260, .1234, .1280, .0549, .0294 } },
	{ "0Y3NP9U", 3, 1, { .6015, .5796, .5185, .5464, .4476, .3331, .3488, .2260, .1234, .1280, .0549, .0294 } },
	{ "0Y3P9NU", 9, 1, { .0001, .0001, .0001, .1527, .2830, .4341, .4234, .5724, .6970, .6768, .7585, .7871 } },
	{ "0Y3P9UN", 9, 1, { .0001, .0001, .0001, .1527, .2830, .4341, .4234, .5724, .6970, .6768, .7585, .7871 } },
	{ "0Y3P6K9U", 9, 0, { .0244, .0457, .1054, .1095, .2031, .3117, .3209, .4340, .5285, .5406, .6059, .6289 } },
	{ "0Y8K10P12N14U", 14, 1, { .0001, .0001, -0.0001, .1446, .2679, .4109, .3896, .5267, .6412, .6046, .6777, .7031 } },
	{ "0Y8K10P12Z14U", 14, 1, { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 } },
	{ "0Y3NF", 3, 1, { .6016, .5796, .5185, .6991, .7306, .7672, .7722, .7984, .8204, .8048, .8135, .8166 } },
	{ "0Y3B6b", 3, 0, { .6415, .6546, .6913, .7211, .7715, .8303, .8488, .9020, .9467, .9533, .9799, .9894 } },
	{ "0Y3B5N8b", 8, 0, { .9833, .9686, .9274, .9220, .8554, .7779, .7634, .6801, .6102, .5874, .5376, .5199 } },
	{ "0Y3NS", 3, 1, { .6015, .5796, .5185, .5464, .4476, .3331, .3488, .2260, .1234, .1280, .0549, .0294 } },
	/* A release under the bypass is a Stop (measured).  On the platform the sound of these fades out one period later, when the
	 * stream already reads OFF; here in the period of the end, as after every Stop, so only the rule is compared. */
	{ "0Y3B5K", -1, 0, { 0 } }, { "0Y3K5B", -1, 0, { 0 } }, { "0Y3BK", -1, 0, { 0 } }, { "0Y3KB", -1, 0, { 0 } }, { "0Y3K5B7b", -1, 0, { 0 } }, { "0Y3B5K7N", -1, 0, { 0 } },
	{ "0Y3K5Bb", -1, 0, { 0 } }, { "0Y3B5Kb", -1, 0, { 0 } }, { "0Y3B5KY", -1, 0, { 0 } }, { "0Y3B5K9Y", -1, 0, { 0 } }, { "0Y3Z5B7K", -1, 0, { 0 } }, { "0Y3B5S", -1, 0, { 0 } }, { "0Y3B5KF", -1, 0, { 0 } },
	/* and in a pause: the release waits, and the stream ends in the first period after it */
	{ "0Y3B5P7K10U", -1, 0, { 0 } }, { "0Y3K5P7B10U", -1, 0, { 0 } }, { "0Y3B5KP10U", -1, 0, { 0 } }, { "0Y3B5PK10U", -1, 0, { 0 } }, { "0Y3K5P7B8b10U", -1, 0, { 0 } }, { "0Y3B5P8U", -1, 0, { 0 } }, { "0Y3P6S", -1, 0, { 0 } },
};
static int stream(int type, int pitch, int equalised)
{
	static float ones[512] __attribute__((aligned(16)));
	CellMSInfo f; memset(&f, 0, sizeof f);
	f.SubBusGroup = CELL_MS_MASTER_BUS; f.FirstBuffer = sound[type]; f.FirstBufferSize = type == VAG ? SAMPLES / 28 * 16 : SAMPLES * 2; f.Pitch = pitch; f.numChannels = 1;
	f.inputType = type == VAG ? CELL_MS_ADPCM : CELL_MS_16BIT_BIG;
	const int s = cellMSStreamOpen(); if (cellMSStreamSetInfo(s, &f) != 0) exit(2);
	cellMSStreamSetCallbackFunc(s, told); cellMSCoreSetVolume1(s, CELL_MS_DRY, CELL_MS_SPEAKER_FL, CELL_MS_CHANNEL_0, 1.0f);
	if (equalised) { for (int i = 0; i < 512; i++) ones[i] = 1.0f; cellMSCoreSetEQ(s, ones); cellMSCoreSetEQEnable(s, CELL_MS_DRY, 1); }
	return s;
}
static void calls_at(int s, const char *calls, int t, int type, model *m)
{
	int gap = -1;
	for (const char *c = calls; *c; c++) {
		if (*c >= '0' && *c <= '9') { gap = (int)strtol(c, (char **)&c, 10); c--; continue; }
		if (gap != t) continue;
		call_one(s, *c, type); if (m) model_call(m, *c);
	}
}
static void scripts(int type, int pitch, int equalised, const char *name)
{
	const int count = (int)(sizeof measured / sizeof measured[0]);
	for (int k = 0; k < count; k++) {
		const char *const calls = measured[k].calls; if (type == VAG && strchr(calls, 'F')) continue;   /* its place is one of blocks: libmstream-play-test.sh */
		/* the same sound without an envelope, to be multiplied; its position stands in a pause as well */
		static float plain[LAST][FRAMES]; char bare[40]; int n = 0; for (const char *c = calls; *c; c++) if (!strchr("ENZLKBbSPU", *c)) bare[n++] = *c;
		bare[n] = 0; const int moved = strchr(calls, 'P') || (strchr(calls + 2, 'Y') && type != LEVEL);   /* another place in the sound: only a level can be compared */
		if (moved && type != LEVEL) continue;
		setup(1); int s = stream(type, pitch, 0); for (int t = 0; t < LAST; t++) { calls_at(s, bare, t, type, 0); mix(); for (int i = 0; i < FRAMES; i++) plain[t][i] = period[8 * i]; }
		if (type == LEVEL) for (int t = 0; t < LAST; t++) for (int i = 0; i < FRAMES; i++) plain[t][i] = 0.5f;
		else for (int i = 0; i < FRAMES; i++) plain[0][i] /= (float)(1 - (0.04 + 0.92 * (1 + cos(M_PI * i / 512)) / 2));   /* it rises by itself */
		setup(1); s = stream(type, pitch, equalised); call_one(s, 'E', type); ended = 0;
		model m; memset(&m, 0, sizeof m); model_call(&m, 'E'); double worst = 0, platform = 0, step = 0, last = 0; int where = 0, status = 1, compared = 0, finite = 1;
		for (int t = 0; t < LAST; t++) {
			calls_at(s, calls, t, type, &m); mix(); double g[FRAMES]; model_period(&m, g);
			for (int i = 0; i < FRAMES; i++) {
				finite &= isfinite(period[8 * i]) != 0;   /* no comparison below would see it */
				const double e = fabs((double)period[8 * i] - (double)plain[t][i] * g[i]); if (e > worst) { worst = e; where = t * FRAMES + i; }
				if (type == LEVEL && (t || i)) step = fmax(step, fabs((double)period[8 * i] - last) * 2);
				last = (double)period[8 * i];
			}
			status &= (cellMSStreamGetStatus(s) == CELL_MS_STREAM_OFF) == m.over;
			if (m.over) status &= (cellMSStreamGetCurrentEnv(s) != 0.0f) == m.held;   /* measured: after a Stop in a pause the last value stays */
			if (type == LEVEL && t == measured[k].turn) for (int i = 0; i < 12; i++) {
				if (measured[k].silent && places[i] < 128) continue;
				compared++;
				platform = fmax(platform, fabs((double)period[8 * places[i]] * 2 - (double)measured[k].at[i]));
			}
		}
		char text[200]; const double enough = equalised ? 4e-4 : 1e-4;
		if (worst > enough) printf("    %.5f from the rule in period %d, sample %d\n", worst, where / FRAMES, where % FRAMES);
		if (platform > 1e-3) printf("    %.4f from the platform in period %d\n", platform, measured[k].turn);
		if (step > 0.08) printf("    a step of %.3f\n", step);
		if (!finite) printf("    FAIL not a number\n");
		if (!status || ended != m.ends) printf("    status or value wrong, or %d ends told\n", ended);
		if (type == LEVEL && measured[k].turn < 0) snprintf(text, sizeof text, "%s: %s (every sample against the rule, not the platform's)", name, calls);
		else if (type == LEVEL) snprintf(text, sizeof text, "%s: %s (every sample against the rule, %d of the turning period against the platform%s)", name, calls, compared, compared < 12 ? ", none of its first 128" : "");
		else snprintf(text, sizeof text, "%s: %s (every sample against the rule)", name, calls);
		check(finite && worst <= enough && platform <= 1e-3 && step <= 0.08 && status && ended == m.ends, text);
	}
}

/* ---- between two batches of a period: the call is for the next one, as after the period ---- */
static const char *late; static void late_call(void) { for (const char *c = late; *c; c++) call_one(0, *c, LEVEL); }
static void between(void)
{
	static float factors[512] __attribute__((aligned(16))); for (int i = 0; i < 512; i++) factors[i] = 0.5f;
	static const char *const all[] = { "N", "Z", "K", "NK", "KN", "KZ", "B", "BK", "KB", "KBY", "EN", "NS", "NP", "NY", "YN" }; enum { AFTER = 6 }; static float with[AFTER][FRAMES * MS_CHANNELS];
	for (unsigned k = 0; k < sizeof all / sizeof all[0]; k++) for (int released = 0; released < 3; released++) {
		int differs = -1, split = 0, finite = 1; double step = 0; late = all[k];
		for (int after = 0; after < 2; after++) {
			const ms_config c = { 1, 3, 0, CELL_MS_ROUTABLE_STREAMS_FLAG }; setup(1); free(memory); memory = malloc((size_t)ms_needed_size(&c, 0)); if (!memory || ms_system_init(sys, memory, &c) != 0) exit(2);
			for (int b = 0; b <= 3; b++) for (int i = 0; i < MS_CHANNELS; i++) sys->bus_vol[MS_PATH_DRY][b][i][i] = 1.0f;
			const int s = stream(LEVEL, 48000, 0); call_one(s, 'E', LEVEL);
			for (int b = 1; b <= 3; b++) { cellMSStreamSetRoutingDry(s, b | CELL_MS_BUS_FLAG, 0.1f * (float)b); factors[b] = 0.3f; cellMSCoreSetEQ(b | CELL_MS_BUS_FLAG, factors); cellMSCoreSetEQEnable(b | CELL_MS_BUS_FLAG, CELL_MS_DRY, 1); }
			cellMSStreamPlay(s); room = 2; mix(); mix(); if (released) cellMSCoreStop(s, CELL_MS_KEYOFF); mix();
			if (released == 2) { cellMSStreamPlay(s); mix(); mix(); }
			float last = 0;
			for (int t = 0; t < AFTER; t++) {
				batches = 0; if (!t && !after) during = late_call;
				mix(); if (!t) { split = batches; if (after) late_call(); }
				if (!after) memcpy(with[t], period, sizeof period); else if (differs < 0 && memcmp(with[t], period, sizeof period) != 0) differs = t;
				for (int i = 0; i < FRAMES; i++) { finite &= isfinite(period[8 * i]) != 0; if (t || i) step = fmax(step, fabs((double)period[8 * i] - (double)last)); last = period[8 * i]; }
			}
		}
		room = MS_JOB_MAX_VOICES;
		if (split < 2) printf("    only %d batches\n", split);
		if (differs >= 0) printf("    differs in period %d\n", differs);
		if (step > 0.08) printf("    a step of %.3f\n", step);
		char text[120]; snprintf(text, sizeof text, "between two batches%s: %s", released == 2 ? ", after a release that Play has ended" : released ? ", under a release" : "", late); check(finite && split >= 2 && differs < 0 && step <= 0.08, text);
	}
}

/* measured: the last value stays when the data runs out; 0 comes with a Stop and with the end of a release (scripts) */
static void data_ends(void)
{
	for (int bypassed = 0; bypassed < 2; bypassed++) {
		setup(1); const int s = stream(LEVEL, 48000, 0); call_one(s, 'E', LEVEL); cellMSStreamSetFirstRead(s, sound[LEVEL], 6000); if (bypassed) call_one(s, 'B', LEVEL); cellMSStreamPlay(s);
		for (int t = 0; t < 8; t++) mix();
		check(cellMSStreamGetStatus(s) == CELL_MS_STREAM_OFF && fabsf(cellMSStreamGetCurrentEnv(s) - 1.0f) < 1e-5f, bypassed ? "the data runs out under the bypass: the last value stays" : "the data runs out: the last value stays");
	}
}

/* measured: a closed stream keeps its value and the call sets no error; one that was never opened reads 0 */
static int reads(int s, float value) { const float v = cellMSStreamGetCurrentEnv(s); return cellMSSystemGetLastError() == 0 && fabsf(v - value) < 1e-5f; }
static void closed(void)
{
	setup(3); const int s = cellMSStreamOpen(), r = stream(LEVEL, 48000, 0);
	CellMSInfo f; memset(&f, 0, sizeof f);
	f.SubBusGroup = CELL_MS_MASTER_BUS; f.FirstBuffer = sound[LEVEL]; f.FirstBufferSize = 6000; f.Pitch = 48000; f.numChannels = 1; f.inputType = CELL_MS_16BIT_BIG; f.flags = CELL_MS_STREAM_AUTOCLOSE;
	if (cellMSStreamSetInfo(s, &f) != 0) { printf("closed: no stream\n"); exit(2); }
	call_one(s, 'E', LEVEL); call_one(r, 'E', LEVEL); cellMSStreamPlay(s); cellMSStreamPlay(r);
	for (int t = 0; t < 8; t++) mix();
	check(cellMSStreamGetStatus(s) == CELL_MS_STREAM_CLOSED && reads(s, 1.0f), "after AUTOCLOSE: the last value, no error");
	cellMSCoreStop(r, CELL_MS_STOP); mix(); cellMSStreamClose(r);
	check(cellMSStreamGetStatus(r) == CELL_MS_STREAM_CLOSED && reads(r, 0.0f), "after a stop and Close: 0, no error");
	check(cellMSStreamGetStatus(2) == CELL_MS_STREAM_CLOSED && reads(2, 0.0f), "never opened: 0, no error");
	const int plain = cellMSStreamOpen(); cellMSStreamClose(plain); check(reads(plain, 1.0f), "closed, and it never had an envelope: 1, no error");
	const int again = cellMSStreamOpen(); check(again == 0 && reads(again, 1.0f), "open again without an envelope: 1");
	int refused = 1; const int no[] = { -1, 3, 99 };
	for (int i = 0; i < 3; i++) refused &= cellMSStreamGetCurrentEnv(no[i]) == 0.0f && cellMSSystemGetLastError() == CELL_MS_ERROR_INVAL;
	check(refused, "a number that is no stream: refused");
}

/* a sound that goes on as it was takes one voice, and two only in the period where it turns */
static void voices_taken(void)
{
	static const char *const calls = "0Y3N6B9b12K"; int good = 1;
	setup(1); const int s = stream(NOISE, 48000, 0); call_one(s, 'E', NOISE);
	for (int t = 0; t < 14; t++) {
		calls_at(s, calls, t, NOISE, 0); mix(); const uint32_t want = t == 3 || t == 6 || t == 9 || t == 12 ? 2 : 1;
		if (taken != want) { good = 0; printf("    %u voices in period %d\n", (unsigned)taken, t); }
	}
	check(good, "two voices only where the sound turns");
}

int main(int argc, char **argv)
{
	setvbuf(stdout, 0, _IOLBF, 0); worker = argc > 1 && !strcmp(argv[1], "worker"); room = MS_JOB_MAX_VOICES; sounds();
	scripts(LEVEL, 48000, 0, "a level"); scripts(NOISE, 48000, 0, "PCM"); scripts(NOISE, 44100, 0, "PCM, 44100 Hz"); scripts(VAG, 48000, 0, "VAG"); scripts(VAG, 44100, 0, "VAG, 44100 Hz");
	scripts(LEVEL, 48000, 1, "equalised");
	between(); data_ends(); closed(); voices_taken();
	free(memory); for (int i = 0; i < 3; i++) free(sound[i]);
	printf("%d failures\n", failures); return failures != 0;
}
