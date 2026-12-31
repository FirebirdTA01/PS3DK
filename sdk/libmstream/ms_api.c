/* libmstream public API: system sizing, errors, info and the stream calls.
 * The mixer start-up (Init*, ConfigureLibAudio, SignalSPU, Close) lives with
 * its adapters; this file is the validation and marshalling over ms_core. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <cell/mstream.h>
#include "ms_core.h"
#include "ms_mix.h"
#include "ms_api.h"
#include "ms_lock.h"

ms_system ms_sys;          /* the one system (the library is a singleton) */
int ms_sys_live;           /* set by the Init* adapters, cleared by Close */

/* An out-of-range configuration is a programming error: report and stop. */
void ms_fatal(const char *fn, const char *what, int value)
{
	printf("libmstream: %s: invalid %s (%d); stopping\n", fn, what, value);
	fflush(stdout);
	abort();
}

/* Relaxed: cellMSSystemSignalSPU often runs on a thread of its own. */
void ms_set_error(int err) { __atomic_store_n(&ms_sys.last_error, err, __ATOMIC_RELAXED); }

int cellMSSystemGetNeededMemorySize(const CellMSSystemConfig *systemConfig)
{
	ms_set_error(0);
	if (!systemConfig) ms_fatal(__func__, "config pointer", 0);
	const ms_config c = { systemConfig->channelCount, systemConfig->subCount, systemConfig->dspPageCount,
	                      systemConfig->flags };
	const char *why = 0;
	const int32_t n = ms_needed_size(&c, &why);
	if (n < 0) {
		const int v = !strcmp(why, "max streams") ? c.streams : !strcmp(why, "max subs") ? c.subs : c.dsp_pages;
		ms_fatal(__func__, why, v);
	}
	return n;
}

int cellMSSystemGetLastError(void) { return __atomic_load_n(&ms_sys.last_error, __ATOMIC_RELAXED); }

void cellMSSystemGetInfo(int *freeStreams, int *usedStreams)
{
	ms_set_error(0);
	MS_LOCKED();
	if (!ms_sys_live) { if (freeStreams) *freeStreams = 0; if (usedStreams) *usedStreams = 0; return; }
	ms_stream_counts(&ms_sys, freeStreams, usedStreams);
}

void cellMSSystemSetPause(const CELL_MS_PAUSE pause) { ms_set_error(0); MS_LOCKED(); ms_sys.paused = pause == CELL_MS_PAUSED; }
CELL_MS_PAUSE cellMSSystemGetPause(void) { ms_set_error(0); MS_LOCKED(); return ms_sys.paused ? CELL_MS_PAUSED : CELL_MS_NOTPAUSED; }

void cellMSSystemSetGlobalCallbackFunc(const CELL_MS_CALLBACK_FUNC func)
{
	ms_set_error(0);
	MS_LOCKED();
	ms_sys.global_callback = (ms_callback_fn)func;
}
void cellMSSystemSetGlobalCallbackData(void *data) { ms_set_error(0); MS_LOCKED(); ms_sys.global_user = data; }

/* Measured: GetCallbacksNeeded holds the per-stream array (the same pointer each
 * time, inside the system memory) until FreeCallbacksNeeded; SignalSPU waits
 * while it is held. */
char *cellMSSystemGetCallbacksNeeded(void)
{
	ms_set_error(0);
	MS_LOCKED();
	if (!ms_sys_live) return 0;
	ms_sys.needed_held = 1;
	return (char *)ms_sys.needed;
}

void cellMSSystemFreeCallbacksNeeded(void) { ms_set_error(0); MS_LOCKED(); ms_sys.needed_held = 0; }

void cellMSSystemGenerateCallbacks(void)
{
	ms_set_error(0);
	if (ms_sys_live) ms_events_deliver(&ms_sys);
}

/* ---- streams ------------------------------------------------------------ */

static ms_stream *open_stream(int s)
{
	if (!ms_sys_live) { ms_set_error(CELL_MS_ERROR_WRONGSTATE); return 0; }
	if (s < 0 || s >= ms_sys.config.streams || ms_sys.streams[s].status == MS_ST_CLOSED) {
		ms_set_error(CELL_MS_ERROR_INVAL);
		return 0;
	}
	return &ms_sys.streams[s];
}

int cellMSStreamOpen(void)
{
	ms_set_error(0);
	MS_LOCKED();
	if (!ms_sys_live) { ms_set_error(CELL_MS_ERROR_WRONGSTATE); return -1; }
	const int s = ms_stream_open(&ms_sys);
	if (s < 0) ms_set_error(CELL_MS_ERROR_NOFREESTREAMS);
	return s;
}

