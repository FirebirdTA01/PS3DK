/* hello-mstream-bus-effects - the ready-made effects of libmstream for whole buses.
 *
 * Plays one melody for 2.5 s each way, twice as loud on the left as on the right:
 *   1. plain             the level meter measures it
 *   2. parametric EQ     two low-passes at 500 Hz in a row and a cut at 660 Hz: dull
 *   3. compressor        on samples; both sides follow the louder one, so the balance stays
 *   4. graphic EQ        everything below 2000 Hz at half the level: thin
 *   5. compressor        on bands; each side on its own, so the balance gets narrower
 *   6. send and return   the melody sends a part of itself to an echo on another bus; then the
 *                        melody stops and the echoes fade
 *   7. reverb            the same with a large room instead of the echo
 *
 * SUB-BUS 1 works on samples (1, 2, 3, 6 and 7), SUB-BUS 2 on frequencies (4 and 5).  A stream feeds
 * buses of one kind only, so each of the two has a stream of its own and one of them is heard at a
 * time.  SUB-BUS 3 has the echo or the room that others may share.
 *
 * Checks: every call succeeds, the energy and the balance of the mixed sound change the way the
 * settings say, and the meter shows the level that was played.  MSTREAMBUS_OK at the end, or
 * MSTREAMBUS_FAIL with the reason; the program exits by itself.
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
#define SIDES         2              /* left and right */

extern const char _binary_mstream_dsp_para_eq_pic_start[], _binary_mstream_dsp_eq_pic_start[],
	_binary_mstream_dsp_meter_pic_start[], _binary_mstream_dsp_multi_compressor_pic_start[],
	_binary_mstream_dsp_multi_compressor_TD_pic_start[], _binary_mstream_dsp_aux_send_pic_start[],
	_binary_mstream_dsp_aux_return_pic_start[], _binary_mstream_dsp_delay_pic_start[], _binary_mstream_dsp_reverb_pic_start[];

enum { PARA_EQ, EQ, METER, COMPRESSOR, COMPRESSOR_TD, AUX_SEND, AUX_RETURN, DELAY, REVERB, EFFECTS };
static const struct { const char *name, *image; } effect[EFFECTS] = {
	[PARA_EQ]       = { "parametric EQ", _binary_mstream_dsp_para_eq_pic_start },
	[EQ]            = { "graphic EQ", _binary_mstream_dsp_eq_pic_start },
	[METER]         = { "meter", _binary_mstream_dsp_meter_pic_start },
	[COMPRESSOR]    = { "compressor on bands", _binary_mstream_dsp_multi_compressor_pic_start },
	[COMPRESSOR_TD] = { "compressor on samples", _binary_mstream_dsp_multi_compressor_TD_pic_start },
	[AUX_SEND]      = { "send", _binary_mstream_dsp_aux_send_pic_start },
	[AUX_RETURN]    = { "return", _binary_mstream_dsp_aux_return_pic_start },
	[DELAY]         = { "delay", _binary_mstream_dsp_delay_pic_start },
	[REVERB]        = { "reverb", _binary_mstream_dsp_reverb_pic_start },
};

static int failures, handles[EFFECTS];
static const volatile uint64_t *read_index;
static uint64_t last_block;

/* what the effects read and write while they play */
static float bands[512] __attribute__((aligned(16)));
static CellMSFXMeter meter[SIDES] __attribute__((aligned(16)));
static CellMSFXCompressorInfo record[SIDES] __attribute__((aligned(16)));
static void *para_eq_memory, *send_memory, *return_memory, *delay_memory, *reverb_memory;

static void check(int ok, const char *what)
{
	if (!ok && failures++ < 8) printf("MSTREAMBUS_FAIL %s (error %d)\n", what, cellMSSystemGetLastError());
}

/* ---- the melody, with a quieter high tone on top; both streams play the same ---- */

typedef struct { int id, note; float phase; uint8_t buffer[2][BUFSZ] __attribute__((aligned(128))); } tune;
static tune tunes[2];

