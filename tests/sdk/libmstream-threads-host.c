/* Calls from another thread while a period is planned, in libmstream (host).  The platform allows every call beside
 * cellMSSystemSignalSPU, so nothing of such a call may be lost, and nothing of it may be seen half done.
 *  - at a fixed place: the planner is held there, a second thread makes the call, and the planner goes on as soon as that
 *    thread has tried to enter: it stands at the lock, or, when there is none, the call is over
 *  - at any place: threads that call all the time, under the address sanitizer
 *  - between two batches of one period: every call that changes something.  A setting is for the next period, so the
 *    sound is the same as with the call after the period; and nothing is read that the program has taken back
 * Prints one line per check and exits 1 when one fails. */
#include <math.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/timer.h>
#include <cell/cell_audio_out.h>
#include <cell/mstream.h>
#include "ms_api.h"
#include "ms_mix.h"
#include "ms_job.h"
#include "ms_adpcm.h"
#include "ms_lock.h"

int cellAudioOutGetState(uint32_t a, uint32_t b, CellAudioOutState *c) { (void)a; (void)b; (void)c; return -1; }
static int failures;
static void check(int good, const char *what) { printf("  %s %s\n", good ? "PASS" : "FAIL", what); failures += !good; }

enum { FRAMES = MS_PERIOD_FRAMES, BYTES = 1 << 16 };
static ms_system *const sys = &ms_sys;
static void *memory;
static ms_voice voices[MS_JOB_MAX_VOICES] __attribute__((aligned(128)));
static uint8_t staging[MS_STAGE_BYTES] __attribute__((aligned(128)));
static float period[FRAMES * MS_CHANNELS] __attribute__((aligned(128)));
static uint8_t *quarter, *quiet_vag;   /* PCM of 0.25, and a VAG of silence */

/* ---- what the lock is asked for: the linker puts these in front of it (--wrap) ---- */
extern __thread int host_lock_depth;
static pthread_t second; static int second_runs, tried;
void __real___ps3dk_ms_lock(void); void __wrap___ps3dk_ms_lock(void);
void __wrap___ps3dk_ms_lock(void)
{
	if (__atomic_load_n(&second_runs, __ATOMIC_ACQUIRE) && pthread_equal(pthread_self(), second)) __atomic_store_n(&tried, 1, __ATOMIC_RELEASE);
	__real___ps3dk_ms_lock();
}

/* ---- one call from a second thread, at a fixed place in the planner ---- */
static void (*call)(void); static int place, held;
static void *second_thread(void *x)
{
	(void)x;
	while (!__atomic_load_n(&second_runs, __ATOMIC_ACQUIRE)) sched_yield();
	call(); __atomic_store_n(&tried, 1, __ATOMIC_RELEASE);
	return 0;
}
static void hold(int at)
{
	if (!call || held || at != place || (second_runs && pthread_equal(pthread_self(), second))) return;
	if (!host_lock_depth) { printf("  FAIL the planner holds the lock where it reads and changes a stream\n"); failures++; }
	held = 1; tried = 0; second_runs = 0;
	if (pthread_create(&second, 0, second_thread, 0) != 0) exit(2);
	__atomic_store_n(&second_runs, 1, __ATOMIC_RELEASE);
	while (!__atomic_load_n(&tried, __ATOMIC_ACQUIRE)) sched_yield();
}
enum { AT_VOLUMES, AT_FINISH };
int __real___ps3dk_ms_stream_effective(const ms_stream *, const ms_path *, int, int64_t, float (*)[MS_CHANNELS]);
int __wrap___ps3dk_ms_stream_effective(const ms_stream *st, const ms_path *p, int n, int64_t set, float (*out)[MS_CHANNELS]);
int __wrap___ps3dk_ms_stream_effective(const ms_stream *st, const ms_path *p, int n, int64_t set, float (*out)[MS_CHANNELS]) { hold(AT_VOLUMES); return __real___ps3dk_ms_stream_effective(st, p, n, set, out); }
void __real___ps3dk_ms_stream_finish(ms_system *, int); void __wrap___ps3dk_ms_stream_finish(ms_system *y, int s);
void __wrap___ps3dk_ms_stream_finish(ms_system *y, int s) { hold(AT_FINISH); __real___ps3dk_ms_stream_finish(y, s); }

