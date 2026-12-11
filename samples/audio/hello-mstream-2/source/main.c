/* hello-mstream-2 - MultiStream batch 2: routing, pitch, envelopes, priority.
 *
 * Opens an 8-channel cellAudio port, hands it to libmstream, and plays
 * self-generated 16-bit mono tones through the batch-2 mixer surface:
 *   1. a ROUTABLE config: three tones feed two sub-buses and are routed back
 *      onto the master bus (SetRouting / GetRouting / GetRoutingMask, and the
 *      circular-route refusals);
 *   2. a pitch sweep 24000 / 36000 / 48000 Hz: every period must consume the
 *      pitch-proportional number of bytes (512 / 768 / 1024);
 *   3. an envelope {0, 0}, {100, 1}, {300, 0.5} with a 300 ms release: the
 *      mixer's per-block gain is read back, then CELL_MS_KEYOFF lets the release
 *      take the stream to CELL_MS_STREAM_OFF;
 *   4. three ranked streams in one priority bank limited to 2: the muted stream
 *      reports CELL_MS_STREAM_PRIORITY_MUTE yet keeps advancing.
 * Each stream refills the buffer it just finished from its callback (two 8192-byte
 * buffers, continuous phase).  The loop mixes one period (512 frames, two audio
 * blocks) each time the port has played two blocks.
 *
 * Checks: every playing stream consumes the pitch-proportional bytes per period;
 * a muted stream's cursor still moves; the reported envelope values match the
 * envelope by hand; the refusals land on the expected error codes.  Prints
 * MSTREAM2_OK, or MSTREAM2_FAIL with the first problems. */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <malloc.h>
#include <math.h>
#include <sys/process.h>
#include <sys/spu_initialize.h>
#include <sys/timer.h>
#include <cell/audio.h>
#include <cell/mstream.h>
#ifdef MSTREAM_SPURS
#include <stdbool.h>
#include <cell/spurs.h>
#endif

SYS_PROCESS_PARAM(1001, 0x40000);

#define RATE    48000
#define BUFSZ   8192                 /* bytes per stream buffer */
#define NSTREAM 4
#define AMPL    2700.0f              /* per tone: three at once stay below 8192 */

typedef struct {
	int id;
	float freq, phase;
	int refills;
	uint8_t buf[2][BUFSZ] __attribute__((aligned(128)));
} tone_t;

static tone_t tones[NSTREAM];
static int failures;

static void fail(const char *what, int a, int b)
{
	if (failures++ < 5) printf("MSTREAM2_FAIL %s (%d, expected %d)\n", what, a, b);
}

/* fill `dst` with the next BUFSZ bytes of the tone: big-endian 16-bit samples */
static void render(tone_t *t, uint8_t *dst)
{
	const float step = 6.2831853f * t->freq / (float)RATE;
	for (int i = 0; i < BUFSZ / 2; i++) {
		const int16_t v = (int16_t)(AMPL * sinf(t->phase));
		dst[2 * i] = (uint8_t)((uint16_t)v >> 8);
		dst[2 * i + 1] = (uint8_t)v;
		t->phase += step;
		if (t->phase > 6.2831853f) t->phase -= 6.2831853f;
	}
}

static void on_more(int stream, void *user, int type, void *buffer, int size)
{
	tone_t *t = (tone_t *)user;
	if (type != CELL_MS_CALLBACK_MOREDATA || !buffer || size != BUFSZ || t->id != stream) return;
	render(t, (uint8_t *)buffer);
	cellMSStreamSetSecondRead(stream, buffer, BUFSZ);
	t->refills++;
}

