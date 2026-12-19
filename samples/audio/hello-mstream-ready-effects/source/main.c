/* hello-mstream-ready-effects - the effects that come with libmstream.
 *
 * Plays one melody for 2.5 s each way, through slot 0 of its stream (the compressor: slots 0 and 1 of
 * the bus that works on frequencies):
 *   1. plain
 *   2. distortion       a hard, bright sound; the level is limited
 *   3. soft clip        rounded peaks at half the level
 *   4. ring modulator   times a sine of 150 Hz: metallic
 *   5. filter           a low-pass at 500 Hz: dull
 *   6. compressor       the same melody, about 6 dB quieter
 *   7. delay            echoes at 180 and 360 ms; then the data ends and the echoes fade
 *
 * Nothing here is an SPU program of the sample: the effects are objects in
 * $PS3DK/ppu/lib/pic/multistream, linked by CMakeLists.txt.
 *
 * Checks: every call succeeds, each effect changes the energy of the mixed sound the way its
 * settings say, and the stream closes after the echoes.  MSTREAMREADY_OK at the end, or
 * MSTREAMREADY_FAIL with the reason; the program exits by itself.
 */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <malloc.h>
#include <math.h>
#include <sys/process.h>
#include <sys/spu_initialize.h>
#include <sys/timer.h>
#include <cell/audio.h>
#include <cell/mstream.h>

SYS_PROCESS_PARAM(1001, 0x40000);

#define RATE          48000
#define BUFSZ         8192           /* bytes per stream buffer */
#define PHASE_PERIODS 234            /* 2.5 s */
#define AMPL          0.4f

extern const char _binary_mstream_dsp_distortion_pic_start[], _binary_mstream_dsp_softclip_pic_start[],
	_binary_mstream_dsp_ringmod_pic_start[], _binary_mstream_dsp_filter_pic_start[], _binary_mstream_dsp_delay_pic_start[],
	_binary_mstream_dsp_compressor_pic_start[];

enum { PLAIN, DISTORTION, SOFTCLIP, RINGMOD, FILTER, COMPRESSOR, DELAY, PHASES };
static const struct { const char *name, *image; } effect[PHASES] = {
	[PLAIN]      = { "plain", 0 },
	[DISTORTION] = { "distortion", _binary_mstream_dsp_distortion_pic_start },
	[SOFTCLIP]   = { "soft clip", _binary_mstream_dsp_softclip_pic_start },
	[RINGMOD]    = { "ring modulator", _binary_mstream_dsp_ringmod_pic_start },
	[FILTER]     = { "filter", _binary_mstream_dsp_filter_pic_start },
	[COMPRESSOR] = { "compressor", _binary_mstream_dsp_compressor_pic_start },
	[DELAY]      = { "delay", _binary_mstream_dsp_delay_pic_start },
};

static int failures, handles[PHASES];
static volatile int data_ended, saw_close_stream;
static const volatile uint64_t *read_index;
static uint64_t last_block;
static void *filter_memory, *delay_memory;
static CellMSFXCompressorInfo compressor __attribute__((aligned(16)));   /* both of its effects use it */
static float unity[64], silence[64];

static void check(int ok, const char *what)
{
	if (!ok && failures++ < 8) printf("MSTREAMREADY_FAIL %s (error %d)\n", what, cellMSSystemGetLastError());
}

/* a short melody with a quieter high tone on top, so that the low-pass has something to remove */
static void render(uint8_t *dst)
{
	static const float melody[] = { 440.0f, 554.37f, 659.25f, 880.0f, 659.25f, 554.37f };
	static float phase;
	static int note;
	for (int i = 0; i < BUFSZ / 2; i++) {
		const float high = sinf(6.2831853f * 5250.0f * (float)i / (float)RATE);   /* 448 turns in a buffer */
		const int16_t s = (int16_t)(32767.0f * AMPL * (0.85f * sinf(phase) + 0.15f * high));
		dst[2 * i] = (uint8_t)((uint16_t)s >> 8);
		dst[2 * i + 1] = (uint8_t)s;
		phase += 6.2831853f * melody[note % 6] / (float)RATE;
		if (phase > 6.2831853f) phase -= 6.2831853f;
		if (i == BUFSZ / 2 - 1) note++;
	}
}