static void (*during)(void);   /* a call while the SPU works */
static int batches, refuse;
static uint32_t room = MS_JOB_MAX_VOICES;
static int batch(void *ctx, uint32_t count, uint32_t staged, int which, int final)
{
	(void)ctx; (void)staged; batches++;
	if (during) { void (*const f)(void) = during; during = 0; if (room < MS_JOB_MAX_VOICES && final) { printf("  FAIL the period has one batch only\n"); failures++; } f(); }
	if (refuse) { refuse = 0; return -1; }
	if (host_lock_depth) { printf("    the lock is held over the work of the SPU\n"); failures++; }
	ms_adpcm_batch(voices, count, staging); ms_render_period(voices, count, staging, period, FRAMES, which); return 0;
}
static void mix(void) { ms_signal_period(sys, FRAMES, voices, room, staging, MS_STAGE_BYTES, batch, 0); cellMSSystemGenerateCallbacks(); }
static int between;   /* the control: the same calls after the period */
static void mix_held(int at, void (*f)(void)) { if (between) { mix(); f(); return; } place = at; call = f; held = 0; mix(); if (held) pthread_join(second, 0); call = 0; second_runs = 0; if (!held) { printf("    the planner did not come by\n"); failures++; } }
static int pages_wanted, flags_wanted;
static void setup(int streams)
{
	const ms_config c = { streams, 3, pages_wanted, flags_wanted };
	free(memory); memory = malloc((size_t)ms_needed_size(&c, 0));
	if (!memory || ms_system_init(sys, memory, &c) != 0) exit(2);
	ms_sys_live = 1;
	for (int b = 0; b <= 3; b++) for (int i = 0; i < MS_CHANNELS; i++) sys->bus_vol[MS_PATH_DRY][b][i][i] = 1.0f;
}
static int open_with(const void *data, int bytes, int type)
{
	CellMSInfo f; memset(&f, 0, sizeof f); f.SubBusGroup = CELL_MS_MASTER_BUS; f.FirstBuffer = (void *)(uintptr_t)data; f.FirstBufferSize = bytes; f.SecondBuffer = f.FirstBuffer; f.SecondBufferSize = bytes;
	f.Pitch = 48000; f.numChannels = 1; f.inputType = type;
	const int s = cellMSStreamOpen(); if (s < 0) return s;
	if (cellMSStreamSetInfo(s, &f) != 0) { printf("    the stream %d just opened is refused by SetInfo: status %d\n", s, cellMSStreamGetStatus(s)); return -2; }
	const float one = 1.0f; float m[64] = { 0 }; m[0] = one; cellMSCoreSetVolume64(s, CELL_MS_DRY, m);
	cellMSStreamPlay(s); return s;
}
static float loudest(void) { float top = 0; for (int i = 0; i < FRAMES * MS_CHANNELS; i++) top = fmaxf(top, fabsf(period[i])); return top; }

static void do_close(void) { cellMSStreamClose(0); }
static void do_play(void) { cellMSStreamPlay(0); }
static void do_pause(void) { cellMSCoreSetPause(0, CELL_MS_PAUSED); }
static int next_type;
static void do_other(void) { cellMSStreamClose(0); if (open_with(next_type == CELL_MS_ADPCM ? quiet_vag : quarter, BYTES, next_type) != 0) exit(2); }
static void places(void)
{
	setup(1); (void)open_with(quarter, BYTES, CELL_MS_16BIT_BIG); mix(); mix(); cellMSCoreStop(0, CELL_MS_STOP); mix_held(AT_FINISH, do_close);
	check(cellMSStreamGetStatus(0) == CELL_MS_STREAM_CLOSED, "Close while a stopped stream ends: it stays closed");
	int s = cellMSStreamOpen(); check(s == 0, "  and its number is free again");
	setup(1); (void)open_with(quarter, BYTES, CELL_MS_16BIT_BIG); mix(); mix(); cellMSCoreStop(0, CELL_MS_STOP); mix_held(AT_FINISH, do_play);
	mix(); mix(); check((cellMSStreamGetStatus(0) & CELL_MS_STREAM_ON) && fabsf(loudest() - 0.25f) < 1e-3f, "Play while a stopped stream ends: it plays");
	setup(1); (void)open_with(quarter, BYTES, CELL_MS_16BIT_BIG); mix(); mix(); mix_held(AT_VOLUMES, do_pause);
	const float at_call = period[8 * (FRAMES - 1)]; mix(); printf("    the period of the call ends at %.3f; the next one: %.3f %.3f %.3f\n", (double)at_call, (double)period[0], (double)period[8 * 256], (double)period[8 * (FRAMES - 1)]);
	check(period[0] > 0.2f && fabsf(period[8 * (FRAMES - 1)]) < 0.02f, "pause during a period: the next one fades out");
	for (int k = 0; k < 2; k++) {
		const int first = k ? CELL_MS_ADPCM : CELL_MS_16BIT_BIG; const float end = k ? 0.25f : 0.0f; next_type = k ? CELL_MS_16BIT_BIG : CELL_MS_ADPCM;
		setup(1); (void)open_with(k ? quiet_vag : quarter, BYTES, first); mix(); mix(); mix_held(AT_VOLUMES, do_other);
		const float a = loudest(); mix(); const float b = loudest(); mix(); const float c = loudest(), first_c = period[0];
		const int good = a < 0.251f && b < 0.251f && fabsf(c - end) < 1e-3f && fabsf(first_c - end) < 1e-3f;
		if (!good) printf("    loudest %.3f, then %.3f, %.3f\n", (double)a, (double)b, (double)c);
		check(good, k ? "a silent VAG closed, the number opened again as PCM during a period: nothing is read in the wrong format" : "PCM closed, the number opened again as a silent VAG during a period: the same");
	}
}

