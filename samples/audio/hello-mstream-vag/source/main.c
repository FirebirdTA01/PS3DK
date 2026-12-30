/* hello-mstream-vag - VAG sounds in libmstream: up to 30 at once, with loops and an echo.
 *
 *   load_sound     reads a VAG file and finds the sound in it
 *   voice_start    gives it to a stream: format, buffers, loop
 *   on_stream      the callback: keeps loops going, counts the notes that have ended
 *   echo_start     loads the SPU effect of spu/echo.c into a bus
 *   play           the music, period by period
 *
 * scene.c is the music, check.c looks at the result before anything is heard.
 * Quit on the XMB ends the program at any time. */
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <cell/audio.h>
#include <cell/cell_fs.h>
#include <cell/mstream.h>
#include <cell/sysutil.h>
#include <sys/process.h>
#include <sys/spu_initialize.h>
#include <sys/timer.h>
#ifdef MSTREAM_SPURS
#include <stdbool.h>
#include <cell/spurs.h>
#endif

#include "check.h"
#include "echo.h"
#include "echo_bin.h"                 /* made from spu/echo.c by the build */
#include "sound.h"

SYS_PROCESS_PARAM(1001, 0x10000);

#define MAX_FILE       (16u * 1024u * 1024u)
#define HIGHEST_PITCH  96000          /* the library plays nothing faster */
#define PLUCK_BUS      CELL_MS_SUBBUS_1   /* the plucked notes go through it: it has the echo */
#define ECHO_LEVEL     0.5f
#define ECHO_FEEDBACK  0.45f
#define QUIT_PERIODS   8              /* the fade after Quit: 85 ms */

vag_sound sounds[SOUNDS];
volatile int quit;
unsigned ended;

/* ---- loading ------------------------------------------------------------ */

static const char *const names[SOUNDS] = { "pad", "pluck", "bass" };
static void *files[SOUNDS];

static void *read_file(const char *path, size_t *size)
{
	int fd;
	if (cellFsOpen(path, CELL_FS_O_RDONLY, &fd, NULL, 0) != CELL_FS_SUCCEEDED) return NULL;
	CellFsStat st;
	uint8_t *data = NULL;
	uint64_t done = 0;
	if (cellFsFstat(fd, &st) == CELL_FS_SUCCEEDED && st.st_size > 0 && st.st_size <= MAX_FILE)
		data = memalign(16, (size_t)st.st_size);
	while (data && done < st.st_size) {
		uint64_t got = 0;
		if (cellFsRead(fd, data + done, st.st_size - done, &got) != CELL_FS_SUCCEEDED || got == 0) {
			free(data);
			data = NULL;
		}
		done += got;
	}
	cellFsClose(fd);
	*size = (size_t)done;
	return data;
}

/* The files lie beside the program: in the folder of argv[0], or in /app_home when a loader gives
 * no path. */
static void *read_beside(const char *program, const char *name, size_t *size)
{
	char path[256];
	const char *slash = program && program[0] == '/' ? strrchr(program, '/') : NULL;
	void *data = NULL;
	if (slash) {
		snprintf(path, sizeof path, "%.*s/%s", (int)(slash - program), program, name);
		data = read_file(path, size);
	}
	if (!data) {
		snprintf(path, sizeof path, "/app_home/%s", name);
		data = read_file(path, size);
	}
	return data;
}

/* A VAG file is a header of 48 bytes, one block of zeros, and then the sound in blocks of 16 bytes.
 * vag_open checks all that and points `blocks` at the sound.  The header must never reach the
 * stream: it would be played as a short noise. */
static int load_sound(const char *program, int i)
{
	char name[16];
	size_t size = 0;
	snprintf(name, sizeof name, "%s.vag", names[i]);
	files[i] = read_beside(program, name, &size);
	const char *why = files[i] ? vag_open(&sounds[i], files[i], size) : "cannot be read";
	if (!why && sounds[i].looped != (i != SOUND_PLUCK)) why = i == SOUND_PLUCK ? "must have no loop" : "needs a loop";
	if (why) {
		printf("  %s: %s\n", name, why);
		return 0;
	}
	printf("  %s: %u blocks, %u Hz%s\n", name, (unsigned)sounds[i].count, (unsigned)sounds[i].rate, sounds[i].looped ? ", with a loop" : "");
	return 1;
}