void cellMSStreamClose(const int streamNo)
{
	ms_set_error(0);
	MS_LOCKED();
	if (open_stream(streamNo)) ms_stream_close(&ms_sys, streamNo);
}

int cellMSStreamGetStatus(const int streamNo)
{
	ms_set_error(0);
	MS_LOCKED();
	if (!ms_sys_live || streamNo < 0 || streamNo >= ms_sys.config.streams) return MS_ST_CLOSED;
	return ms_stream_status(&ms_sys, streamNo);
}

int cellMSStreamSetInfo(const int streamNo, const CellMSInfo *data)
{
	ms_set_error(0);
	MS_LOCKED();
	ms_stream *st = open_stream(streamNo);
	if (!st) return -1;
	if (!data || data->numChannels < 1 || data->numChannels > MS_CHANNELS) { ms_set_error(CELL_MS_ERROR_INVAL); return -1; }
	/* CELL_MS_ADPCM: one or two channels.  initialOffset is a delay of 0 to 511 output samples; measured: another one is
	 * refused here for CELL_MS_ADPCM, and ends a PCM stream in its first period */
	if (data->inputType == CELL_MS_ADPCM && (data->numChannels > MS_ADPCM_CHANNELS || data->initialOffset < 0 ||
	                                         data->initialOffset >= (int)MS_PERIOD_FRAMES)) {
		ms_set_error(CELL_MS_ERROR_INVAL); return -1;
	}
	if (st->info_set) { ms_set_error(CELL_MS_ERROR_BADMODE); return -1; }   /* measured: once for each open */
	st->subbus = data->SubBusGroup;
	ms_stream_route_reset(st, data->SubBusGroup, ms_sys.config.subs);
	st->buf[0] = (const uint8_t *)data->FirstBuffer; st->size[0] = data->FirstBufferSize;
	st->buf[1] = (const uint8_t *)data->SecondBuffer; st->size[1] = data->SecondBufferSize;
	st->offset = 0;
	st->frac = 0; st->adpcm_at = 0;
	ms_adpcm_reset(st);
	st->pitch = data->Pitch; st->channels = data->numChannels; st->initial_offset = data->initialOffset;
	st->input_type = data->inputType; st->flags = data->flags;
	st->info_set = 1;
	return 0;
}

/* Reports the stream as it is (measured): the playing buffer first and the queued one second, and the
 * bus as its number without CELL_MS_BUS_FLAG.  Returns 1 while the stream is on, 0 otherwise. */
int cellMSStreamGetInfo(const int streamNo, CellMSInfo *data)
{
	ms_set_error(0);
	MS_LOCKED();
	ms_stream *st = open_stream(streamNo);
	if (!st || !data) return -1;
	data->SubBusGroup = st->subbus & ~CELL_MS_BUS_FLAG;
	data->FirstBuffer = (void *)st->buf[0]; data->FirstBufferSize = st->size[0];
	data->SecondBuffer = (void *)st->buf[1]; data->SecondBufferSize = st->size[1];
	data->Pitch = st->pitch; data->numChannels = st->channels; data->initialOffset = st->initial_offset;
	data->inputType = st->input_type; data->flags = st->flags;
	return st->status & MS_ST_ON;
}

void cellMSStreamSetFirstRead(const int streamNo, const void *Addr, const int size)
{
	ms_set_error(0);
	MS_LOCKED();
	ms_stream *st = open_stream(streamNo);
	if (!st) return;
	const uint32_t bytes = size > 0 ? (uint32_t)size : 0;
	if (st->status & MS_ST_ON) {
		/* measured: the new buffer goes on at the byte where the old one is, crossing over; when it ends before that it
		 * is over at once.  Of a CELL_MS_ADPCM stream the place inside the block and the history stay */
		ms_stream_keep(st);
		if (st->offset > bytes) st->offset = bytes;
	} else {
		st->offset = 0; st->frac = 0; st->adpcm_at = 0;
		ms_adpcm_reset(st);
	}
	st->buf[0] = (const uint8_t *)Addr; st->size[0] = bytes; st->since |= MS_SINCE_DATA;
}

void cellMSStreamSetSecondRead(const int streamNo, const void *Addr, const int size)
{
	ms_set_error(0);
	MS_LOCKED();
	ms_stream *st = open_stream(streamNo);
	if (!st) return;
	st->buf[1] = (const uint8_t *)Addr; st->size[1] = size > 0 ? (uint32_t)size : 0; st->since |= MS_SINCE_DATA;
}