/* ---- callbacks: without the lock ---- */
static int heard, reopened; static pthread_t third; static int third_done;
static void renew(int s, void *user, int type, void *buffer, int size) { (void)user; (void)buffer; (void)size; if (type == CELL_MS_CALLBACK_FINISHSTREAM) { heard++; cellMSStreamClose(s); reopened = open_with(quarter, BYTES, CELL_MS_16BIT_BIG); } }
static void *play_it(void *x) { (void)x; cellMSStreamPlay(0); __atomic_store_n(&third_done, 1, __ATOMIC_RELEASE); return 0; }
static void waits(int s, void *user, int type, void *buffer, int size)
{
	(void)s; (void)user; (void)type; (void)buffer; (void)size; heard++;
	if (pthread_create(&third, 0, play_it, 0) != 0) exit(2);
	pthread_join(third, 0);
}
static void in_batch(void) { (void)play_it(0); }
static void callbacks(void)
{
	setup(1); reopened = -1; heard = 0; (void)open_with(quarter, BYTES, CELL_MS_16BIT_BIG); cellMSSystemSetGlobalCallbackFunc((CELL_MS_CALLBACK_FUNC)renew); mix(); mix(); cellMSCoreStop(0, CELL_MS_STOP); mix(); mix(); mix();
	check(heard == 1 && reopened == 0 && (cellMSStreamGetStatus(0) & CELL_MS_STREAM_ON) && fabsf(loudest() - 0.25f) < 1e-3f, "a callback closes its own stream and opens it again");
	setup(1); heard = third_done = 0; (void)open_with(quarter, BYTES, CELL_MS_16BIT_BIG); cellMSSystemSetGlobalCallbackFunc((CELL_MS_CALLBACK_FUNC)waits); mix(); mix(); cellMSCoreStop(0, CELL_MS_STOP); mix();
	check(heard == 1 && third_done, "a callback waits for another thread that is in a call: nobody hangs");
	setup(1); third_done = 0; (void)open_with(quarter, BYTES, CELL_MS_16BIT_BIG); mix(); during = in_batch; mix(); check(third_done && !during, "a call while the SPU works does not wait for it");
}

/* ---- between two batches ---- */
static float *factors[5]; static int16_t *noise, *other;
static void take_back(int chNo, int n) { cellMSCoreSetEQ(chNo, 0); free(factors[n]); factors[n] = 0; }
#define BUS(n) ((n) | CELL_MS_BUS_FLAG)
static const float eight[8] = { 0.3f, 0.2f, 0.1f, 0, 0, 0, 0, 0.4f }; static float full[64], low[64];
static CellMSEnvelope fall = { .Point = { { 0, 1.0f }, { 30, 0.1f } }, .ReleaseRate = 100, .NumPoints = 2, .LoopStart = CELL_MS_ENVELOPE_NO_LOOP, .Type = CELL_MS_ENVELOPE_LIN };
static void nothing(int s, void *user, int type, void *buffer, int size) { (void)s; (void)user; (void)type; (void)buffer; (void)size; }
#define SETTINGS(X) \
	X(take_back(CELL_MS_MASTER_BUS, 0)) X(take_back(BUS(1), 1)) X(take_back(BUS(3), 3)) X(take_back(0, 4)) \
	X(cellMSCoreSetEQEnable(CELL_MS_MASTER_BUS, CELL_MS_DRY, 0)) X(cellMSCoreSetEQEnable(BUS(2), CELL_MS_WET_AND_DRY, 0)) X(cellMSCoreSetEQEnable(0, CELL_MS_DRY, 0)) \
	X(cellMSCoreSetVolume1(0, CELL_MS_DRY, CELL_MS_SPEAKER_FR, CELL_MS_CHANNEL_0, 0.7f)) X(cellMSCoreSetVolume8(0, CELL_MS_DRY, CELL_MS_CHANNEL_0, eight)) X(cellMSCoreSetVolume64(0, CELL_MS_DRY, low)) X(cellMSCoreSetVolume64(0, CELL_MS_WET, full)) \
	X(cellMSCoreSetVolume64(CELL_MS_MASTER_BUS, CELL_MS_DRY, full)) X(cellMSCoreSetVolume64(BUS(2), CELL_MS_DRY, full)) \
	X(cellMSCoreSetBypass(0, CELL_MS_DRY, CELL_MS_BYPASSED)) X(cellMSCoreSetPause(0, CELL_MS_PAUSED)) X(cellMSCoreSetPause(CELL_MS_MASTER_BUS, CELL_MS_PAUSED)) X(cellMSSystemSetPause(CELL_MS_PAUSED)) \
	X(cellMSCoreStop(0, CELL_MS_STOP)) X(cellMSCoreStop(0, CELL_MS_KEYOFF)) X((void)cellMSEnvSetup(0, &fall)) X((cellMSEnvSetup(0, &fall), cellMSCoreStop(0, CELL_MS_KEYOFF))) X(cellMSStreamSetEnvBypass(0, CELL_MS_BYPASSED)) \
	X(cellMSStreamSetPitch(0, 30000)) X(cellMSStreamSetPitch(0, 0)) X(cellMSStreamSetRouting(0, BUS(3), 0.0f)) X(cellMSStreamSetRoutingDry(0, BUS(1), 0.2f)) X(cellMSStreamSetRoutingWet(0, BUS(1), 0.2f)) X(cellMSStreamClearRouting(0, CELL_MS_DRY)) X(cellMSStreamSetSub(0, BUS(2))) \
	X(cellMSCoreSetMasks(BUS(1), CELL_MS_INMASK, 0, (const char *)full)) \
	X(cellMSStreamSetWetInGains(0, eight)) X(cellMSCoreSetWetInGain(BUS(1), 0.5f)) X(cellMSCoreRoutingInit(14)) X(cellMSCoreSetRouting(BUS(1), BUS(2), CELL_MS_DRY, CELL_MS_ROUTE_ON, 0.5f, 0.5f)) \
	X((cellMSStreamSetPriorityLevel(0, 5.0f), cellMSStreamSetPriorityBank(0, 0), cellMSStreamSetPriorityBankMaxLimit(0, 0))) X(cellMSStreamSetPriorityBankThreshold(0, 0.5f)) \
	X(cellMSCoreSetDSP(0, 0, 3)) X(cellMSCoreBypassDSP(0, 0, CELL_MS_NOTBYPASSED)) X(cellMSCoreSetMask(BUS(1), CELL_MS_INMASK, 0, 0, 1)) X(cellMSDSPResetPage(0)) \
	X(cellMSStreamSetCallbackFunc(0, nothing)) X(cellMSStreamSetCallbackData(0, full)) X(cellMSSystemSetGlobalCallbackFunc(nothing)) X(cellMSSystemSetGlobalCallbackData(full))