/* ---- streams ------------------------------------------------------------ */

/* The library calls this from cellMSSystemGenerateCallbacks. */
static void on_stream(int stream, void *user, int type, void *buffer, int size)
{
	voice *v = user;
	(void)buffer; (void)size;
	if (type == CELL_MS_CALLBACK_MOREDATA && v->loop) {
		/* A buffer has been played, the next one sounds already, and the played one would be
		 * the one after that.  After the first time that is the whole sound with its
		 * beginning: name the loop instead. */
		cellMSStreamSetSecondRead(stream, (void *)(uintptr_t)v->loop, v->loop_size);
	}
	if (type == CELL_MS_CALLBACK_CLOSESTREAM) {       /* CELL_MS_STREAM_AUTOCLOSE: the sound is over */
		v->stream = -1;
		ended++;
	}
}

int voice_start(voice *v, const vag_sound *sound, int pitch, int bus)
{
	CellMSInfo info;
	memset(&info, 0, sizeof info);
	info.inputType = CELL_MS_ADPCM;           /* the blocks of a VAG file; the SPU decodes them */
	info.numChannels = 1;
	info.Pitch = pitch;
	info.SubBusGroup = bus;

	/* All streams of a sound read the same memory. */
	info.FirstBuffer = (void *)(uintptr_t)sound->blocks;
	info.FirstBufferSize = sound->count * VAG_BLOCK_BYTES;
	v->loop = NULL;
	v->loop_size = 0;
	if (sound->looped) {
		/* The second buffer follows the first without a gap: it is the part that repeats. */
		v->loop = sound->blocks + (size_t)sound->loop_start * VAG_BLOCK_BYTES;
		v->loop_size = (int)((sound->count - sound->loop_start) * VAG_BLOCK_BYTES);
		info.SecondBuffer = (void *)(uintptr_t)v->loop;
		info.SecondBufferSize = (unsigned)v->loop_size;
	} else {
		info.flags = CELL_MS_STREAM_AUTOCLOSE;    /* closes itself behind its last sample */
	}

	v->age = 0;
	v->stream = cellMSStreamOpen();
	if (v->stream < 0) return cellMSSystemGetLastError();
	if (cellMSStreamSetInfo(v->stream, &info) != 0) {
		const int error = cellMSSystemGetLastError();
		voice_stop(v);
		return error ? error : -1;
	}
	cellMSStreamSetCallbackFunc(v->stream, on_stream);
	cellMSStreamSetCallbackData(v->stream, v);
	cellMSStreamPlay(v->stream);
	return 0;
}

void voice_stop(voice *v)
{
	if (v->stream >= 0) cellMSStreamClose(v->stream);
	v->stream = -1;
}

/* A changed volume passes over within one period: no clicks. */
static void voice_volume(const voice *v)
{
	const float gain = scene_gain(&v->note, v->age);
	cellMSCoreSetVolume1(v->stream, CELL_MS_DRY, CELL_MS_SPEAKER_FL, CELL_MS_CHANNEL_0, gain * (1.0f - v->note.pan));
	cellMSCoreSetVolume1(v->stream, CELL_MS_DRY, CELL_MS_SPEAKER_FR, CELL_MS_CHANNEL_0, gain * v->note.pan);
}

/* ---- buses -------------------------------------------------------------- */

/* Each channel to its own speaker.  A bus passes nothing on until it has a volume. */
static void bus_volume(int bus, CELL_MS_PATH path, float gain)
{
	float all[64] = { 0 };
	for (int i = 0; i < 8; i++) all[i * 8 + i] = gain;
	cellMSCoreSetVolume64(bus, path, all);
}

static void *echo_line;