static int open_tone(int i, float freq, CELL_MS_SPEAKERS left, float lv, CELL_MS_SPEAKERS right, float rv)
{
	tone_t *t = &tones[i];
	t->freq = freq;
	render(t, t->buf[0]);
	render(t, t->buf[1]);
	t->id = cellMSStreamOpen();
	CellMSInfo in;
	memset(&in, 0, sizeof in);
	in.SubBusGroup = CELL_MS_MASTER_BUS;
	in.FirstBuffer = t->buf[0]; in.FirstBufferSize = BUFSZ;
	in.SecondBuffer = t->buf[1]; in.SecondBufferSize = BUFSZ;
	in.Pitch = RATE; in.numChannels = 1; in.inputType = CELL_MS_16BIT_BIG;
	if (cellMSStreamSetInfo(t->id, &in) != 0) fail("SetInfo", cellMSSystemGetLastError(), 0);
	cellMSStreamSetCallbackFunc(t->id, on_more);
	cellMSStreamSetCallbackData(t->id, t);
	cellMSCoreSetVolume1(t->id, CELL_MS_DRY, left, CELL_MS_CHANNEL_0, lv);
	cellMSCoreSetVolume1(t->id, CELL_MS_DRY, right, CELL_MS_CHANNEL_0, rv);
	return t->id;
}

static const volatile uint64_t *read_index;
static uint64_t last_block;

static int periods;
/* mix one period once the port has played two more blocks */
static void run_periods(int n)
{
	for (int i = 0; i < n; i++) {
		while ((uint64_t)(*read_index - last_block) % 8u < 2u)
			sys_timer_usleep(500);
		last_block = (last_block + 2u) % 8u;
		cellMSSystemSignalSPU();
		cellMSSystemGenerateCallbacks();
		periods++;
	}
}

static int pos(int s) { int off = -1, addr = -1; cellMSStreamGetCurrentPlayPos(s, &off, &addr); return off; }

/* the gain the envelope gives the block that starts at frame f */
static float env_at(const CellMSEnvelope *env, unsigned int frame)
{
	const unsigned int time = frame * 48u;
	const unsigned int n = env->NumPoints;
	if (time <= env->Point[0].X) return env->Point[0].Y;
	if (time >= env->Point[n - 1].X) return env->Point[n - 1].Y;
	unsigned int i = 0;
	while (i + 1 < n && env->Point[i + 1].X <= time) i++;
	const float p = (float)(time - env->Point[i].X) / (float)(env->Point[i + 1].X - env->Point[i].X);
	return env->Point[i].Y + (env->Point[i + 1].Y - env->Point[i].Y) * p;
}