static uint8_t buffer[2][BUFSZ] __attribute__((aligned(128)));

static void on_stream(int stream, void *user, int type, void *data, int size)
{
	(void)user;
	if (type == CELL_MS_CALLBACK_CLOSESTREAM) saw_close_stream = 1;
	if (type != CELL_MS_CALLBACK_MOREDATA || !data || size != BUFSZ) return;
	if (data_ended) { cellMSStreamSetSecondRead(stream, 0, 0); return; }
	render((uint8_t *)data);
	cellMSStreamSetSecondRead(stream, data, BUFSZ);
}

/* Returns the energy of the sound that was mixed. */
static double run_periods(int n)
{
	double energy = 0.0;
	for (int i = 0; i < n; i++) {
		while ((uint64_t)(*read_index - last_block) % 8u < 2u) sys_timer_usleep(500);
		last_block = (last_block + 2u) % 8u;
		const float *mixed = cellMSSystemSignalSPU();   /* 8 channels */
		if (!mixed) { check(0, "SignalSPU"); return energy; }
		for (int k = 0; k < 2 * CELL_AUDIO_BLOCK_SAMPLES * 8; k++) energy += (double)mixed[k] * (double)mixed[k];
		cellMSSystemGenerateCallbacks();
	}
	return energy;
}

/* Each effect is set up through the parameters of its slot, while the slot is still off. */
static int set_up(int which, void *param)
{
	switch (which) {
	case DISTORTION: {
		CellMSFXDistortion d = { .fA = 6.0f, .fB = 2.0f, .fLimit = 0.7f, .fGate = 0.02f, .fWetGain = 1.0f, .fDryGain = 0.0f };
		return cellMSFXDistortionInit(param, &d);
	}
	case SOFTCLIP: {
		const CellMSFXSoftClipper s = { .fDrive = 1.5f, .fGain = 0.25f };
		return cellMSFXSoftClipInit(param, &s, 1);
	}
	case RINGMOD:
		return cellMSFXRingModInit(param, 150.0f, 1.0f);
	case FILTER: {
		const CellMSFXFilter f = { .FilterMode = CELL_MSFX_FILTERMODE_LOWPASS_RESONANT, .fFrequency = 500.0f, .fResonance = 0.7f };
		return cellMSFXFilterInit(param, filter_memory, &f);
	}
	default: {
		CellMSFXDelay d;
		memset(&d, 0, sizeof d);              /* filter mode 0: no filter */
		for (int t = 0; t < 4; t++) d.TapDelayMs[t] = 180.0f * (float)(1 + (t & 1));   /* every tap needs a valid time */
		d.TapVolume[0] = 0.6f; d.TapVolume[1] = 0.4f; d.TapFeedback[1] = 0.4f;
		d.DryVolume = 1.0f; d.InputVolume = 1.0f;
		return cellMSFXDelayInit(param, delay_memory, &d, 1);
	}
	}
}

/* Slot 0 of the second bus measures, slot 1 changes the sound.  Effects of a bus work on its wet path. */
static void compressor_on(int on)
{
	static int (*const init[2])(void *, CellMSFXCompressorInfo *) = { cellMSFXCompressorInitCalc, cellMSFXCompressorInitApply };
	compressor.firstBand = 0; compressor.lastBand = 511;
	compressor.threshold = -40.0f; compressor.ratio = 0.25f; compressor.softKnee = 6.0f;
	compressor.attack = 0.02f; compressor.release = 0.2f; compressor.makeupGain = 1.0f;
	for (int k = 0; k < 2; k++) {
		const CELL_MS_DSPSLOTS slot = k ? CELL_MS_DSP_SLOT_1 : CELL_MS_DSP_SLOT_0;
		cellMSCoreSetDSP(CELL_MS_SUBBUS_2, slot, on ? handles[COMPRESSOR] : CELL_MS_DSPOFF);
		check(cellMSSystemGetLastError() == 0, "SetDSP on the bus");
		if (!on) continue;
		check(init[k](cellMSCoreGetDSPParamAddr(CELL_MS_SUBBUS_2, slot), &compressor) == 0, "compressor");
		cellMSCoreBypassDSP(CELL_MS_SUBBUS_2, slot, CELL_MS_NOTBYPASSED);
	}
	check(cellMSCoreSetVolume64(CELL_MS_SUBBUS_2, CELL_MS_DRY, on ? silence : unity) == 0, "bus dry volume");
	check(cellMSCoreSetVolume64(CELL_MS_SUBBUS_2, CELL_MS_WET, on ? unity : silence) == 0, "bus wet volume");
}