static int16_t *gone;   /* what the program frees after the call */
static void again(const void *data) { CellMSInfo f; memset(&f, 0, sizeof f); f.SubBusGroup = CELL_MS_MASTER_BUS; f.FirstBuffer = f.SecondBuffer = (void *)(uintptr_t)data; f.FirstBufferSize = f.SecondBufferSize = BYTES; f.Pitch = 44100; f.numChannels = 1; f.inputType = CELL_MS_16BIT_BIG; const int s = cellMSStreamOpen(); if (s < 0 || cellMSStreamSetInfo(s, &f) != 0) exit(2); cellMSStreamPlay(s); }
#define TAKE(call) do { call; free(gone); gone = 0; } while (0)
#define DATA(X) \
	X(cellMSStreamPlay(0)) X(cellMSStreamPlay(1)) X(TAKE((cellMSStreamSetFirstRead(0, other, BYTES), cellMSStreamSetSecondRead(0, other, BYTES)))) X(TAKE((cellMSStreamSetFirstRead(0, other, 64), cellMSStreamSetSecondRead(0, 0, 0)))) \
	X(TAKE((cellMSStreamSetFirstReadSkip(0, other, BYTES, 0, 0), cellMSStreamSetSecondReadSkip(0, other, BYTES, 0, 0)))) X(TAKE(cellMSStreamClose(0))) X(TAKE((cellMSStreamClose(0), again(other)))) X(cellMSStreamClose(1)) X((cellMSStreamClose(1), again(other))) X(again(other)) \
	X(TAKE((cellMSStreamPlay(0), cellMSStreamSetFirstRead(0, other, BYTES), cellMSStreamSetSecondRead(0, other, BYTES)))) \
	X(TAKE((cellMSCoreStop(0, CELL_MS_STOP), cellMSStreamClose(0)))) X(cellMSCoreInit(0)) X((cellMSCoreInit(0), cellMSStreamPlay(0)))
#define ONE(c) case __COUNTER__ - BASE: name = #c; if (doit) { c; } break;
static const char *setting(int i, int doit) { const char *name = 0; enum { BASE = __COUNTER__ + 1 }; switch (i) { SETTINGS(ONE) default: break; } return name; }
static const char *datum(int i, int doit) { const char *name = 0; enum { BASE = __COUNTER__ + 1 }; switch (i) { DATA(ONE) default: break; } return name; }
static int which, data_call, own_sub;   /* own_sub: each stream goes to one bus, the only kind that SetSub is for */
static void change_it(void) { (void)(data_call ? datum(which, 1) : setting(which, 1)); }
/* stream 0 goes over four equalised ways and has its own equaliser, so with two voices for a batch it takes several; stream 1 comes after it */
static void scene(void)
{
	pages_wanted = 1; flags_wanted = own_sub ? 0 : CELL_MS_ROUTABLE_STREAMS_FLAG; setup(4); pages_wanted = flags_wanted = 0;
	for (int i = 0; i < 5; i++) { factors[i] = aligned_alloc(16, 2048); if (!factors[i]) exit(2); for (int k = 0; k < 512; k++) factors[i][k] = 0.2f + 0.1f * (float)i + (float)(k % 7) * 0.05f; }
	gone = malloc(BYTES); if (!gone) exit(2); memcpy(gone, noise, BYTES);
	again(gone); again(noise);
	for (int s = 0; s < 2; s++) { cellMSCoreSetVolume64(s, CELL_MS_DRY, full); for (int b = 1; b <= 3; b++) cellMSStreamSetRoutingDry(s, BUS(b), 0.25f * (float)b); cellMSCoreSetVolume64(s, CELL_MS_WET, low); cellMSStreamSetRoutingWet(s, BUS(1), 1.0f); }   /* the wet way has no equaliser */
	cellMSCoreSetVolume64(BUS(1), CELL_MS_WET, full); cellMSCoreSetVolume64(CELL_MS_MASTER_BUS, CELL_MS_WET, full);
	for (int b = 0; b <= 3; b++) { cellMSCoreSetEQ(BUS(b), factors[b]); cellMSCoreSetEQEnable(BUS(b), CELL_MS_DRY, 1); }
	cellMSCoreSetEQ(0, factors[4]); cellMSCoreSetEQEnable(0, CELL_MS_DRY, 1);
}
static void clear(void) { for (int i = 0; i < 5; i++) { free(factors[i]); factors[i] = 0; } free(gone); gone = 0; }
static void two_batches(void)
{
	enum { AFTER = 5 }; static float with[AFTER][FRAMES * MS_CHANNELS];
	for (int i = 0; i < 8; i++) { full[9 * i] = 0.5f; low[9 * i] = 0.2f; }
	noise = malloc(BYTES); other = malloc(BYTES); if (!noise || !other) exit(2); unsigned r = 1;
	for (int i = 0; i < BYTES / 2; i++) { r = r * 1103515245u + 12345u; ((uint8_t *)noise)[2 * i] = (uint8_t)((r >> 16 & 63) - 32); ((uint8_t *)noise)[2 * i + 1] = (uint8_t)(r >> 24); ((uint8_t *)other)[2 * i] = (uint8_t)(i & 16 ? 8 : -8); ((uint8_t *)other)[2 * i + 1] = 0; }
	room = 2;
	for (data_call = 0; data_call < 2; data_call++) for (which = 0; (data_call ? datum(which, 0) : setting(which, 0)) != 0; which++) {
		const char *const name = data_call ? datum(which, 0) : setting(which, 0); int differs = -1; float most = 0; char text[400];
		own_sub = strstr(name, "SetSub") != 0;
		printf("    %s\n", name); fflush(stdout);
		for (int after = 0; after < 2; after++) {
			scene(); mix(); mix(); mix(); batches = 0;
			if (!after) during = change_it;
			for (int t = 0; t < AFTER; t++) {
				mix(); if (!t && batches < 2) { printf("  FAIL only %d batches\n", batches); failures++; }
				if (after && !t) change_it();
				if (!after) memcpy(with[t], period, sizeof period);
				else if (memcmp(with[t], period, sizeof period) != 0 && differs < 0) { differs = t; for (int i = 0; i < FRAMES * MS_CHANNELS; i++) most = fmaxf(most, fabsf(with[t][i] - period[i])); }
				if (!(loudest() < 4.0f)) { printf("  FAIL it is far too loud\n"); failures++; }
			}
			clear();
		}
		if (data_call) continue;   /* a change of the data may be heard at once; the sanitizer looks at what is read */
		if (differs >= 0) printf("    differs in period %d by %g\n", differs, (double)most);
		snprintf(text, sizeof text, "between two batches: %s", name); check(differs < 0, text);
	}
	check(1, "between two batches: the calls that change the data read nothing that is gone");
	room = MS_JOB_MAX_VOICES; free(noise); free(other);
}

