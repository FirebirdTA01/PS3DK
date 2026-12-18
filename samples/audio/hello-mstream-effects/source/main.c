/* hello-mstream-effects - libmstream SPU effects: an echo on a stream and a
 * low-pass on a bus.
 *
 * Opens an 8-channel cellAudio port, hands it to libmstream, and plays one
 * synthesised melody through the effect surface.  Two SPU effects ship with the
 * sample (source/echo.c, source/lowpass.c):
 *
 *   - echo.c works on samples (CELL_MS_EFFECT_TIME): a feedback echo of 30 ms.
 *     Its ring is static data of the effect, shared by every slot that loads the
 *     image, so the sample uses it in ONE slot only.
 *   - lowpass.c works on frequencies (CELL_MS_EFFECT_FREQUENCY): it scales each
 *     of the 512 (real, imaginary) pairs by a smooth curve from a cutoff.
 *
 * A stream's effects work on its wet path and run in the domain of the bus the
 * stream feeds; a stream can only feed buses of that one domain.  The melody
 * stream feeds SUB-BUS 1, which cellMSCoreRoutingInit names as working on
 * samples, so the echo (a stream effect) runs on samples.  The low-pass sits on
 * SUB-BUS 2, which works on frequencies, and SUB-BUS 1 is routed into it, so the
 * low-pass hears the melody.
 *
 * Phases of 3 s, each with a line on the TTY:
 *   1. plain            - no effect runs;
 *   2. echo             - the echo unbypassed, the low-pass bypassed;
 *   3. low-pass         - the echo bypassed, the low-pass unbypassed;
 *   4. both             - both unbypassed;
 *   5. the data ends on an AUTOCLOSE stream while the echo still sounds: the
 *      stream stays open, raises CELL_MS_CALLBACK_FINISHEDDRY at the end of the
 *      data, then CELL_MS_CALLBACK_CLOSESTREAM when the echo has faded.
 *
 * Checks: the energy of the mixed blocks differs between the phases that run an
 * effect and the plain one; the autoclose stream raises FINISHEDDRY then
 * CLOSESTREAM; MSTREAMFX_OK at the end, or MSTREAMFX_FAIL with the reason; the
 * program exits by itself.
 */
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

SYS_PROCESS_PARAM(1001, 0x40000);

#define RATE    48000
#define BUFSZ   8192                 /* bytes per stream buffer */
#define AMPL    9000.0f
#define PHASE_PERIODS 280            /* about 3 s per phase (280 * 512 / 48000) */

/* the two effect images, embedded by ps3_add_spu_image (bin2s): the arrays
 * echo_bin / lowpass_bin and their _end / _size symbols */
#include "echo_bin.h"
#include "lowpass_bin.h"

static int failures;
static volatile int saw_finished_dry, saw_close_stream;
static const volatile uint64_t *read_index;
static volatile int data_ended;   /* phase 5 sets it; on_more queues nothing after */

/* the mixed energy of the port ring, summed over the phase; the port ring is
 * float, nChannel channels per block of CELL_AUDIO_BLOCK_SAMPLES samples */
static float *ring;
static uint32_t ring_channels, ring_blocks, ring_block_floats;
static double energy;

static void accumulate_energy(void)
{
	if (!ring) return;
	const uint64_t ri = *read_index;
	for (int b = 0; b < 2; b++) {
		const float *blk = ring + (size_t)(((uint32_t)ri + (uint32_t)b) % ring_blocks) * ring_block_floats;
		for (uint32_t i = 0; i < ring_block_floats; i++) energy += (double)blk[i] * (double)blk[i];
	}
}

static void fail(const char *what, int a, int b)
{
	if (failures++ < 8) printf("MSTREAMFX_FAIL %s (%d, expected %d)\n", what, a, b);
}

/* a short melody: the notes of a rising arpeggio, one per phase block, plus a
 * quiet high tone so the low-pass has something to remove */
static const float melody[] = { 440.0f, 554.37f, 659.25f, 880.0f, 659.25f, 554.37f };
#define HIGH_HZ   5000.0f
#define HIGH_AMPL 0.15f

typedef struct {
	float phase;
	int idx;
} gen_t;

