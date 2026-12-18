/* hello-mstream-1 - MultiStream: two tones, a chord, pause and fade.
 *
 * Opens an 8-channel cellAudio port, hands it to libmstream, and plays
 * self-generated 16-bit mono tones:
 *   1. 440 Hz on the left speaker            (1.5 s)
 *   2. 554 Hz on the right speaker           (1.5 s)
 *   3. a chord: both plus 659 Hz centre      (2 s)
 *   4. the 440 Hz stream paused, then resumed (0.5 s each)
 *   5. every stream fades to silence         (1 s)
 * Each stream refills the buffer it just finished from its callback (two 8192-byte
 * buffers, continuous phase).  The loop mixes one period (512 frames, two audio
 * blocks) each time the port has played two blocks.
 *
 * Checks: every playing stream consumes 1024 bytes per period; one refill per 8
 * periods; a paused stream's position does not move; the system reports the open
 * streams.  Prints MSTREAM1_OK, or MSTREAM1_FAIL with the first problem. */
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
#define PERIOD_BYTES 1024            /* 512 frames of 16-bit mono */
#define NSTREAM 3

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
	if (failures++ < 5) printf("MSTREAM1_FAIL %s (%d, expected %d)\n", what, a, b);
}

/* fill `dst` with the next BUFSZ bytes of the tone: big-endian 16-bit samples */
static void render(tone_t *t, uint8_t *dst)
{
	const float step = 6.2831853f * t->freq / (float)RATE;
	for (int i = 0; i < BUFSZ / 2; i++) {
		const int16_t v = (int16_t)(9000.0f * sinf(t->phase));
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

/* mix one period once the port has played two more blocks; returns periods run */
static int periods;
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

/* Sulpha is the PC program that shows a title's sound system.  Titles start it and
 * name their streams; with no PC connected the link stays inactive and the sound
 * is the same. */
static char sulpha_memory[1024 * 1024] __attribute__((aligned(16)));
static void name_streams(int a, int b, int c)
{
	int id;
	if (cellMSSulphaInit(sulpha_memory, (int)sizeof sulpha_memory, 3) != 0) {
		fail("SulphaInit", cellMSSystemGetLastError(), 0);
		return;
	}
	if ((id = cellMSSulphaDECI3Start()) != 0) fail("SulphaDECI3Start", id, 0);
	if (cellMSSulphaGetStatus() != CELL_MS_SULPHA_ENABLED_INACTIVE) fail("Sulpha status", cellMSSulphaGetStatus(), CELL_MS_SULPHA_ENABLED_INACTIVE);
	if ((id = cellMSSulphaNameObject(CELL_MS_SULPHA_NAMED_TYPE_STREAM, a, "440 Hz")) != 0) fail("name of stream a", id, 0);
	if ((id = cellMSSulphaNameObject(CELL_MS_SULPHA_NAMED_TYPE_STREAM, b, "554 Hz")) != 1) fail("name of stream b", id, 1);
	if ((id = cellMSSulphaNameObject(CELL_MS_SULPHA_NAMED_TYPE_STREAM, c, "third tone")) != 2) fail("name of stream c", id, 2);
	if ((id = cellMSSulphaNameObject(CELL_MS_SULPHA_NAMED_TYPE_SUB, 0, "no ID left")) != -1) fail("a fourth name", id, -1);
	cellMSSulphaAddComment("phases start");
	printf("hello-mstream-1: Sulpha ready, 3 streams named, no PC connected\n");
}

int main(void)
{
	printf("hello-mstream-1: start\n");
	if (cellAudioInit() != 0) { printf("MSTREAM1_FAIL cellAudioInit\n"); return 1; }
	printf("hello-mstream-1: output channels %d\n", cellMSSystemConfigureSysUtilEx(CELL_MS_AUDIOMODESELECT_SUPPORTSLPCM));
	CellAudioPortParam param;
	memset(&param, 0, sizeof param);
	param.nChannel = CELL_AUDIO_PORT_8CH; param.nBlock = CELL_AUDIO_BLOCK_8;
	uint32_t port = 0;
	if (cellAudioPortOpen(&param, &port) != 0) { printf("MSTREAM1_FAIL cellAudioPortOpen\n"); return 1; }
	CellAudioPortConfig pcfg;
	memset(&pcfg, 0, sizeof pcfg);
	cellAudioGetPortConfig(port, &pcfg);
	read_index = (const volatile uint64_t *)(uintptr_t)pcfg.readIndexAddr;
	if (cellMSSystemConfigureLibAudio(&param, &pcfg) != 0) fail("ConfigureLibAudio", cellMSSystemGetLastError(), 0);

	/* the mixer runs on an SPU thread: make the SPUs available first (once per process) */
	sys_spu_initialize(6, 0);
	CellMSSystemConfig cfg = { 8, 1, 0, 0 };
	const int need = cellMSSystemGetNeededMemorySize(&cfg);
	void *mem = memalign(128, (size_t)need);
#ifdef MSTREAM_SPURS
	/* the SPURS build: the application owns SPURS; the mixer adds a taskset to it */
	static CellSpurs spurs __attribute__((aligned(CELL_SPURS_ALIGN)));
	static const uint8_t prio[8] = { 1, 1, 1, 1, 1, 1, 1, 1 };
	if (cellSpursInitialize(&spurs, 1, 100, 2, false) != 0) { printf("MSTREAM1_FAIL cellSpursInitialize\n"); return 1; }
	if (cellMSSystemInitSPURS(mem, &cfg, &spurs, prio) != 0) { printf("MSTREAM1_FAIL init %d\n", cellMSSystemGetLastError()); return 1; }
#else
	if (cellMSSystemInitSPUThread(mem, &cfg, 100) != 0) { printf("MSTREAM1_FAIL init %d\n", cellMSSystemGetLastError()); return 1; }
#endif
	/* buses pass nothing until they have a volume: give the master bus unity on every speaker */
	static float unity[64];
	for (int i = 0; i < 8; i++) unity[i * 8 + i] = 1.0f;
	if (cellMSCoreSetVolume64(CELL_MS_MASTER_BUS, CELL_MS_DRY, unity) != 0) {
		printf("MSTREAM1_FAIL master volume %d\n", cellMSSystemGetLastError());
		return 1;
	}
	cellAudioPortStart(port);
	last_block = *read_index % 8u;

	const int a = open_tone(0, 440.0f, CELL_MS_SPEAKER_FL, 1.0f, CELL_MS_SPEAKER_FR, 0.0f);
	const int b = open_tone(1, 554.37f, CELL_MS_SPEAKER_FL, 0.0f, CELL_MS_SPEAKER_FR, 1.0f);
	const int c = open_tone(2, 659.25f, CELL_MS_SPEAKER_FL, 0.5f, CELL_MS_SPEAKER_FR, 0.5f);
	int fr = -1, us = -1;
	cellMSSystemGetInfo(&fr, &us);
	if (us != 3 || fr != 5) fail("streams in use after opening three", us, 3);

	name_streams(a, b, c);
	printf("hello-mstream-1: phase 1 - 440 Hz left\n");
	cellMSStreamPlay(a);
	run_periods(141);                       /* about 1.5 s */
	printf("hello-mstream-1: phase 2 - 554 Hz right\n");
	cellMSCoreSetPause(a, CELL_MS_PAUSED);
	cellMSStreamPlay(b);
	run_periods(141);
	printf("hello-mstream-1: phase 3 - chord\n");
	cellMSCoreSetPause(a, CELL_MS_NOTPAUSED);
	cellMSStreamPlay(c);
	run_periods(188);                       /* 2 s */

	printf("hello-mstream-1: phase 4 - pause and resume 440 Hz\n");
	cellMSCoreSetPause(a, CELL_MS_PAUSED);
	if (cellMSStreamGetStatus(a) != (CELL_MS_STREAM_ON | CELL_MS_STREAM_PAUSE))
		fail("status while paused", cellMSStreamGetStatus(a), CELL_MS_STREAM_ON | CELL_MS_STREAM_PAUSE);
	const int held = pos(a);
	run_periods(47);
	if (pos(a) != held) fail("a paused stream's position moved", pos(a), held);
	cellMSCoreSetPause(a, CELL_MS_NOTPAUSED);
	run_periods(47);

	printf("hello-mstream-1: phase 5 - fade\n");
	for (int step = 9; step >= 0; step--) {
		const float g = (float)step / 10.0f;
		cellMSCoreSetVolume1(a, CELL_MS_DRY, CELL_MS_SPEAKER_FL, CELL_MS_CHANNEL_0, g);
		cellMSCoreSetVolume1(b, CELL_MS_DRY, CELL_MS_SPEAKER_FR, CELL_MS_CHANNEL_0, g);
		cellMSCoreSetVolume1(c, CELL_MS_DRY, CELL_MS_SPEAKER_FL, CELL_MS_CHANNEL_0, 0.5f * g);
		cellMSCoreSetVolume1(c, CELL_MS_DRY, CELL_MS_SPEAKER_FR, CELL_MS_CHANNEL_0, 0.5f * g);
		run_periods(9);
	}

	/* periods each stream was playing and unpaused: a 141+188+47 (phase 2 and the
	 * phase-4 pause excluded), b 141+188+47+47+90, c 188+47+47+90 */
	const int played_a = 141 + 188 + 47 + 90, played_b = 141 + 188 + 47 + 47 + 90, played_c = 188 + 47 + 47 + 90;
	const int played[NSTREAM] = { played_a, played_b, played_c };
	for (int i = 0; i < NSTREAM; i++) {
		const int want = played[i] * PERIOD_BYTES / BUFSZ;   /* whole buffers finished */
		if (tones[i].refills != want) fail("refills (one per 8 periods)", tones[i].refills, want);
	}
	cellMSStreamClose(a); cellMSStreamClose(b); cellMSStreamClose(c);
	cellMSSulphaShutdown();                 /* sulpha_memory is free again from here */
	if (cellMSSulphaGetStatus() != CELL_MS_SULPHA_NOT_ENABLED) fail("Sulpha after shutdown", cellMSSulphaGetStatus(), 0);
	cellMSSystemGetInfo(&fr, &us);
	if (us != 0) fail("streams in use after closing", us, 0);
	if (cellMSSystemClose() != mem) fail("SystemClose returns the memory", 0, 1);
#ifdef MSTREAM_SPURS
	if (cellSpursFinalize(&spurs) != 0) fail("cellSpursFinalize after close (SPURS stays the caller's)", 0, 1);
#endif
	cellAudioPortStop(port);
	cellAudioPortClose(port);
	cellAudioQuit();
	printf("hello-mstream-1: %d periods, refills %d %d %d\n", periods, tones[0].refills, tones[1].refills, tones[2].refills);
	printf(failures ? "MSTREAM1_FAIL %d\n" : "MSTREAM1_OK\n", failures);
	return failures != 0;
}