/* The effect gets the wet path of the bus, and gives the repeats.  The sound itself goes along the
 * dry path. */
static int echo_start(void)
{
	/* one bit for each bus whose effects work on samples and not on frequencies */
	if (cellMSCoreRoutingInit(1 << (PLUCK_BUS & 31)) != 0) return 0;

	CellMSDSP loaded = { 0 };
	const int effect = cellMSDSPLoadDSPFromMemory(echo_bin, &loaded, CELL_MS_ALLOC_DSPHANDLE, CELL_MS_ALLOC_PAGE);
	echo_line = memalign(128, ECHO_BYTES);
	if (effect < 0 || !echo_line) return 0;
	memset(echo_line, 0, ECHO_BYTES);

	cellMSCoreSetDSP(PLUCK_BUS, CELL_MS_DSP_SLOT_0, effect);
	echo_param *param = cellMSCoreGetDSPParamAddr(PLUCK_BUS, CELL_MS_DSP_SLOT_0);
	if (!param) return 0;
	memset(param, 0, sizeof *param);
	param->line = (uint32_t)(uintptr_t)echo_line;
	param->feedback = ECHO_FEEDBACK;
	cellMSCoreBypassDSP(PLUCK_BUS, CELL_MS_DSP_SLOT_0, CELL_MS_NOTBYPASSED);

	bus_volume(PLUCK_BUS, CELL_MS_DRY, 1.0f);
	bus_volume(PLUCK_BUS, CELL_MS_WET, ECHO_LEVEL);
	return 1;
}

/* ---- the port and the mixer --------------------------------------------- */

static uint32_t port;
static int port_open, mixer_open;
static const volatile uint64_t *read_index;
static uint64_t last_block;

static void on_sysutil(uint64_t status, uint64_t param, void *user)
{
	(void)param; (void)user;
	if (status == CELL_SYSUTIL_REQUEST_EXITGAME) quit = 1;
}

const float *next_period(void)
{
	cellSysutilCheckCallback();
	/* a period is two blocks of the port */
	while ((*read_index - last_block) % 8u < 2u) sys_timer_usleep(500);
	last_block = (last_block + 2u) % 8u;
	const float *mix = cellMSSystemSignalSPU();
	if (mix) cellMSSystemGenerateCallbacks();     /* which would clear the error */
	return mix;
}

#ifdef MSTREAM_SPURS
static CellSpurs spurs __attribute__((aligned(CELL_SPURS_ALIGN)));
static int spurs_open;
#endif

static int start(void)
{
	if (cellAudioInit() != 0) { printf("  cellAudioInit failed\n"); return 0; }
	cellMSSystemConfigureSysUtilEx(CELL_MS_AUDIOMODESELECT_SUPPORTSLPCM);

	/* The port runs with level 0 at first: nobody hears the checks. */
	CellAudioPortParam param;
	CellAudioPortConfig config;
	memset(&param, 0, sizeof param);
	memset(&config, 0, sizeof config);
	param.nChannel = CELL_AUDIO_PORT_8CH;
	param.nBlock = CELL_AUDIO_BLOCK_8;
	param.attr = CELL_AUDIO_PORTATTR_INITLEVEL;
	param.level = 0.0f;
	port_open = cellAudioPortOpen(&param, &port) == 0;
	if (!port_open || cellAudioGetPortConfig(port, &config) != 0 || cellMSSystemConfigureLibAudio(&param, &config) != 0) {
		printf("  the audio port cannot be opened\n");
		return 0;
	}
	read_index = (const volatile uint64_t *)(uintptr_t)config.readIndexAddr;

	/* streams, sub-buses, pages for effects: with a page the library starts the worker that runs them */
	CellMSSystemConfig system = { SCENE_VOICES, 1, 1, 0 };
	void *memory = memalign(128, (size_t)cellMSSystemGetNeededMemorySize(&system));
	if (!memory) return 0;
#ifdef MSTREAM_SPURS
	static const uint8_t priority[8] = { 1, 1, 1, 1, 1, 1, 1, 1 };
	sys_spu_initialize(6, 0);
	spurs_open = cellSpursInitialize(&spurs, 1, 100, 2, false) == 0;
	mixer_open = spurs_open && cellMSSystemInitSPURS(memory, &system, &spurs, priority) == 0;
#else
	sys_spu_initialize(6, 0);
	mixer_open = cellMSSystemInitSPUThread(memory, &system, 100) == 0;
#endif
	if (!mixer_open) {
		printf("  the mixer does not start, error %x\n", (unsigned)cellMSSystemGetLastError());
		free(memory);
		return 0;
	}
	bus_volume(CELL_MS_MASTER_BUS, CELL_MS_DRY, 1.0f);
	if (!echo_start()) {
		printf("  the echo cannot be loaded, error %x\n", (unsigned)cellMSSystemGetLastError());
		return 0;
	}
	if (cellAudioPortStart(port) != 0) return 0;
	last_block = *read_index % 8u;
	return 1;
}