static void render(tune *t, uint8_t *dst)
{
	static const float melody[] = { 440.0f, 554.37f, 659.25f, 880.0f, 659.25f, 554.37f };
	for (int i = 0; i < BUFSZ / 2; i++) {
		const float high = sinf(6.2831853f * 5250.0f * (float)i / (float)RATE);   /* 448 turns in a buffer */
		const int16_t s = (int16_t)(32767.0f * AMPL * (0.85f * sinf(t->phase) + 0.15f * high));
		dst[2 * i] = (uint8_t)((uint16_t)s >> 8);
		dst[2 * i + 1] = (uint8_t)s;
		t->phase += 6.2831853f * melody[t->note % 6] / (float)RATE;
		if (t->phase > 6.2831853f) t->phase -= 6.2831853f;
	}
	t->note++;
}

static void on_stream(int stream, void *user, int type, void *data, int size)
{
	if (type != CELL_MS_CALLBACK_MOREDATA || !data || size != BUFSZ) return;
	render((tune *)user, (uint8_t *)data);
	cellMSStreamSetSecondRead(stream, data, BUFSZ);
}

static int start(tune *t, int bus)
{
	render(t, t->buffer[0]); render(t, t->buffer[1]);
	CellMSInfo in;
	memset(&in, 0, sizeof in);
	in.SubBusGroup = bus;
	in.FirstBuffer = t->buffer[0]; in.FirstBufferSize = BUFSZ;
	in.SecondBuffer = t->buffer[1]; in.SecondBufferSize = BUFSZ;
	in.Pitch = RATE; in.numChannels = 1; in.inputType = CELL_MS_16BIT_BIG;
	t->id = cellMSStreamOpen();
	if (t->id < 0 || cellMSStreamSetInfo(t->id, &in) != 0) return -1;
	cellMSStreamSetCallbackFunc(t->id, on_stream);
	cellMSStreamSetCallbackData(t->id, t);
	cellMSStreamPlay(t->id);
	return 0;
}

/* A stream is heard through its wet path only, the one that its effects work on. */
static void loudness(const tune *t, float v)
{
	check(cellMSCoreSetVolume1(t->id, CELL_MS_WET, CELL_MS_SPEAKER_FL, CELL_MS_CHANNEL_0, v) == 0, "left volume");
	check(cellMSCoreSetVolume1(t->id, CELL_MS_WET, CELL_MS_SPEAKER_FR, CELL_MS_CHANNEL_0, 0.5f * v) == 0, "right volume");
}

/* ---- the mixed sound ---- */

typedef struct { double left, right; } energy;

static energy run_periods(int n)
{
	energy e = { 0.0, 0.0 };
	for (int i = 0; i < n; i++) {
		while ((uint64_t)(*read_index - last_block) % 8u < 2u) sys_timer_usleep(500);
		last_block = (last_block + 2u) % 8u;
		const float *mixed = cellMSSystemSignalSPU();   /* 8 channels */
		if (!mixed) { check(0, "SignalSPU"); return e; }
		for (int k = 0; k < 2 * CELL_AUDIO_BLOCK_SAMPLES; k++) {
			e.left += (double)mixed[8 * k] * (double)mixed[8 * k];
			e.right += (double)mixed[8 * k + 1] * (double)mixed[8 * k + 1];
		}
		cellMSSystemGenerateCallbacks();
	}
	return e;
}

static energy play(const char *name)
{
	run_periods(12);                        /* the change of the settings passes */
	const energy e = run_periods(PHASE_PERIODS);
	printf("hello-mstream-bus-effects: %-22s left %7.1f right %7.1f, left is %.2f times the right\n", name, e.left, e.right, e.left / (e.right + 1e-9));
	return e;
}

static int near(double x, double low, double high) { return x > low && x < high; }

/* ---- effects in slots ---- */

/* Puts an effect into a slot, still off, and returns its parameters. */
static void *put(int where, CELL_MS_DSPSLOTS slot, int which)
{
	cellMSCoreSetDSP(where, slot, handles[which]);
	void *param = cellMSCoreGetDSPParamAddr(where, slot);
	check(param != 0, effect[which].name);
	if (!param) exit(1);
	return param;
}