/* Pitch is the input rate in Hz; the stream advances Pitch / 48000 input frames per
 * output frame.  A negative pitch is stored as 0.  At 0, or above 4 x 48000, the
 * stream stays playing but does not advance (measured). */
void cellMSStreamSetPitch(const int streamNo, const int pitch)
{
	ms_set_error(0);
	MS_LOCKED();
	ms_stream *st = open_stream(streamNo);
	if (!st) return;
	st->pitch = pitch > 0 ? pitch : 0;
}

/* The skips are decoder lead-in samples: PCM plays the buffer unchanged (measured),
 * so the skip is only recorded here for the compressed-input batch. */
void cellMSStreamSetFirstReadSkip(const int streamNo, const void *Addr, const int size, const int sampleSkip,
                                  const int reserved)
{
	ms_set_error(0);
	MS_LOCKED();
	(void)reserved;
	cellMSStreamSetFirstRead(streamNo, Addr, size);
	ms_stream *st = open_stream(streamNo);
	if (st) st->read_skip[0] = sampleSkip > 0 ? sampleSkip : 0;
}

void cellMSStreamSetSecondReadSkip(const int streamNo, const void *Addr, const int size, const int sampleSkip,
                                   const int reserved)
{
	ms_set_error(0);
	MS_LOCKED();
	(void)reserved;
	cellMSStreamSetSecondRead(streamNo, Addr, size);
	ms_stream *st = open_stream(streamNo);
	if (st) st->read_skip[1] = sampleSkip > 0 ? sampleSkip : 0;
}

void cellMSStreamSetCallbackFunc(const int streamNo, const CELL_MS_CALLBACK_FUNC func)
{
	ms_set_error(0);
	MS_LOCKED();
	ms_stream *st = open_stream(streamNo);
	if (st) st->callback = (ms_callback_fn)func;
}

void cellMSStreamSetCallbackData(const int streamNo, const void *Data)
{
	ms_set_error(0);
	MS_LOCKED();
	ms_stream *st = open_stream(streamNo);
	if (st) st->user = (void *)Data;
}

void *cellMSStreamGetCallbackFunc(const int streamNo)
{
	ms_set_error(0);
	MS_LOCKED();
	ms_stream *st = open_stream(streamNo);
	return st ? (void *)st->callback : 0;
}

void *cellMSStreamGetCallbackData(const int streamNo)
{
	ms_set_error(0);
	MS_LOCKED();
	ms_stream *st = open_stream(streamNo);
	return st ? st->user : 0;
}

void cellMSStreamPlay(const int streamNo)
{
	ms_set_error(0);
	MS_LOCKED();
	ms_stream *st = open_stream(streamNo);
	if (!st) return;
	ms_stream_keep(st);
	ms_stream_play(&ms_sys, streamNo);
}

void cellMSStreamGetCurrentPlayPos(const int streamNo, int *currentOffset, int *bufferAddr)
{
	ms_set_error(0);
	MS_LOCKED();
	ms_stream *st = open_stream(streamNo);
	if (currentOffset) *currentOffset = st ? (int)st->offset : 0;
	if (bufferAddr) *bufferAddr = st ? (int)(uintptr_t)st->buf[0] : 0;
}

/* ---- audio output mode --------------------------------------------------------
 * Measured: these return the output channel count (2 on a stereo output) and
 * bind no audio port (the application still opens its port and calls
 * cellMSSystemConfigureLibAudio); they work before cellAudioInit; the Ex form
 * refuses flags without CELL_MS_AUDIOMODESELECT_SUPPORTSLPCM with INVAL.  We
 * report the primary output's current channel count and do not reconfigure the
 * output mode. */
#include <cell/cell_audio_out.h>

static int output_channels(void)
{
	CellAudioOutState st;
	memset(&st, 0, sizeof st);
	if (cellAudioOutGetState(CELL_AUDIO_OUT_PRIMARY, 0, &st) != 0 || st.soundMode.channel == 0)
		return 2;
	return st.soundMode.channel;
}

int cellMSSystemConfigureSysUtil(void)
{
	ms_set_error(0);
	return output_channels();
}

int cellMSSystemConfigureSysUtilEx(unsigned int flags)
{
	ms_set_error(0);
	if (!(flags & CELL_MS_AUDIOMODESELECT_SUPPORTSLPCM)) {
		ms_set_error(CELL_MS_ERROR_INVAL);
		return -1;
	}
	return output_channels();
}