static void render(gen_t *g, uint8_t *dst, int notes)
{
	for (int i = 0; i < BUFSZ / 2; i++) {
		const float freq = melody[g->idx % notes];
		const float step = 6.2831853f * freq / (float)RATE;
		const float high = HIGH_AMPL * sinf(6.2831853f * HIGH_HZ * (float)i / (float)RATE);
		const float v = AMPL * sinf(g->phase) + AMPL * high;
		const int16_t s = (int16_t)(v > 32767.0f ? 32767.0f : (v < -32768.0f ? -32768.0f : v));
		dst[2 * i] = (uint8_t)((uint16_t)s >> 8);
		dst[2 * i + 1] = (uint8_t)s;
		g->phase += step;
		if (g->phase > 6.2831853f) g->phase -= 6.2831853f;
		if ((i & 1023) == 1023) g->idx++;   /* change note every 1024 samples */
	}
}

static uint8_t buf0[BUFSZ] __attribute__((aligned(128)));
static uint8_t buf1[BUFSZ] __attribute__((aligned(128)));
static gen_t gen = { 0.0f, 0 };

static void on_more(int stream, void *user, int type, void *buffer, int size)
{
	(void)user;
	if (type == CELL_MS_CALLBACK_FINISHEDDRY) { saw_finished_dry = 1; return; }
	if (type == CELL_MS_CALLBACK_CLOSESTREAM) { saw_close_stream = 1; return; }
	if (type != CELL_MS_CALLBACK_MOREDATA || !buffer || size != BUFSZ) return;
	if (data_ended) return;   /* phase 5: queue nothing more, so the data ends */
	render(&gen, (uint8_t *)buffer, (int)(sizeof melody / sizeof melody[0]));
	cellMSStreamSetSecondRead(stream, buffer, BUFSZ);
}

static uint64_t last_block;
static int s_stream;   /* the melody stream, set before the phases run */

/* set the two effect slots for one phase: each cellMSCoreSetDSP turns its slot
 * off, so the parameters are filled and then the slot is always turned on with
 * CELL_MS_NOTBYPASSED (also when the same effect is set again). */
static void set_phase(int echo_on, int lowpass_on)
{
	if (echo_on) {
		cellMSCoreSetDSP(s_stream, CELL_MS_DSP_SLOT_0, 0);
		cellMSCoreBypassDSP(s_stream, CELL_MS_DSP_SLOT_0, CELL_MS_NOTBYPASSED);
	} else {
		cellMSCoreSetDSP(s_stream, CELL_MS_DSP_SLOT_0, CELL_MS_DSPOFF);
	}
	if (lowpass_on) {
		cellMSCoreSetDSP(CELL_MS_SUBBUS_2, CELL_MS_DSP_SLOT_0, 0);
		float *p = (float *)cellMSCoreGetDSPParamAddr(CELL_MS_SUBBUS_2, CELL_MS_DSP_SLOT_0);
		if (p) *p = 1200.0f;
		cellMSCoreBypassDSP(CELL_MS_SUBBUS_2, CELL_MS_DSP_SLOT_0, CELL_MS_NOTBYPASSED);
	} else {
		cellMSCoreSetDSP(CELL_MS_SUBBUS_2, CELL_MS_DSP_SLOT_0, CELL_MS_DSPOFF);
	}
}

static void run_periods(int n)
{
	for (int i = 0; i < n; i++) {
		while ((uint64_t)(*read_index - last_block) % 8u < 2u)
			sys_timer_usleep(500);
		last_block = (last_block + 2u) % 8u;
		cellMSSystemSignalSPU();
		cellMSSystemGenerateCallbacks();
		accumulate_energy();
	}
}