static void turn_on(int where, CELL_MS_DSPSLOTS slot)
{
	cellMSCoreBypassDSP(where, slot, CELL_MS_NOTBYPASSED);
	check(cellMSSystemGetLastError() == 0, "BypassDSP");
}

static void take_out(int where, CELL_MS_DSPSLOTS slot)
{
	cellMSCoreSetDSP(where, slot, CELL_MS_DSPOFF);
	check(cellMSSystemGetLastError() == 0, "SetDSP off");
}

/* Slot 0 measures every channel, slot 1 changes the sound.  `linked`: both sides follow the louder one. */
static void compressor_on(int bus, int which, int linked)
{
	memset(record, 0, sizeof record);
	for (int ch = 0; ch < SIDES; ch++) {
		record[ch].firstBand = 0; record[ch].lastBand = 511;
		record[ch].threshold = -20.0f; record[ch].ratio = 0.25f; record[ch].softKnee = 6.0f;
		record[ch].attack = 0.02f; record[ch].release = 0.2f; record[ch].makeupGain = 1.0f;
		record[ch].CompressorCur = 1.0f;       /* else the sound starts from silence */
		record[ch].flags = CELL_MSFX_COMPRESSOR_CHAN_VOLUMES_MAX;
	}
	void *calc = put(bus, CELL_MS_DSP_SLOT_0, which), *apply = put(bus, CELL_MS_DSP_SLOT_1, which);
	check(cellMSFXMultiCompressorInitCalc(calc, record, SIDES) == 0, "compressor, measure");
	check(cellMSFXMultiCompressorInitApply(apply, record, SIDES) == 0, "compressor, change");
	for (int ch = 0; ch < SIDES; ch++) for (int from = 0; from < SIDES; from++)
		if (linked || from == ch) check(cellMSFXMultiCompressorApplyAddInput(apply, ch, from) == 0, "compressor, what a side listens to");
	turn_on(bus, CELL_MS_DSP_SLOT_0);
	turn_on(bus, CELL_MS_DSP_SLOT_1);
}

static void compressor_off(int bus)
{
	take_out(bus, CELL_MS_DSP_SLOT_1);
	take_out(bus, CELL_MS_DSP_SLOT_0);
}