/* ---- Play and SetFirstRead between two batches: from the next period on all is as after the same call in one of the
 * two orders, before or after the whole period, with the status and the callbacks ---- */
enum { AFTER_IT, BEFORE_IT };
static uint8_t *vag; static char told[2][400]; static int which_log;
static void note(int s, void *user, int type, void *buffer, int size) { (void)user; char *const at = told[which_log]; const size_t n = strlen(at); snprintf(at + n, sizeof told[0] - n, " %d:%d:%s:%d", s, type, buffer == (void *)other ? "other" : buffer ? "first" : "none", size); }
static void play_again(void) { cellMSStreamPlay(0); }
static void play_stop(void) { cellMSStreamPlay(0); cellMSCoreStop(0, CELL_MS_STOP); }
static void play_keyoff(void) { cellMSStreamPlay(0); cellMSCoreStop(0, CELL_MS_KEYOFF); }
static void play_pause(void) { cellMSStreamPlay(0); cellMSCoreSetPause(0, CELL_MS_PAUSED); }
static void play_twice(void) { cellMSStreamPlay(0); cellMSStreamPlay(0); }
static void another(void) { cellMSStreamSetFirstRead(0, other, 6000); }
static const struct { const char *name; int type, offset, bytes, env, keyoff, order, from, one_batch; void (*call)(void); } starts_of[] = {
	{ "Play, PCM", CELL_MS_16BIT_BIG, 0, BYTES, 0, 0, AFTER_IT, 1, 0, play_again },
	{ "Play, PCM with initialOffset", CELL_MS_16BIT_BIG, 100, BYTES, 0, 0, AFTER_IT, 1, 0, play_again },
	{ "Play, PCM under an envelope", CELL_MS_16BIT_BIG, 0, BYTES, 1, 0, AFTER_IT, 1, 0, play_again },
	{ "Play, PCM under a release", CELL_MS_16BIT_BIG, 0, BYTES, 1, 1, AFTER_IT, 1, 0, play_again },
	{ "Play, PCM whose buffer runs out in this period", CELL_MS_16BIT_BIG, 0, 3200, 0, 0, AFTER_IT, 1, 0, play_again },
	{ "Play, VAG", CELL_MS_ADPCM, 0, BYTES / 16 * 16, 0, 0, AFTER_IT, 1, 0, play_again },
	{ "Play, VAG with initialOffset", CELL_MS_ADPCM, 100, BYTES / 16 * 16, 0, 0, AFTER_IT, 1, 0, play_again },
	{ "Play, VAG whose buffer runs out in this period", CELL_MS_ADPCM, 0, 928, 0, 0, AFTER_IT, 1, 0, play_again },
	/* The last batch brings the history of the old sound back after this Play.  It does no harm: a delay begins with a group of
	 * silent blocks or more, which have no filter, so what comes after them starts from a history of 0 (late_history) */
	{ "Play, VAG with initialOffset, while its history is on the way back", CELL_MS_ADPCM, 100, BYTES / 16 * 16, 0, 0, AFTER_IT, 1, 1, play_again },
	{ "Play twice, VAG", CELL_MS_ADPCM, 0, BYTES / 16 * 16, 0, 0, AFTER_IT, 1, 0, play_twice },
	{ "Play and Stop, PCM", CELL_MS_16BIT_BIG, 0, BYTES, 0, 0, AFTER_IT, 1, 0, play_stop },
	{ "Play and KEYOFF, PCM", CELL_MS_16BIT_BIG, 0, BYTES, 1, 0, AFTER_IT, 1, 0, play_keyoff },
	{ "Play and pause, PCM", CELL_MS_16BIT_BIG, 0, BYTES, 0, 0, AFTER_IT, 1, 0, play_pause },
	/* the old buffer may be gone, so nothing of it can fall in the period after the call, and the sample before that period is one
	 * of the new buffer: the equaliser takes it into the next one as well, 2e-5 at most.  Equal from the third one on */
	{ "SetFirstRead, PCM", CELL_MS_16BIT_BIG, 0, BYTES, 0, 0, AFTER_IT, 3, 0, another },
	{ "SetFirstRead, PCM whose buffers both end in this period", CELL_MS_16BIT_BIG, 0, 6000, 0, 0, BEFORE_IT, 3, 0, another },
};
static int16_t *mine;
static void same_address(void) { cellMSStreamPlay(0); memcpy(mine, other, BYTES); cellMSStreamSetFirstRead(0, mine, BYTES); }
static void other_address(void) { cellMSStreamPlay(0); cellMSStreamSetFirstRead(0, other, BYTES); }
/* Play and a new sound at the address of the old one: it is no more the old one than at another address */
static void new_at_same(int plain)
{
	static float with[5][FRAMES * MS_CHANNELS]; int good = 1; mine = malloc(BYTES); if (!mine) exit(2);
	for (int k = 0; k < 2; k++) {
		own_sub = 0; scene(); cellMSStreamClose(0); memcpy(mine, noise, BYTES);
		CellMSInfo f; memset(&f, 0, sizeof f); f.SubBusGroup = CELL_MS_MASTER_BUS; f.FirstBuffer = mine; f.SecondBuffer = noise; f.FirstBufferSize = f.SecondBufferSize = BYTES; f.Pitch = 44100; f.numChannels = 1; f.inputType = CELL_MS_16BIT_BIG;
		if (cellMSStreamOpen() != 0 || cellMSStreamSetInfo(0, &f) != 0) exit(2);
		cellMSCoreSetVolume64(0, CELL_MS_DRY, full); for (int b = 1; b <= 3; b++) cellMSStreamSetRoutingDry(0, BUS(b), 0.25f * (float)b);
		if (plain) { cellMSCoreSetEQEnable(CELL_MS_MASTER_BUS, CELL_MS_DRY, 0); cellMSCoreSetEQEnable(BUS(3), CELL_MS_DRY, 0); }
		cellMSStreamPlay(0); room = 2; mix(); mix(); mix(); during = k ? other_address : same_address;
		for (int t = 0; t < 5; t++) { mix(); if (!k) memcpy(with[t], period, sizeof period); else good &= !memcmp(with[t], period, sizeof period); }
		clear();
	}
	free(mine); check(good, plain ? "Play and a new buffer at the same address (with a plain part)" : "Play and a new buffer at the same address");
}
/* The history of a delayed VAG when it starts: whatever is in it, the silent groups before the first block clear it */
static void late_history(void)
{
	static float with[4][FRAMES * MS_CHANNELS]; int good = 1; float top = 0;
	for (int k = 0; k < 2; k++) {
		setup(1); if (open_with(vag, BYTES / 16 * 16, CELL_MS_ADPCM) != 0) exit(2);
		sys->streams[0].initial_offset = 100; mix(); mix(); cellMSStreamPlay(0);
		ms_old_give(sys->streams[0].old.what); sys->streams[0].old.what = MS_OLD_CUT;   /* the old sound does need its history: here only the new one */
		const float loud = 20000.0f; for (int i = 0; k && i < 4; i++) memcpy(&sys->streams[0].adpcm_hist[i >> 1][i & 1], &loud, sizeof loud);
		for (int t = 0; t < 4; t++) { mix(); top = fmaxf(top, loudest()); if (!k) memcpy(with[t], period, sizeof period); else good &= !memcmp(with[t], period, sizeof period); }
	}
	check(good && top > 0.01f, "VAG with initialOffset: the silent groups clear a history that has come back late");
}
static void starts(void)
{
	enum { AFTER = 8 }; static float with[AFTER][FRAMES * MS_CHANNELS]; int state[AFTER];
	for (int i = 0; i < 8; i++) { full[9 * i] = 0.5f; low[9 * i] = 0.2f; }
	noise = malloc(BYTES); other = malloc(BYTES); vag = malloc(BYTES); if (!noise || !other || !vag) exit(2); unsigned r = 1;
	for (int i = 0; i < BYTES; i++) { r = r * 1103515245u + 12345u; const uint8_t v = (uint8_t)(r >> 20); ((uint8_t *)noise)[i] = i & 1 ? v : (uint8_t)((v & 63) - 32); ((uint8_t *)other)[i] = i & 1 ? v : (uint8_t)((v & 31) - 16); vag[i] = i % 16 == 0 ? (uint8_t)((v % 5) << 4 | 4) : i % 16 == 1 ? 0 : v; }
	/* in the second scene a part of the sound goes round every equaliser: it crosses over by itself */
	for (int plain = 0; plain < 2; plain++) for (size_t c = 0; c < sizeof starts_of / sizeof *starts_of; c++) {
		int differs = -1; const int before = starts_of[c].order == BEFORE_IT;
		for (int alone = 0; alone < 2; alone++) {
			own_sub = 0; scene(); cellMSStreamClose(0); told[which_log = alone][0] = 0; cellMSSystemSetGlobalCallbackFunc(note);
			CellMSInfo f; memset(&f, 0, sizeof f); f.SubBusGroup = CELL_MS_MASTER_BUS; f.FirstBuffer = f.SecondBuffer = starts_of[c].type == CELL_MS_ADPCM ? (void *)vag : (void *)noise;
			f.FirstBufferSize = f.SecondBufferSize = starts_of[c].bytes; f.Pitch = 44100; f.numChannels = 1; f.inputType = starts_of[c].type; f.initialOffset = starts_of[c].offset;
			if (cellMSStreamOpen() != 0 || cellMSStreamSetInfo(0, &f) != 0) exit(2);
			cellMSCoreSetVolume64(0, CELL_MS_DRY, full); for (int b = 1; b <= 3; b++) cellMSStreamSetRoutingDry(0, BUS(b), 0.25f * (float)b);
			if (!plain) { cellMSCoreSetEQ(0, factors[4]); cellMSCoreSetEQEnable(0, CELL_MS_DRY, 1); }
			else { cellMSCoreSetEQEnable(CELL_MS_MASTER_BUS, CELL_MS_DRY, 0); cellMSCoreSetEQEnable(BUS(3), CELL_MS_DRY, 0); }
			if (starts_of[c].env) (void)cellMSEnvSetup(0, &fall);
			cellMSStreamPlay(0); room = starts_of[c].one_batch ? MS_JOB_MAX_VOICES : 2; mix(); mix(); mix();
			int at = 0; cellMSStreamGetCurrentPlayPos(0, &at, 0);
			if (!at) { differs = 0; printf("  FAIL a stream over several batches does not move on\n"); failures++; }
			if (starts_of[c].keyoff) cellMSCoreStop(0, CELL_MS_KEYOFF);
			batches = 0; if (!alone) during = starts_of[c].call; else if (before) starts_of[c].call();
			for (int t = 0; t < AFTER; t++) {
				mix(); if (!t && !starts_of[c].one_batch && batches < 2) { printf("  FAIL only %d batches\n", batches); failures++; }
				if (alone && !before && !t) starts_of[c].call();
				const int now = cellMSStreamGetStatus(0);
				if (!alone) { memcpy(with[t], period, sizeof period); state[t] = now; }
				else if (t >= starts_of[c].from && (memcmp(with[t], period, sizeof period) != 0 || state[t] != now) && differs < 0) { differs = t; printf("    period %d: first %g and %g, status %d and %d\n", t, (double)with[t][0], (double)period[0], state[t], now); }
			}
			clear();
		}
		const int same = !strcmp(told[0], told[1]); if (!same) printf("    callbacks%s\n    alone    %s\n", told[0], told[1]);
		char text[200]; snprintf(text, sizeof text, "a new start between two batches: %s%s", starts_of[c].name, plain ? " (with a plain part)" : ""); check(differs < 0 && same, text);
	}
	room = MS_JOB_MAX_VOICES; late_history(); new_at_same(0); new_at_same(1);
	room = MS_JOB_MAX_VOICES; free(noise); free(other); free(vag);
}