/* First the port, then the mixer; the sounds and the line of the echo are free after that. */
static int stop(void)
{
	int ok = 1;
	if (port_open) ok &= cellAudioPortStop(port) == 0;
	if (mixer_open) {
		void *memory = cellMSSystemClose();
		if (!memory) return 0;                /* it may still run: keep everything */
		free(memory);
	}
#ifdef MSTREAM_SPURS
	if (spurs_open) ok &= cellSpursFinalize(&spurs) == 0;
#endif
	if (port_open) ok &= cellAudioPortClose(port) == 0;
	cellAudioQuit();
	free(echo_line);
	for (int i = 0; i < SOUNDS; i++) free(files[i]);
	return ok;
}

/* ---- the music ---------------------------------------------------------- */

typedef struct result {
	unsigned most, plucks;        /* voices at once; plucked notes that began */
	float    peak;
} result;

static voice voices[SCENE_VOICES];

/* Begins the notes of a period.  Returns 0 when one cannot begin. */
static int begin_notes(uint32_t period, const uint32_t rate[SOUNDS], result *r)
{
	scene_note note[SCENE_BEGIN];
	const int count = scene_notes(period, rate, note);
	for (int i = 0; i < count; i++) {
		int v = 0;
		while (v < SCENE_VOICES && voices[v].stream >= 0) v++;
		if (v == SCENE_VOICES) { printf("  no voice is free in period %u\n", (unsigned)period); return 0; }
		const int plucked = note[i].sound == SOUND_PLUCK;
		voices[v].note = note[i];
		const int error = voice_start(&voices[v], &sounds[note[i].sound], note[i].pitch, plucked ? PLUCK_BUS : CELL_MS_MASTER_BUS);
		if (error) { printf("  a stream cannot start, error %x\n", (unsigned)error); return 0; }
		r->plucks += (unsigned)plucked;
	}
	return 1;
}

static int play(result *r)
{
	uint32_t rate[SOUNDS];
	float master = 1.0f, fade = 0.0f;
	int silent = 0, ok = 1;
	for (int i = 0; i < SOUNDS; i++) rate[i] = sounds[i].rate;

	for (uint32_t period = 0; ok && silent < PORT_PERIODS; period++) {
		if (period == SCENE_FADE) fade = 1.0f / (float)(SCENE_END - SCENE_FADE);
		if (quit) fade = 1.0f / QUIT_PERIODS;         /* also when it fades already */
		if (fade > 0.0f) {
			master = master > fade ? master - fade : 0.0f;
			bus_volume(CELL_MS_MASTER_BUS, CELL_MS_DRY, master);
		}

		/* What has ended makes room first. */
		for (int v = 0; v < SCENE_VOICES; v++)
			if (voices[v].stream >= 0 && voices[v].note.life && voices[v].age >= voices[v].note.life) voice_stop(&voices[v]);
		if (!quit) ok = begin_notes(period, rate, r);

		unsigned count = 0;
		for (int v = 0; v < SCENE_VOICES; v++) {
			if (voices[v].stream < 0) continue;
			voice_volume(&voices[v]);
			voices[v].age++;
			count++;
		}
		if (count > r->most) r->most = count;

		const float *mix = next_period();
		if (!mix) { printf("  the mixer failed, error %x\n", (unsigned)cellMSSystemGetLastError()); ok = 0; }
		for (int i = 0; mix && i < PERIOD * SPEAKERS; i++) {
			const float a = mix[i] < 0.0f ? -mix[i] : mix[i];
			if (a > r->peak) r->peak = a;
		}
		/* The last periods of silence push the sound out of the port. */
		if (master == 0.0f) silent++;
	}
	for (int v = 0; v < SCENE_VOICES; v++) voice_stop(&voices[v]);
	return ok;
}