int main(void)
{
	printf("hello-mstream-bus-effects: start\n");
	if (cellAudioInit() != 0) { printf("MSTREAMBUS_FAIL cellAudioInit\n"); return 1; }
	cellMSSystemConfigureSysUtilEx(CELL_MS_AUDIOMODESELECT_SUPPORTSLPCM);
	CellAudioPortParam param;
	memset(&param, 0, sizeof param);
	param.nChannel = CELL_AUDIO_PORT_8CH; param.nBlock = CELL_AUDIO_BLOCK_8;
	uint32_t port = 0;
	CellAudioPortConfig pcfg;
	memset(&pcfg, 0, sizeof pcfg);
	if (cellAudioPortOpen(&param, &port) != 0 || cellAudioGetPortConfig(port, &pcfg) != 0) { printf("MSTREAMBUS_FAIL audio port\n"); return 1; }
	read_index = (const volatile uint64_t *)(uintptr_t)pcfg.readIndexAddr;
	if (cellMSSystemConfigureLibAudio(&param, &pcfg) != 0) { printf("MSTREAMBUS_FAIL ConfigureLibAudio\n"); return 1; }

	sys_spu_initialize(6, 0);
	CellMSSystemConfig cfg = { 8, 3, 3, CELL_MS_ROUTABLE_STREAMS_FLAG };   /* three sub-buses, three pages for effects */
	const CellMSFXAuxSend sends = { .nSendChannels = 1, .nSendsPerChannel = SIDES };   /* a stream's effect has one channel */
	void *mem = memalign(128, (size_t)cellMSSystemGetNeededMemorySize(&cfg));
	para_eq_memory = memalign(16, (size_t)cellMSFXParaEQGetNeededMemorySize(SIDES));
	send_memory = memalign(16, (size_t)cellMSFXAuxSendGetNeededMemorySize(&sends));
	return_memory = memalign(16, (size_t)cellMSFXAuxReturnGetNeededMemorySize(SIDES));
	delay_memory = memalign(16, (size_t)cellMSFXDelayGetNeededMemorySize(SIDES));
	reverb_memory = memalign(16, (size_t)cellMSFXReverbGetNeededMemorySize(SIDES));
	if (!mem || !para_eq_memory || !send_memory || !return_memory || !delay_memory || !reverb_memory) { printf("MSTREAMBUS_FAIL no memory\n"); return 1; }
	if (cellMSSystemInitSPUThread(mem, &cfg, 100) != 0) { printf("MSTREAMBUS_FAIL init %d\n", cellMSSystemGetLastError()); return 1; }

	/* SUB-BUS 1 and 3 work on samples (bit n is bus n), SUB-BUS 2 on frequencies.  The effects of a bus
	 * work on its wet path, so that is the one that is heard. */
	check(cellMSCoreRoutingInit(1 << 1 | 1 << 3) == 0, "RoutingInit");
	static float unity[64];
	for (int i = 0; i < 8; i++) unity[i * 8 + i] = 1.0f;
	check(cellMSCoreSetVolume64(CELL_MS_MASTER_BUS, CELL_MS_DRY, unity) == 0, "master volume");
	check(cellMSCoreSetVolume64(CELL_MS_SUBBUS_1, CELL_MS_WET, unity) == 0, "sub-bus 1 volume");
	check(cellMSCoreSetVolume64(CELL_MS_SUBBUS_2, CELL_MS_WET, unity) == 0, "sub-bus 2 volume");
	check(cellMSCoreSetVolume64(CELL_MS_SUBBUS_3, CELL_MS_WET, unity) == 0, "sub-bus 3 volume");

	for (int k = 0; k < EFFECTS; k++) {
		CellMSDSP d = { 0 };
		handles[k] = cellMSDSPLoadDSPFromMemory(effect[k].image, &d, CELL_MS_ALLOC_DSPHANDLE, CELL_MS_ALLOC_PAGE);
		if (handles[k] < 0) { printf("MSTREAMBUS_FAIL load %s %d\n", effect[k].name, cellMSSystemGetLastError()); return 1; }
	}
	tune *samples = &tunes[0], *spectrum = &tunes[1];
	if (start(samples, CELL_MS_SUBBUS_1) != 0 || start(spectrum, CELL_MS_SUBBUS_2) != 0) { printf("MSTREAMBUS_FAIL stream %d\n", cellMSSystemGetLastError()); return 1; }
	loudness(samples, 1.0f); loudness(spectrum, 0.0f);
	if (cellAudioPortStart(port) != 0) { printf("MSTREAMBUS_FAIL cellAudioPortStart\n"); return 1; }
	last_block = *read_index % 8u;

	/* 1. The meter stays in the last slot of SUB-BUS 1 and sees what the effects before it made. */
	check(cellMSFXMeterInit(put(CELL_MS_SUBBUS_1, CELL_MS_DSP_SLOT_7, METER), SIDES, 0.5f, meter) == 0, "meter");
	turn_on(CELL_MS_SUBBUS_1, CELL_MS_DSP_SLOT_7);
	const energy plain = play("plain");
	const double level = sqrt(plain.left / (PHASE_PERIODS * 2.0 * CELL_AUDIO_BLOCK_SAMPLES));
	printf("hello-mstream-bus-effects: meter: left RMS %.3f (mixed %.3f), peak %.3f, right RMS %.3f\n", meter[0].fAverageRMS, level, meter[0].fMaxPeakLinear, meter[1].fAverageRMS);
	check(near(plain.left / plain.right, 3.9, 4.1), "the left side does not have four times the energy");
	check(near(meter[0].fAverageRMS / level, 0.9, 1.1), "the meter shows another level");
	check(near(meter[0].fMaxPeakLinear, 0.9 * AMPL, 1.05 * AMPL), "the meter shows another peak");

	/* 2. */
	const CellMSFXParaEQ dull = { .Filters = {
		{ .FilterMode = CELL_MSFX_FILTERMODE_LOWPASS_RESONANT, .fFrequency = 500.0f, .fResonance = 0.7f },
		{ .FilterMode = CELL_MSFX_FILTERMODE_LOWPASS_RESONANT, .fFrequency = 500.0f, .fResonance = 0.7f },
		{ .FilterMode = CELL_MSFX_FILTERMODE_PEAK, .fFrequency = 660.0f, .fResonance = 2.0f, .fGain = -6.0f },
		{ .FilterMode = CELL_MSFX_FILTERMODE_OFF },
	} };
	check(cellMSFXParaEQInit(put(CELL_MS_SUBBUS_1, CELL_MS_DSP_SLOT_0, PARA_EQ), para_eq_memory, &dull, SIDES) == 0, "parametric EQ");
	turn_on(CELL_MS_SUBBUS_1, CELL_MS_DSP_SLOT_0);
	const energy filtered = play(effect[PARA_EQ].name);
	take_out(CELL_MS_SUBBUS_1, CELL_MS_DSP_SLOT_0);
	check(near(filtered.left / plain.left, 0.02, 0.5), "the parametric EQ takes nothing away");
	check(near(filtered.left / filtered.right, 3.9, 4.1), "the parametric EQ changes the balance");

	/* 3. */
	compressor_on(CELL_MS_SUBBUS_1, COMPRESSOR_TD, 1);
	const energy linked = play(effect[COMPRESSOR_TD].name);
	compressor_off(CELL_MS_SUBBUS_1);
	check(near(linked.left / plain.left, 0.05, 0.7), "the compressor on samples does not turn the sound down");
	check(near(linked.left / linked.right, 3.9, 4.1), "the linked compressor changes the balance");

	/* 4. now the stream of the other bus; the gains may change while it plays */
	loudness(samples, 0.0f); loudness(spectrum, 1.0f);
	for (int k = 0; k < 512; k++) bands[k] = (float)k * 46.875f < 2000.0f ? 0.5f : 1.0f;
	check(cellMSFXEQInit(put(CELL_MS_SUBBUS_2, CELL_MS_DSP_SLOT_0, EQ), bands) == 0, "graphic EQ");
	turn_on(CELL_MS_SUBBUS_2, CELL_MS_DSP_SLOT_0);
	const energy thin = play(effect[EQ].name);
	take_out(CELL_MS_SUBBUS_2, CELL_MS_DSP_SLOT_0);
	check(near(thin.left / plain.left, 0.22, 0.33), "the graphic EQ does not halve the low tones");

	/* 5. */
	compressor_on(CELL_MS_SUBBUS_2, COMPRESSOR, 0);
	const energy narrow = play(effect[COMPRESSOR].name);
	compressor_off(CELL_MS_SUBBUS_2);
	check(near(narrow.left / plain.left, 0.02, 0.7), "the compressor on bands does not turn the sound down");
	check(near(narrow.left / narrow.right, 1.0, 3.0), "the sides on their own do not come closer");

	/* 6. SUB-BUS 3: what arrives from the sends, then a delay.  The stream sends to both of its sides. */
	loudness(spectrum, 0.0f); loudness(samples, 1.0f);
	check(cellMSFXAuxReturnInit(put(CELL_MS_SUBBUS_3, CELL_MS_DSP_SLOT_0, AUX_RETURN), return_memory, SIDES, CELL_MS_SUBBUS_3) == 0, "return");
	CellMSFXDelay echo;
	memset(&echo, 0, sizeof echo);                /* filter mode 0: no filter */
	for (int t = 0; t < 4; t++) echo.TapDelayMs[t] = 250.0f;   /* every tap needs a valid time */
	echo.TapVolume[0] = 0.8f; echo.TapFeedback[0] = 0.5f; echo.InputVolume = 1.0f;   /* no dry sound: only echoes */
	check(cellMSFXDelayInit(put(CELL_MS_SUBBUS_3, CELL_MS_DSP_SLOT_1, DELAY), delay_memory, &echo, SIDES) == 0, "delay");
	check(cellMSFXAuxSendInit(put(samples->id, CELL_MS_DSP_SLOT_0, AUX_SEND), send_memory, &sends) == 0, "send");
	for (int side = 0; side < SIDES; side++) check(cellMSFXAuxSendSet(send_memory, 0, side, return_memory, side, 0.6f) == 0, "a send");
	turn_on(CELL_MS_SUBBUS_3, CELL_MS_DSP_SLOT_0);
	turn_on(CELL_MS_SUBBUS_3, CELL_MS_DSP_SLOT_1);
	turn_on(samples->id, CELL_MS_DSP_SLOT_0);
	const energy wet = play("send and return");
	check(near((wet.left + wet.right) / (plain.left + plain.right), 1.1, 3.0), "the echoes add nothing");

	static const float none[SIDES];               /* first no more sends, then nothing plays into SUB-BUS 3 */
	check(cellMSFXAuxSendSetVolumes(send_memory, 0, none, SIDES) == 0, "sends off");
	loudness(samples, 0.0f);
	run_periods(4);
	const energy fading = run_periods(PHASE_PERIODS / 2), faded = run_periods(PHASE_PERIODS / 2);
	printf("hello-mstream-bus-effects: echoes after the melody %.2f, later %.4f\n", fading.left, faded.left);
	check(fading.left > 0.005 * plain.left, "no echo after the melody");
	check(faded.left < 0.5 * fading.left, "the echoes do not fade");

	/* 7. the return and the send stay, a room takes the place of the echo */
	take_out(CELL_MS_SUBBUS_3, CELL_MS_DSP_SLOT_1);
	const CellMSFXReverbParams room = {
		.fWetVolume = 2.0f, .fDryVolume = 0.0f, .fPreDelayMs = 10.0f, .fLowPassHz = 12000.0f, .fHighPassHz = 100.0f,
		.fRoomSize = 0.7f, .fDamping = 0.2f, .fDiffusion = 0.0f, .fEarlyLate = 0.6f, .fLeftRight = 0.5f, .fFrontBack = 0.5f };
	check(cellMSFXReverbInit(put(CELL_MS_SUBBUS_3, CELL_MS_DSP_SLOT_1, REVERB), reverb_memory, &room, SIDES) == 0, "reverb");
	turn_on(CELL_MS_SUBBUS_3, CELL_MS_DSP_SLOT_1);
	static const float both[SIDES] = { 0.6f, 0.6f };
	check(cellMSFXAuxSendSetVolumes(send_memory, 0, both, SIDES) == 0, "sends on");
	loudness(samples, 1.0f);
	const energy hall = play(effect[REVERB].name);
	check(near((hall.left + hall.right) / (plain.left + plain.right), 1.05, 3.0), "the room adds nothing");
	check(cellMSFXAuxSendSetVolumes(send_memory, 0, none, SIDES) == 0, "sends off again");
	loudness(samples, 0.0f);
	run_periods(4);
	const energy ringing = run_periods(PHASE_PERIODS / 2), silent = run_periods(PHASE_PERIODS / 2);
	printf("hello-mstream-bus-effects: room after the melody %.2f, later %.4f\n", ringing.left, silent.left);
	check(ringing.left > 0.005 * plain.left, "no tail after the melody");
	check(silent.left < 0.1 * ringing.left, "the tail does not fade");
	take_out(samples->id, CELL_MS_DSP_SLOT_0);
	take_out(CELL_MS_SUBBUS_3, CELL_MS_DSP_SLOT_1);
	take_out(CELL_MS_SUBBUS_3, CELL_MS_DSP_SLOT_0);
	run_periods(2);                               /* until the SPU no longer uses the memory */

	cellMSStreamClose(samples->id);
	cellMSStreamClose(spectrum->id);
	if (cellMSSystemClose() == mem) free(mem);
	else check(0, "SystemClose");
	free(para_eq_memory); free(send_memory); free(return_memory); free(delay_memory); free(reverb_memory);
	cellAudioPortStop(port);
	cellAudioPortClose(port);
	cellAudioQuit();
	printf(failures ? "MSTREAMBUS_FAIL %d\n" : "MSTREAMBUS_OK\n", failures);
	return failures != 0;
}