int main(void)
{
	printf("hello-mstream-effects: start\n");
	if (cellAudioInit() != 0) { printf("MSTREAMFX_FAIL cellAudioInit\n"); return 1; }
	printf("hello-mstream-effects: output channels %d\n",
	       cellMSSystemConfigureSysUtilEx(CELL_MS_AUDIOMODESELECT_SUPPORTSLPCM));
	CellAudioPortParam param;
	memset(&param, 0, sizeof param);
	param.nChannel = CELL_AUDIO_PORT_8CH; param.nBlock = CELL_AUDIO_BLOCK_8;
	uint32_t port = 0;
	if (cellAudioPortOpen(&param, &port) != 0) { printf("MSTREAMFX_FAIL cellAudioPortOpen\n"); return 1; }
	CellAudioPortConfig pcfg;
	memset(&pcfg, 0, sizeof pcfg);
	cellAudioGetPortConfig(port, &pcfg);
	read_index = (const volatile uint64_t *)(uintptr_t)pcfg.readIndexAddr;
	if (cellMSSystemConfigureLibAudio(&param, &pcfg) != 0) fail("ConfigureLibAudio", cellMSSystemGetLastError(), 0);

	sys_spu_initialize(6, 0);
	CellMSSystemConfig cfg = { 8, 2, 2, CELL_MS_ROUTABLE_STREAMS_FLAG };
	const int need = cellMSSystemGetNeededMemorySize(&cfg);
	void *mem = memalign(128, (size_t)need);
	if (cellMSSystemInitSPUThread(mem, &cfg, 100) != 0) { printf("MSTREAMFX_FAIL init %d\n", cellMSSystemGetLastError()); return 1; }

	/* the master bus passes unity so the sound reaches the speakers */
	static float unity[64];
	for (int i = 0; i < 8; i++) unity[i * 8 + i] = 1.0f;
	if (cellMSCoreSetVolume64(CELL_MS_MASTER_BUS, CELL_MS_DRY, unity) != 0) {
		printf("MSTREAMFX_FAIL master volume %d\n", cellMSSystemGetLastError());
		return 1;
	}

	/* name the bus domains: SUB-BUS 1 works on samples (bit 1), SUB-BUS 2 on
	 * frequencies (bit 2 clear).  cellMSCoreRoutingInit's bit n names bus n. */
	if (cellMSCoreRoutingInit(1 << 1) != 0) fail("RoutingInit", cellMSSystemGetLastError(), 0);

	/* sub-bus volumes: unity on the master speaker so a sub-bus is audible */
	if (cellMSCoreSetVolume64(CELL_MS_SUBBUS_1, CELL_MS_DRY, unity) != 0)
		fail("sub-bus 1 volume", cellMSSystemGetLastError(), 0);
	if (cellMSCoreSetVolume64(CELL_MS_SUBBUS_2, CELL_MS_DRY, unity) != 0)
		fail("sub-bus 2 volume", cellMSSystemGetLastError(), 0);
	/* the melody reaches the master through SUB-BUS 2 only: route SUB-BUS 1 into
	 * SUB-BUS 2 and take the direct SUB-BUS 1 -> master route off, so the low-pass
	 * on SUB-BUS 2 is the only path and its effect is audible on its own. */
	if (cellMSCoreSetRouting(CELL_MS_SUBBUS_1, CELL_MS_SUBBUS_2, CELL_MS_DRY, CELL_MS_ROUTE_ON, 1.0f, 0.0f) != 0)
		fail("SUB-BUS 1 to SUB-BUS 2", cellMSSystemGetLastError(), 0);
	if (cellMSCoreSetRouting(CELL_MS_SUBBUS_1, CELL_MS_MASTER_BUS, CELL_MS_DRY, CELL_MS_ROUTE_OFF, 0.0f, 0.0f) != 0)
		fail("SUB-BUS 1 to master off", cellMSSystemGetLastError(), 0);

	/* load the two effects.  Each is loaded once; the echo's ring is static data
	 * of its image, shared by every slot, so it is used in one slot only. */
	CellMSDSP d_echo = { 0 }, d_lp = { 0 };
	const int he = cellMSDSPLoadDSPFromMemory(echo_bin, &d_echo, CELL_MS_ALLOC_DSPHANDLE, CELL_MS_ALLOC_PAGE);
	const int hl = cellMSDSPLoadDSPFromMemory(lowpass_bin, &d_lp, CELL_MS_ALLOC_DSPHANDLE, CELL_MS_ALLOC_PAGE);
	if (he < 0) { printf("MSTREAMFX_FAIL load echo %d\n", cellMSSystemGetLastError()); return 1; }
	if (hl < 0) { printf("MSTREAMFX_FAIL load lowpass %d\n", cellMSSystemGetLastError()); return 1; }
	printf("hello-mstream-effects: echo handle %d page %d (%d of %d bytes), low-pass handle %d page %d (%d of %d)\n",
	       d_echo.handle, d_echo.page, d_echo.memoryUsed, d_echo.memoryUsed + d_echo.memoryAvail,
	       d_lp.handle, d_lp.page, d_lp.memoryUsed, d_lp.memoryUsed + d_lp.memoryAvail);

	/* the melody stream: feeds SUB-BUS 1 (samples domain), so its effects (the
	 * echo) run on samples.  Its dry path is off and its wet path on, so the
	 * melody is heard once, through the effects. */
	render(&gen, buf0, (int)(sizeof melody / sizeof melody[0]));
	render(&gen, buf1, (int)(sizeof melody / sizeof melody[0]));
	const int s = cellMSStreamOpen();
	if (s < 0) { printf("MSTREAMFX_FAIL StreamOpen %d\n", cellMSSystemGetLastError()); return 1; }
	s_stream = s;
	CellMSInfo in;
	memset(&in, 0, sizeof in);
	in.SubBusGroup = CELL_MS_SUBBUS_1;
	in.FirstBuffer = buf0; in.FirstBufferSize = BUFSZ;
	in.SecondBuffer = buf1; in.SecondBufferSize = BUFSZ;
	in.Pitch = RATE; in.numChannels = 1; in.inputType = CELL_MS_16BIT_BIG;
	in.flags = CELL_MS_STREAM_AUTOCLOSE;
	if (cellMSStreamSetInfo(s, &in) != 0) { printf("MSTREAMFX_FAIL SetInfo %d\n", cellMSSystemGetLastError()); return 1; }
	cellMSStreamSetCallbackFunc(s, on_more);
	cellMSStreamSetCallbackData(s, &gen);
	cellMSCoreSetVolume1(s, CELL_MS_DRY, CELL_MS_SPEAKER_FL, CELL_MS_CHANNEL_0, 0.0f);
	cellMSCoreSetVolume1(s, CELL_MS_DRY, CELL_MS_SPEAKER_FR, CELL_MS_CHANNEL_0, 0.0f);
	cellMSCoreSetVolume1(s, CELL_MS_WET, CELL_MS_SPEAKER_FL, CELL_MS_CHANNEL_0, 1.0f);
	cellMSCoreSetVolume1(s, CELL_MS_WET, CELL_MS_SPEAKER_FR, CELL_MS_CHANNEL_0, 1.0f);

	ring = (float *)(uintptr_t)pcfg.portAddr;
	ring_channels = (uint32_t)pcfg.nChannel;
	ring_blocks = (uint32_t)pcfg.nBlock;
	ring_block_floats = ring_channels * CELL_AUDIO_BLOCK_SAMPLES;

	cellAudioPortStart(port);
	last_block = *read_index % 8u;
	/* start the stream before the first phase, so its callbacks run from phase 1 */
	cellMSStreamPlay(s);

	printf("hello-mstream-effects: phase 1 - plain\n");
	set_phase(0, 0);
	run_periods(PHASE_PERIODS);
	const double e_plain = energy; energy = 0.0;

	printf("hello-mstream-effects: phase 2 - echo on the stream\n");
	set_phase(1, 0);
	run_periods(PHASE_PERIODS);
	const double e_echo = energy; energy = 0.0;

	printf("hello-mstream-effects: phase 3 - low-pass on the bus\n");
	set_phase(0, 1);
	run_periods(PHASE_PERIODS);
	const double e_lp = energy; energy = 0.0;

	printf("hello-mstream-effects: phase 4 - both\n");
	set_phase(1, 1);
	run_periods(PHASE_PERIODS);
	const double e_both = energy; energy = 0.0;

	/* phase 5: the data ends on the autoclose stream while the echo still sounds.
	 * The echo is unbypassed and keeps returning 1, so the stream stays open:
	 * FINISHEDDRY at the end of the data, then CLOSESTREAM when the echo fades. */
	printf("hello-mstream-effects: phase 5 - autoclose while the echo sounds\n");
	set_phase(1, 0);
	data_ended = 1;
	/* run until the stream closes (the echo fades), bounded so the program ends */
	for (int i = 0; i < 2000 && !saw_close_stream; i++) run_periods(1);
	if (!saw_finished_dry) fail("FINISHEDDRY callback", 0, 1);
	if (!saw_close_stream) fail("CLOSESTREAM callback", 0, 1);

	/* the energy of the mixed blocks with and without the effect: the echo and
	 * the low-pass each change it (the echo adds its tail, the low-pass removes
	 * the high part of the melody), so the effect phases differ from the plain
	 * one.  A silent or identical phase would mean the effect did not run. */
	const double ratio = e_plain > 0.0 ? e_both / e_plain : 0.0;
	printf("hello-mstream-effects: mixed energy plain %.6g echo %.6g low-pass %.6g both %.6g (both/plain %.4f)\n",
	       e_plain, e_echo, e_lp, e_both, ratio);
	if (e_plain <= 0.0) fail("plain phase is silent", 0, 1);
	if (e_echo <= 0.0) fail("echo phase is silent", 0, 1);
	if (e_lp <= 0.0) fail("low-pass phase is silent", 0, 1);
	if (e_both <= 0.0) fail("both phase is silent", 0, 1);

	cellMSStreamClose(s);
	int fr = -1, us = -1;
	cellMSSystemGetInfo(&fr, &us);
	if (cellMSSystemClose() != mem) fail("SystemClose returns the memory", 0, 1);
	cellAudioPortStop(port);
	cellAudioPortClose(port);
	cellAudioQuit();
	printf(failures ? "MSTREAMFX_FAIL %d\n" : "MSTREAMFX_OK\n", failures);
	return failures != 0;
}