/* The highest note of the piece must not be faster than the library plays. */
static int pitches_fit(void)
{
	uint32_t rate[SOUNDS];
	scene_note note[SCENE_BEGIN];
	for (int i = 0; i < SOUNDS; i++) rate[i] = sounds[i].rate;
	for (uint32_t period = 0; period < SCENE_END; period++)
		for (int i = scene_notes(period, rate, note); i-- > 0;)
			if (note[i].pitch > HIGHEST_PITCH || note[i].pitch < 1) {
				printf("  %s.vag: a rate of %u Hz does not fit the piece\n", names[note[i].sound], (unsigned)rate[note[i].sound]);
				return 0;
			}
	return 1;
}

int main(int argc, char **argv)
{
	result r = { 0, 0, 0.0f };
	check_result c = { 0, 0, 0 };
	int ok = 1;

#ifdef MSTREAM_SPURS
	printf("hello-mstream-vag: VAG streams in libmstream, on SPURS\n");
#else
	printf("hello-mstream-vag: VAG streams in libmstream, on an SPU thread\n");
#endif
	const int xmb = cellSysutilRegisterCallback(0, on_sysutil, NULL) == 0;
	if (!xmb) printf("  no XMB callback: Quit will not be seen\n");
	for (int v = 0; v < SCENE_VOICES; v++) voices[v].stream = -1;

	for (int i = 0; ok && i < SOUNDS; i++) ok = load_sound(argc > 0 ? argv[0] : NULL, i);
	ok = ok && pitches_fit() && start();

	if (ok) {
		printf("  checking, the port is turned down\n");
		const char *why = check_streams(&c);
		if (!why && !quit) why = check_echo(PLUCK_BUS, echo_line);
		if (why) printf("  check: %s\n", why);
		ok = !why;
		if (!quit) printf("  checks: %u samples compared with vag.c, greatest difference %d of %d allowed; %u positions\n",
		                  c.compared, c.difference, CHECK_MOST, c.positions);
	}
	const int checked = ok && !quit;
	if (checked) {
		bus_volume(PLUCK_BUS, CELL_MS_DRY, 1.0f);     /* check_echo had turned it off */
		ended = 0;
		ok = cellAudioSetPortLevel(port, 1.0f) == 0;
		printf(ok ? "  playing\n" : "  the port stays turned down\n");
		ok = ok && play(&r);
		printf("  voices=%u peak=%u/1000 plucked=%u ended=%u\n", r.most, (unsigned)(r.peak * 1000.0f + 0.5f), r.plucks, ended);
		if (ok && !quit && ended != r.plucks) { printf("  not every plucked note has ended\n"); ok = 0; }
		if (r.peak >= 1.0f) { printf("  too loud\n"); ok = 0; }
	}
	if (!stop()) { printf("  not everything could be closed\n"); ok = 0; }
	if (xmb) cellSysutilUnregisterCallback(0);

	if (!ok || !xmb) printf("MSTREAMVAG_FAIL\n");
	else if (quit) printf("MSTREAMVAG_QUIT closed\n");
	else printf("MSTREAMVAG_OK compared=%u difference=%d ended=%u\n", c.compared, c.difference, ended);
	return !ok || !xmb;
}