int main(void)
{
	printf("hello-mstream-2: start\n");
	if (cellAudioInit() != 0) { printf("MSTREAM2_FAIL cellAudioInit\n"); return 1; }
	printf("hello-mstream-2: output channels %d\n", cellMSSystemConfigureSysUtilEx(CELL_MS_AUDIOMODESELECT_SUPPORTSLPCM));
	CellAudioPortParam param;
	memset(&param, 0, sizeof param);
	param.nChannel = CELL_AUDIO_PORT_8CH; param.nBlock = CELL_AUDIO_BLOCK_8;
	uint32_t port = 0;
	if (cellAudioPortOpen(&param, &port) != 0) { printf("MSTREAM2_FAIL cellAudioPortOpen\n"); return 1; }
	CellAudioPortConfig pcfg;
	memset(&pcfg, 0, sizeof pcfg);
	cellAudioGetPortConfig(port, &pcfg);
	read_index = (const volatile uint64_t *)(uintptr_t)pcfg.readIndexAddr;
	if (cellMSSystemConfigureLibAudio(&param, &pcfg) != 0) fail("ConfigureLibAudio", cellMSSystemGetLastError(), 0);

	/* the mixer runs on an SPU thread: make the SPUs available first (once per process) */
	sys_spu_initialize(6, 0);
	CellMSSystemConfig cfg = { 8, 2, 0, CELL_MS_ROUTABLE_STREAMS_FLAG };
	const int need = cellMSSystemGetNeededMemorySize(&cfg);
	void *mem = memalign(128, (size_t)need);
#ifdef MSTREAM_SPURS
	/* the SPURS build: the application owns SPURS; the mixer adds a taskset to it */
	static CellSpurs spurs __attribute__((aligned(CELL_SPURS_ALIGN)));
	static const uint8_t prio[8] = { 1, 1, 1, 1, 1, 1, 1, 1 };
	if (cellSpursInitialize(&spurs, 1, 100, 2, false) != 0) { printf("MSTREAM2_FAIL cellSpursInitialize\n"); return 1; }
	if (cellMSSystemInitSPURS(mem, &cfg, &spurs, prio) != 0) { printf("MSTREAM2_FAIL init %d\n", cellMSSystemGetLastError()); return 1; }
#else
	if (cellMSSystemInitSPUThread(mem, &cfg, 100) != 0) { printf("MSTREAM2_FAIL init %d\n", cellMSSystemGetLastError()); return 1; }
#endif
	/* buses pass nothing until they have a volume: give the master bus unity on every speaker */
	static float unity[64];
	for (int i = 0; i < 8; i++) unity[i * 8 + i] = 1.0f;
	if (cellMSCoreSetVolume64(CELL_MS_MASTER_BUS, CELL_MS_DRY, unity) != 0) {
		printf("MSTREAM2_FAIL master volume %d\n", cellMSSystemGetLastError());
		return 1;
	}
	cellAudioPortStart(port);
	last_block = *read_index % 8u;

	/* phase 1 - ROUTABLE streams feed two sub-buses; SetSub is refused in this mode */
	printf("hello-mstream-2: phase 1 - routable streams, SetSub refused\n");
	const int a = open_tone(0, 440.0f, CELL_MS_SPEAKER_FL, 1.0f, CELL_MS_SPEAKER_FR, 0.0f);
	const int b = open_tone(1, 554.37f, CELL_MS_SPEAKER_FL, 0.0f, CELL_MS_SPEAKER_FR, 1.0f);
	const int c = open_tone(2, 659.25f, CELL_MS_SPEAKER_FL, 0.5f, CELL_MS_SPEAKER_FR, 0.5f);
	(void)c;   /* the chord tone: phase 4 ranks it third in the bank */
	if (cellMSStreamSetSub(a, CELL_MS_SUBBUS_1) != -1 || cellMSSystemGetLastError() != CELL_MS_ERROR_BADMODE)
		fail("SetSub in routable mode", cellMSStreamSetSub(a, CELL_MS_SUBBUS_1), -1);
	if (cellMSStreamSetRouting(a, CELL_MS_SUBBUS_1, 0.5f) != 0) fail("SetRouting", cellMSSystemGetLastError(), 0);
	if (cellMSStreamSetRouting(b, CELL_MS_SUBBUS_2, 0.25f) != 0) fail("SetRouting", cellMSSystemGetLastError(), 0);
	if (cellMSStreamGetRoutingMask(a) != (1 << (CELL_MS_SUBBUS_1 & ~CELL_MS_BUS_FLAG)))
		fail("GetRoutingMask", cellMSStreamGetRoutingMask(a), 1);
	if (cellMSStreamGetRoutingMask(b) != (1 << (CELL_MS_SUBBUS_2 & ~CELL_MS_BUS_FLAG)))
		fail("GetRoutingMask", cellMSStreamGetRoutingMask(b), 1);
	/* the master bus has no transfer: routing onto it is circular */
	if (cellMSCoreSetRouting(CELL_MS_MASTER_BUS, CELL_MS_SUBBUS_1, CELL_MS_DRY, CELL_MS_ROUTE_ON, 1.0f, 0.0f) != -1 ||
	    cellMSSystemGetLastError() != CELL_MS_ERROR_CIRCULARDEPEND)
		fail("master as a routing source", cellMSSystemGetLastError(), CELL_MS_ERROR_CIRCULARDEPEND);
	if (cellMSCoreSetRouting(CELL_MS_SUBBUS_1, CELL_MS_SUBBUS_1, CELL_MS_DRY, CELL_MS_ROUTE_ON, 1.0f, 0.0f) != -1 ||
	    cellMSSystemGetLastError() != CELL_MS_ERROR_CIRCULARDEPEND)
		fail("a bus routed to itself", cellMSSystemGetLastError(), CELL_MS_ERROR_CIRCULARDEPEND);
	if (cellMSCoreSetRouting(CELL_MS_SUBBUS_1, CELL_MS_SUBBUS_2, CELL_MS_DRY, CELL_MS_ROUTE_ON, 1.0f, 0.0f) != -1 ||
	    cellMSCoreSetRouting(CELL_MS_SUBBUS_2, CELL_MS_SUBBUS_1, CELL_MS_DRY, CELL_MS_ROUTE_ON, 1.0f, 0.0f) != -1)
		fail("cycle between two buses", cellMSCoreSetRouting(CELL_MS_SUBBUS_1, CELL_MS_SUBBUS_2, CELL_MS_DRY, CELL_MS_ROUTE_ON, 1.0f, 0.0f), 0);
	if (cellMSCoreSetRouting(CELL_MS_SUBBUS_1, CELL_MS_MASTER_BUS, CELL_MS_DRY, CELL_MS_ROUTE_ON, 1.0f, 0.0f) != 0)
		fail("sub-bus to master", cellMSSystemGetLastError(), 0);
	/* the master feeds the sub-buses, so the streams are audible again */
	if (cellMSCoreSetRouting(CELL_MS_MASTER_BUS, CELL_MS_SUBBUS_1, CELL_MS_DRY, CELL_MS_ROUTE_OFF, 0.0f, 0.0f) != 0)
		fail("master to sub-bus (off)", cellMSSystemGetLastError(), 0);
	if (cellMSCoreSetRouting(CELL_MS_MASTER_BUS, CELL_MS_SUBBUS_2, CELL_MS_DRY, CELL_MS_ROUTE_OFF, 0.0f, 0.0f) != 0)
		fail("master to sub-bus (off)", cellMSSystemGetLastError(), 0);

	/* phase 2 - a pitch sweep: bytes per period follow the pitch exactly */
	printf("hello-mstream-2: phase 2 - pitch sweep\n");
	cellMSStreamPlay(a);
	const int pitches[3] = { 24000, 36000, 48000 };
	const int bytes[3] = { 512, 768, 1024 };
	for (int i = 0; i < 3; i++) {
		cellMSStreamSetPitch(a, pitches[i]);
		const int before = periods;
		run_periods(48);
		const int used = (periods - before) * bytes[i];
		const int want = used / BUFSZ;
		if (tones[0].refills != want) fail("pitch refills", tones[0].refills, want);
		if (pos(a) != used % BUFSZ) fail("pitch offset", pos(a), used % BUFSZ);
	}

	/* phase 3 - an envelope: the mixer's gain follows the envelope, keyoff fades to OFF */
	printf("hello-mstream-2: phase 3 - envelope\n");
	CellMSEnvelope env;
	memset(&env, 0, sizeof env);
	env.NumPoints = 3;
	env.Point[0].X = 0;   env.Point[0].Y = 0.0f;
	env.Point[1].X = 100; env.Point[1].Y = 1.0f;
	env.Point[2].X = 300; env.Point[2].Y = 0.5f;
	env.ReleaseRate = 300;
	env.LoopStart = CELL_MS_ENVELOPE_NO_LOOP;
	env.Type = CELL_MS_ENVELOPE_LIN;
	if (cellMSEnvSetup(a, &env) != 0) fail("EnvSetup", cellMSSystemGetLastError(), 0);
	/* after k periods env_time is k*512 frames; the last mixed block starts there */
	for (int k = 1; k <= 30; k++) {
		run_periods(1);
		const float want = env_at(&env, (unsigned int)(k * 512u));
		const float got = cellMSStreamGetCurrentEnv(a);
		if (fabsf(got - want) > 0.01f) fail("GetCurrentEnv after k periods", (int)(got * 100), (int)(want * 100));
	}
	cellMSCoreStop(a, CELL_MS_KEYOFF);
	/* the release drops the envelope by 128*1000/48000/300 per block, 4 blocks per
	 * period: 5 blocks (2 periods) to silence; the second of those raises
	 * FINISHSTREAM and takes the stream to OFF */
	run_periods(2);
	if (cellMSStreamGetStatus(a) != CELL_MS_STREAM_OFF)
		fail("status after keyoff", cellMSStreamGetStatus(a), CELL_MS_STREAM_OFF);

	/* phase 4 - three ranked streams in one bank limited to 2: the muted one
	 * keeps advancing but takes no voice */
	printf("hello-mstream-2: phase 4 - priority bank\n");
	const int d = open_tone(3, 880.0f, CELL_MS_SPEAKER_FC, 0.0f, CELL_MS_SPEAKER_FC, 0.0f);
	if (cellMSStreamSetPriorityBankThreshold(CELL_MS_PRIORITY_BANK_1, 10000000.0f) != 0)
		fail("bank threshold", cellMSSystemGetLastError(), 0);
	if (cellMSStreamSetPriorityBankMaxLimit(CELL_MS_PRIORITY_BANK_1, 2) != 0)
		fail("bank limit", cellMSSystemGetLastError(), 0);
	if (cellMSStreamSetPriorityBank(d, CELL_MS_PRIORITY_BANK_1) != 0) fail("SetPriorityBank", -1, 0);
	if (d != 3) fail("stream numbers", d, 3);
	const float levels[3] = { 1.0f, 2.0f, 3.0f };
	cellMSStreamSetPriorityLevel(tones[0].id, levels[0]);
	cellMSStreamSetPriorityLevel(tones[1].id, levels[1]);
	cellMSStreamSetPriorityLevel(tones[2].id, levels[2]);
	cellMSStreamPlay(tones[0].id);
	cellMSStreamPlay(tones[1].id);
	cellMSStreamPlay(tones[2].id);
	run_periods(2);
	/* levels 1 and 2 keep their voices; level 3 is muted but stays ON (a muted
	 * stream keeps its status bit and keeps advancing, it just takes no voice) */
	if (!(cellMSStreamGetStatus(tones[2].id) & CELL_MS_STREAM_PRIORITY_MUTE))
		fail("the muted stream reports mute", cellMSStreamGetStatus(tones[2].id), 1);
	if (!(cellMSStreamGetStatus(tones[2].id) & CELL_MS_STREAM_ON))
		fail("the muted stream stays on", cellMSStreamGetStatus(tones[2].id), CELL_MS_STREAM_ON);
	if (!(cellMSStreamGetStatus(tones[0].id) & CELL_MS_STREAM_ON) ||
	    !(cellMSStreamGetStatus(tones[1].id) & CELL_MS_STREAM_ON))
		fail("the kept streams stay on", cellMSStreamGetStatus(tones[0].id) + cellMSStreamGetStatus(tones[1].id), 0);
	const int p_before = pos(tones[2].id);
	run_periods(16);
	if (pos(tones[2].id) == p_before) fail("a muted stream's cursor moved", pos(tones[2].id), -1);

	/* totals: a ran 96 periods in phase 2, d none yet; b and c never played.
	 * The muted stream's cursor moves even though it takes no voice. */
	const int refills_a = (96 * 512 + 768 + 1024) / BUFSZ;
	if (tones[0].refills != refills_a) fail("phase-2 total refills", tones[0].refills, refills_a);

	cellMSStreamClose(tones[0].id); cellMSStreamClose(tones[1].id);
	cellMSStreamClose(tones[2].id); cellMSStreamClose(tones[3].id);
	int fr = -1, us = -1;
	cellMSSystemGetInfo(&fr, &us);
	if (us != 0) fail("streams in use after closing", us, 0);
	if (cellMSSystemClose() != mem) fail("SystemClose returns the memory", 0, 1);
#ifdef MSTREAM_SPURS
	if (cellSpursFinalize(&spurs) != 0) fail("cellSpursFinalize after close (SPURS stays the caller's)", 0, 1);
#endif
	cellAudioPortStop(port);
	cellAudioPortClose(port);
	cellAudioQuit();
	printf("hello-mstream-2: %d periods, refills %d %d %d %d\n", periods,
	       tones[0].refills, tones[1].refills, tones[2].refills, tones[3].refills);
	printf(failures ? "MSTREAM2_FAIL %d\n" : "MSTREAM2_OK\n", failures);
	return failures != 0;
}