/*
 * hello-ppu-voice - libvoice PCM loopback you can hear.
 *
 * Loads the voice module and initialises libvoice, then builds the
 * smallest port graph that carries sound without a headset: an
 * IN_PCMAUDIO port (the application writes 16 kHz mono PCM into it)
 * connected to an OUT_PCMAUDIO port (the application reads the voice
 * engine's output back).  A short three-note phrase is written in, the
 * engine's output is read back, held 3:1 to 48 kHz and played through a
 * cellAudio port (samples/audio/common/snd3_audio_out.h), so what you hear
 * has passed through libvoice.
 *
 * The graph's lifecycle and the stream live in voice_loop_core.h, which
 * tests/sdk/voice-loop-host.c drives with a scripted fake.  The run ends
 * VOICE EXIT clean (status 0) only when the graph was built, playback
 * succeeded, at least half the phrase's length of audible engine output
 * was handed to the audio player, and every teardown step succeeded;
 * otherwise VOICE EXIT error (status 1).  Playback is a fixed number of
 * audio blocks: the 1.2 s phrase plus a 1.2 s tail for the engine's latency.
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <sys/memory.h>
#include <sys/process.h>
#include <cell/sysmodule.h>
#include <cell/voice.h>

#include "snd3_audio_out.h"  /* samples/audio/common: the shared cellAudio player */
#include "voice_loop_core.h"

SYS_PROCESS_PARAM(1001, 0x10000);

#define PORT_BYTES     8192u                        /* each port's buffer */
#define PHRASE_FRAMES  (VOICE_IN_RATE * 6u / 5u)    /* 1.2 s of input */
#define PLAY_TICKS     450u                         /* 450 x 256 frames at 48 kHz = 2.4 s */

/* The phrase: G4, C5, E5, 0.4 s each with 10 ms fades, half scale. */
static int16_t phrase_sample(uint32_t f)
{
	static const float hz[3] = { 392.00f, 523.25f, 659.26f };
	const uint32_t note = VOICE_IN_RATE * 2u / 5u, fade = VOICE_IN_RATE / 100u;
	const uint32_t i = f / note, t = f % note;
	if (i >= 3u)
		return 0;
	float g = 1.0f;
	if (t < fade)
		g = (float)t / (float)fade;
	else if (note - t < fade)
		g = (float)(note - t) / (float)fade;
	return (int16_t)(16383.0f * g * sinf(6.2831853f * hz[i] * (float)t / (float)VOICE_IN_RATE));
}

/* ---- libvoice bindings ------------------------------------------------- */
typedef struct { sys_memory_container_t container; } voice_dev;

static CellVoicePortParam pcm_port(CellVoicePortType type)
{
	CellVoicePortParam p;
	memset(&p, 0, sizeof(p));
	p.portType = type;
	p.threshold = 100;
	p.bMute = 0;
	p.volume = 1.0f;
	p.pcmaudio.bufSize = PORT_BYTES;
	p.pcmaudio.format.numChannels = 1;
	p.pcmaudio.format.sampleAlignment = 1;
	p.pcmaudio.format.dataType = CELLVOICE_PCM_SHORT;
	p.pcmaudio.format.sampleRate = CELLVOICE_SAMPLINGRATE_16000;
	return p;
}

static int v_load(void *d)
{
	(void)d;
	int rc = cellSysmoduleLoadModule(CELL_SYSMODULE_VOICE);
	return rc == (int)CELL_SYSMODULE_LOADED ? 0 : rc;
}
static int v_init(void *d)
{
	(void)d;
	CellVoiceInitParam init;
	memset(&init, 0, sizeof(init));
	init.version = CELLVOICE_VERSION_100;
	init.appType = CELLVOICE_APPTYPE_GAME_1MB;
	return cellVoiceInitEx(&init);
}
static int v_create_in(void *d, uint32_t *port)
{
	(void)d;
	CellVoicePortParam p = pcm_port(CELLVOICE_PORTTYPE_IN_PCMAUDIO);
	return cellVoiceCreatePort(port, &p);
}
static int v_create_out(void *d, uint32_t *port)
{
	(void)d;
	CellVoicePortParam p = pcm_port(CELLVOICE_PORTTYPE_OUT_PCMAUDIO);
	return cellVoiceCreatePort(port, &p);
}
static int v_connect(void *d, uint32_t in, uint32_t out) { (void)d; return cellVoiceConnectIPortToOPort(in, out); }
/* The engine starts in a 1 MiB memory container the application provides.
 * Measured on the console with this GAME_1MB graph: cellVoiceStart()
 * returned CELL_VOICE_ERROR_ARGUMENT_INVALID, and cellVoiceStartEx with
 * this container started it. */