/* ---- a page of effects, which the worker fetches without the lock ---- */
static pthread_t cleaner; static int cleaned, early;
static void *clean(void *x) { (void)x; if (cellMSDSPResetPage(0) != 0) exit(2); __atomic_store_n(&cleaned, 1, __ATOMIC_RELEASE); return 0; }
static void fetches(void)   /* in the place of the worker, before it fetches */
{
	const int slept = __atomic_load_n(&host_sleeps, __ATOMIC_ACQUIRE);
	if (pthread_create(&cleaner, 0, clean, 0) != 0) exit(2);
	while (!__atomic_load_n(&cleaned, __ATOMIC_ACQUIRE) && __atomic_load_n(&host_sleeps, __ATOMIC_ACQUIRE) == slept) sched_yield();   /* it has done it, or it waits */
	const uint8_t *const image = sys->dsp.page[0].image; early = __atomic_load_n(&cleaned, __ATOMIC_ACQUIRE); for (int i = 0; i < 256 && !early; i++) early |= image[i] != 0x5a;
}
static void from_callback(int s, void *user, int type, void *buffer, int size) { (void)s; (void)user; (void)type; (void)buffer; (void)size; heard++; (void)clean(0); }
static void pages(void)
{
	for (int fails = 0; fails < 2; fails++) {
		pages_wanted = 1; setup(1); pages_wanted = 0; sys->fx_ready = 1; memset(sys->dsp.page[0].image, 0x5a, 256); sys->dsp.page[0].used = 256;   /* and no stream: no chain */
		cleaned = early = 0; during = fetches; refuse = fails; mix(); pthread_join(cleaner, 0);
		check(!early && cleaned && sys->dsp.page[0].image[0] == 0 && !sys->fx_busy, fails ? "ResetPage while a batch without a chain is with the worker, and the batch fails: it waits, then it clears" : "ResetPage while a batch without a chain is with the worker: it waits, then it clears");
	}
	pages_wanted = 1; setup(1); pages_wanted = 0; heard = cleaned = 0; (void)open_with(quarter, BYTES, CELL_MS_16BIT_BIG); cellMSSystemSetGlobalCallbackFunc(from_callback); mix(); sys->fx_ready = 1; cellMSCoreStop(0, CELL_MS_STOP); mix();
	check(heard == 1 && cleaned, "ResetPage in a callback does not wait");
}