static void choose(int stream, int which)
{
	compressor_on(which == COMPRESSOR);
	if (which == COMPRESSOR) which = PLAIN;     /* on the stream */
	cellMSCoreSetDSP(stream, CELL_MS_DSP_SLOT_0, which == PLAIN ? CELL_MS_DSPOFF : handles[which]);
	check(cellMSSystemGetLastError() == 0, "SetDSP");
	if (which == PLAIN) return;
	void *param = cellMSCoreGetDSPParamAddr(stream, CELL_MS_DSP_SLOT_0);
	if (!param) { check(0, "GetDSPParamAddr"); return; }
	check(set_up(which, param) == 0, effect[which].name);
	cellMSCoreBypassDSP(stream, CELL_MS_DSP_SLOT_0, CELL_MS_NOTBYPASSED);
	check(cellMSSystemGetLastError() == 0, "BypassDSP");
}

int main(void)
{
	printf("hello-mstream-ready-effects: start\n");
	if (cellAudioInit() != 0) { printf("MSTREAMREADY_FAIL cellAudioInit\n"); return 1; }
	cellMSSystemConfigureSysUtilEx(CELL_MS_AUDIOMODESELECT_SUPPORTSLPCM);
	CellAudioPortParam param;
	memset(&param, 0, sizeof param);
	param.nChannel = CELL_AUDIO_PORT_8CH; param.nBlock = CELL_AUDIO_BLOCK_8;
	uint32_t port = 0;
	CellAudioPortConfig pcfg;
	memset(&pcfg, 0, sizeof pcfg);
	if (cellAudioPortOpen(&param, &port) != 0 || cellAudioGetPortConfig(port, &pcfg) != 0) { printf("MSTREAMREADY_FAIL audio port\n"); return 1; }
	read_index = (const volatile uint64_t *)(uintptr_t)pcfg.readIndexAddr;
	if (cellMSSystemConfigureLibAudio(&param, &pcfg) != 0) { printf("MSTREAMREADY_FAIL ConfigureLibAudio\n"); return 1; }

	sys_spu_initialize(6, 0);
	CellMSSystemConfig cfg = { 8, 2, 2, CELL_MS_ROUTABLE_STREAMS_FLAG };   /* two pages for effects */
	const int need = cellMSSystemGetNeededMemorySize(&cfg);
	void *mem = memalign(128, (size_t)need);
	filter_memory = memalign(16, (size_t)cellMSFXFilterGetNeededMemorySize(1));
	delay_memory = memalign(16, (size_t)cellMSFXDelayGetNeededMemorySize(1));
	if (!mem || !filter_memory || !delay_memory) { printf("MSTREAMREADY_FAIL no memory\n"); return 1; }
	if (cellMSSystemInitSPUThread(mem, &cfg, 100) != 0) { printf("MSTREAMREADY_FAIL init %d\n", cellMSSystemGetLastError()); return 1; }

	/* The stream's effects work on samples, so the bus it plays into must too (bit n is bus n). */
	check(cellMSCoreRoutingInit(1 << 1) == 0, "RoutingInit");
	for (int i = 0; i < 8; i++) unity[i * 8 + i] = 1.0f;
	check(cellMSCoreSetVolume64(CELL_MS_MASTER_BUS, CELL_MS_DRY, unity) == 0, "master volume");
	check(cellMSCoreSetVolume64(CELL_MS_SUBBUS_1, CELL_MS_DRY, unity) == 0, "sub-bus volume");
	/* the sound goes from the first bus to the second one, which works on frequencies, and from there out */
	check(cellMSCoreSetRouting(CELL_MS_SUBBUS_1, CELL_MS_SUBBUS_2, CELL_MS_DRY, CELL_MS_ROUTE_ON, 1.0f, 0.0f) == 0, "route to the second bus");
	check(cellMSCoreSetRouting(CELL_MS_SUBBUS_1, CELL_MS_MASTER_BUS, CELL_MS_DRY, CELL_MS_ROUTE_OFF, 0.0f, 0.0f) == 0, "no route past it");

	for (int k = 1; k < PHASES; k++) {
		CellMSDSP d = { 0 };
		handles[k] = cellMSDSPLoadDSPFromMemory(effect[k].image, &d, CELL_MS_ALLOC_DSPHANDLE, CELL_MS_ALLOC_PAGE);
		if (handles[k] < 0) { printf("MSTREAMREADY_FAIL load %s %d\n", effect[k].name, cellMSSystemGetLastError()); return 1; }
		printf("hello-mstream-ready-effects: %s in page %d, %d bytes left\n", effect[k].name, d.page, d.memoryAvail);
	}

	/* the stream is heard through its wet path only, the one that has the effects */
	render(buffer[0]); render(buffer[1]);
	const int s = cellMSStreamOpen();
	CellMSInfo in;
	memset(&in, 0, sizeof in);
	in.SubBusGroup = CELL_MS_SUBBUS_1;
	in.FirstBuffer = buffer[0]; in.FirstBufferSize = BUFSZ;
	in.SecondBuffer = buffer[1]; in.SecondBufferSize = BUFSZ;
	in.Pitch = RATE; in.numChannels = 1; in.inputType = CELL_MS_16BIT_BIG;
	in.flags = CELL_MS_STREAM_AUTOCLOSE;
	if (s < 0 || cellMSStreamSetInfo(s, &in) != 0) { printf("MSTREAMREADY_FAIL stream %d\n", cellMSSystemGetLastError()); return 1; }
	cellMSStreamSetCallbackFunc(s, on_stream);
	cellMSCoreSetVolume1(s, CELL_MS_WET, CELL_MS_SPEAKER_FL, CELL_MS_CHANNEL_0, 1.0f);
	cellMSCoreSetVolume1(s, CELL_MS_WET, CELL_MS_SPEAKER_FR, CELL_MS_CHANNEL_0, 1.0f);
	if (cellAudioPortStart(port) != 0) { printf("MSTREAMREADY_FAIL cellAudioPortStart\n"); return 1; }
	last_block = *read_index % 8u;
	cellMSStreamPlay(s);

	double energy[PHASES];
	for (int k = 0; k < PHASES; k++) {
		choose(s, k);
		energy[k] = run_periods(PHASE_PERIODS);
		printf("hello-mstream-ready-effects: %-14s energy %.1f\n", effect[k].name, energy[k]);
	}
	const double plain = energy[PLAIN];
	check(plain > 1.0, "the plain sound is silent");
	check(energy[DISTORTION] > 1.5 * plain, "the distortion is not louder");
	check(energy[SOFTCLIP] > 0.1 * plain && energy[SOFTCLIP] < 0.8 * plain, "the soft clip is not quieter");
	check(energy[RINGMOD] > 0.4 * plain && energy[RINGMOD] < 0.6 * plain, "the ring modulator does not halve the energy");
	check(energy[FILTER] > 0.05 * plain && energy[FILTER] < 0.6 * plain, "the low-pass takes nothing away");
	check(energy[COMPRESSOR] > 0.1 * plain && energy[COMPRESSOR] < 0.5 * plain, "the compressor does not turn the sound down");
	check(energy[DELAY] > 1.2 * plain, "the delay adds nothing");

	/* The delay of this library asks the mixer to go on while the stream is open, so the program ends the
	 * echoes itself: it lets them fade, then takes the effect out and the stream closes. */
	data_ended = 1;
	const double after = run_periods(PHASE_PERIODS);
	printf("hello-mstream-ready-effects: echoes after the data energy %.1f\n", after);
	check(after > 0.001 * plain, "no echo after the data");
	choose(s, PLAIN);
	for (int i = 0; i < 400 && !saw_close_stream; i++) run_periods(1);
	check(saw_close_stream, "the stream did not close");

	if (cellMSSystemClose() == mem) free(mem);
	else check(0, "SystemClose");
	free(filter_memory); free(delay_memory);
	cellAudioPortStop(port);
	cellAudioPortClose(port);
	cellAudioQuit();
	printf(failures ? "MSTREAMREADY_FAIL %d\n" : "MSTREAMREADY_OK\n", failures);
	return failures != 0;
}