static int v_container_create(void *d)
{
	return sys_memory_container_create(&((voice_dev *)d)->container, 1u << 20);
}
static int v_start(void *d)
{
	CellVoiceStartParam sp;
	memset(&sp, 0, sizeof(sp));
	sp.container = ((voice_dev *)d)->container;
	return cellVoiceStartEx(&sp);
}
static int v_stop(void *d) { (void)d; return cellVoiceStop(); }
static int v_disconnect(void *d, uint32_t in, uint32_t out) { (void)d; return cellVoiceDisconnectIPortFromOPort(in, out); }
static int v_delete(void *d, uint32_t port) { (void)d; return cellVoiceDeletePort(port); }
static int v_end(void *d) { (void)d; return cellVoiceEnd(); }
static int v_container_destroy(void *d) { return sys_memory_container_destroy(((voice_dev *)d)->container); }
static int v_unload(void *d) { (void)d; return cellSysmoduleUnloadModule(CELL_SYSMODULE_VOICE); }
static int v_write(void *d, uint32_t in, const void *data, uint32_t *size)
{
	(void)d;
	return cellVoiceWriteToIPort(in, data, size);
}
static int v_read(void *d, uint32_t out, void *data, uint32_t *size)
{
	(void)d;
	return cellVoiceReadFromOPort(out, data, size);
}

static const voice_ops g_voice_ops = {
	v_load, v_init, v_create_in, v_create_out, v_connect, v_container_create, v_start,
	v_stop, v_disconnect, v_delete, v_end, v_container_destroy, v_unload, v_write, v_read,
};

static voice_graph  g_graph;
static voice_stream g_stream;
static voice_dev    g_dev;

int main(void)
{
	int failed = 0;
	int rc = voice_open(&g_graph, &g_voice_ops, &g_dev);
	printf("VOICE open rc=0x%08x%s%s ports in=%u out=%u\n", (unsigned)rc,
	       rc ? " at " : "", rc ? g_graph.first_step : "",
	       (unsigned)g_graph.in_port, (unsigned)g_graph.out_port);
	if (rc)
		failed = 1;

	if (rc == 0) {
		snd3_audio_out_t out;
		voice_stream_init(&g_stream, &g_graph, phrase_sample, PHRASE_FRAMES);
		int orc = snd3_audio_out_open(&out);
		int prc = orc == 0 ? snd3_audio_out_play(&out, PLAY_TICKS, voice_stream_render, &g_stream) : -1;
		int crc = snd3_audio_out_close(&out);
		printf("VOICE loopback written=%u read=%u played=%u loud=%u peak=%.3f err=0x%08x"
		       " player open=%d play=%d close=%d\n",
		       (unsigned)g_stream.written, (unsigned)g_stream.read, (unsigned)g_stream.played,
		       (unsigned)g_stream.played_loud, (double)g_stream.played_peak,
		       (unsigned)g_stream.err, orc, prc, crc);
		if (orc != 0 || prc != 0 || crc != 0)
			failed = 1;
		if (!voice_stream_audible(&g_stream)) {
			printf("VOICE FAIL no audible engine output reached the audio player\n");
			failed = 1;
		}
	}

	rc = voice_close(&g_graph);
	printf("VOICE close first_err=0x%08x%s%s still owned: started=%d linked=%d ports=%d/%d"
	       " libvoice=%d container=%d module=%d\n", (unsigned)rc,
	       rc ? " at " : "", rc ? g_graph.first_step : "",
	       g_graph.started, g_graph.linked, g_graph.in_made, g_graph.out_made,
	       g_graph.inited, g_graph.container, g_graph.loaded);
	if (rc)
		failed = 1;
	printf("VOICE EXIT %s\n", failed ? "error" : "clean");
	return failed ? 1 : 0;
}