/* ---- at any place ---- */
enum { THREADS = 4 };
static int go_on, lost, twice, mixed; static pthread_barrier_t together; static int number[THREADS];
static int periods(void) { return __atomic_load_n(&mixed, __ATOMIC_ACQUIRE); }
static int one_opens; static pthread_mutex_t opening = PTHREAD_MUTEX_INITIALIZER;   /* Open in one thread at a time: then only Close is on trial */
static void *closes(void *x)
{
	const int type = (intptr_t)x & 1 ? CELL_MS_ADPCM : CELL_MS_16BIT_BIG;
	while (__atomic_load_n(&go_on, __ATOMIC_ACQUIRE)) {
		if (one_opens) pthread_mutex_lock(&opening);
		const int s = open_with(type == CELL_MS_ADPCM ? quiet_vag : quarter, BYTES, type);
		if (one_opens) pthread_mutex_unlock(&opening);
		if (s < 0) { __atomic_add_fetch(&lost, 1, __ATOMIC_RELAXED); return 0; }
		const int from = periods(); while (periods() == from && __atomic_load_n(&go_on, __ATOMIC_ACQUIRE)) sched_yield();
		cellMSStreamClose(s);
	}
	return 0;
}
static void *frees(void *x)
{
	const int s = (int)(intptr_t)x; uint8_t *old = malloc(8192); memset(old, 0, 8192); cellMSStreamSetFirstRead(s, old, 8192);
	for (int i = 0; __atomic_load_n(&go_on, __ATOMIC_ACQUIRE); i++) {
		const int n = i & 1 ? 8192 : 1200; uint8_t *const b = malloc((size_t)n); memset(b, 0, (size_t)n);
		cellMSStreamSetSecondRead(s, 0, 0); cellMSStreamSetFirstRead(s, b, n); free(old); old = b;   /* the old one is ours again */
		if (!(cellMSStreamGetStatus(s) & CELL_MS_STREAM_ON)) cellMSStreamPlay(s);
	}
	cellMSStreamClose(s); free(old); return 0;
}
static void *opens(void *x)
{
	for (int i = 0; i < 3000; i++) { pthread_barrier_wait(&together); number[(intptr_t)x] = cellMSStreamOpen(); pthread_barrier_wait(&together); pthread_barrier_wait(&together); }
	return 0;
}
static void run(void *(*f)(void *), int count)
{
	pthread_t t[THREADS]; go_on = 1; mixed = 0;
	for (int i = 0; i < THREADS; i++) if (pthread_create(&t[i], 0, f, (void *)(intptr_t)i) != 0) exit(2);
	for (int i = 0; i < count; i++) { mix(); __atomic_add_fetch(&mixed, 1, __ATOMIC_RELEASE); if (!(i & 7)) sched_yield(); }
	__atomic_store_n(&go_on, 0, __ATOMIC_RELEASE); for (int i = 0; i < THREADS; i++) pthread_join(t[i], 0);
}
static void any_place(const char *which)
{
	one_opens = !strcmp(which, "close");
	if (one_opens || !strcmp(which, "both")) {
		setup(THREADS); lost = 0; run(closes, 6000); mix(); int open = 0; for (int i = 0; i < THREADS; i++) open += cellMSStreamGetStatus(i) != CELL_MS_STREAM_CLOSED;
		if (open || lost) printf("    %d streams stay open, %d threads had no stream\n", open, lost);
		check(!open && !lost, "four threads open and close their streams during 6000 periods: no Close and no Open is lost");
	}
	if (!strcmp(which, "free")) {
		setup(THREADS); for (int i = 0; i < THREADS; i++) (void)open_with(quarter, BYTES, CELL_MS_16BIT_BIG);
		run(frees, 6000); check(1, "four threads free the old buffer after SetFirstRead during 6000 periods: nobody reads it");
	}
	if (!strcmp(which, "open")) {
		setup(THREADS); pthread_barrier_init(&together, 0, THREADS + 1); pthread_t t[THREADS]; twice = 0;
		for (int i = 0; i < THREADS; i++) if (pthread_create(&t[i], 0, opens, (void *)(intptr_t)i) != 0) exit(2);
		for (int i = 0; i < 3000; i++) {
			pthread_barrier_wait(&together); pthread_barrier_wait(&together); unsigned seen = 0; for (int k = 0; k < THREADS; k++) { twice += number[k] < 0 || (seen >> number[k] & 1u); if (number[k] >= 0) seen |= 1u << number[k]; }
			for (int k = 0; k < THREADS; k++) cellMSStreamClose(k);
			pthread_barrier_wait(&together);
		}
		for (int i = 0; i < THREADS; i++) pthread_join(t[i], 0);
		if (twice) printf("    %d times a number was given twice or none was free\n", twice);
		check(!twice, "four threads open a stream at the same time, 3000 times: four numbers");
	}
}
int main(int argc, char **argv)
{
	if (ms_lock_make() != 0) return 2;
	quarter = malloc(BYTES); quiet_vag = calloc(1, BYTES); if (!quarter || !quiet_vag) return 2;
	for (int i = 0; i < BYTES; i += 2) { quarter[i] = 0x20; quarter[i + 1] = 0; }
	between = argc > 1 && !strcmp(argv[1], "between");
	if (argc < 2 || between || !strcmp(argv[1], "places")) { places(); callbacks(); } else if (!strcmp(argv[1], "batches")) two_batches(); else if (!strcmp(argv[1], "starts")) starts(); else if (!strcmp(argv[1], "pages")) pages(); else any_place(argv[1]);
	printf("libmstream-threads: %d failures\n", failures);
	free(memory); free(quarter); free(quiet_vag);
	return failures != 0;
}
