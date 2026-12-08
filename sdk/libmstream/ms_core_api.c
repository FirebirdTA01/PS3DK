/* libmstream "core" calls on one stream: volumes, pause, bypass, stop and the
 * wet input gain.  Routing between buses and the DSP masks need the bus model
 * and come with it. */
#include <string.h>
#include <cell/mstream.h>
#include "ms_api.h"

static ms_stream *live_stream(int s)
{
	if (!ms_sys_live) { ms_set_error(CELL_MS_ERROR_WRONGSTATE); return 0; }
	if (s < 0 || s >= ms_sys.config.streams || ms_sys.streams[s].status == MS_ST_CLOSED) {
		ms_set_error(CELL_MS_ERROR_INVAL);
		return 0;
	}
	return &ms_sys.streams[s];
}

static float (*matrix(ms_stream *st, CELL_MS_PATH type))[MS_CHANNELS]
{
	return type == CELL_MS_WET ? st->wet : st->dry;
}

static int valid_index(int v) { return v >= 0 && v < MS_CHANNELS; }

int cellMSCoreInit(int chNo)
{
	ms_stream *st = live_stream(chNo);
	if (!st) return -1;
	memset(st->dry, 0, sizeof st->dry);
	memset(st->wet, 0, sizeof st->wet);
	st->wet_in_gain = 0.0f;
	st->bypass_dry = st->bypass_wet = 0;
	st->paused = 0;
	st->status &= ~MS_ST_PAUSE;
	return 0;
}

int cellMSCoreSetVolume1(int chNo, const CELL_MS_PATH type, const CELL_MS_SPEAKERS speakerNo,
                         const CELL_MS_CHANNELS channelNo, const float volume)
{
	ms_stream *st = live_stream(chNo);
	if (!st) return -1;
	if (!valid_index(speakerNo) || !valid_index(channelNo)) { ms_set_error(CELL_MS_ERROR_INVALID_CHANNEL); return -1; }
	if (type == CELL_MS_DRY || type == CELL_MS_WET_AND_DRY) st->dry[channelNo][speakerNo] = volume;
	if (type == CELL_MS_WET || type == CELL_MS_WET_AND_DRY) st->wet[channelNo][speakerNo] = volume;
	return 0;
}

float cellMSCoreGetVolume1(int chNo, const CELL_MS_PATH type, const CELL_MS_SPEAKERS speakerNo,
                           const CELL_MS_CHANNELS channelNo)
{
	ms_stream *st = live_stream(chNo);
	if (!st || !valid_index(speakerNo) || !valid_index(channelNo)) return 0.0f;
	return matrix(st, type)[channelNo][speakerNo];
}

int cellMSCoreSetVolume8(int chNo, const CELL_MS_PATH type, const CELL_MS_CHANNELS channelNo, const float *volumes)
{
	ms_stream *st = live_stream(chNo);
	if (!st) return -1;
	if (!volumes || !valid_index(channelNo)) { ms_set_error(CELL_MS_ERROR_INVAL); return -1; }
	if (type == CELL_MS_DRY || type == CELL_MS_WET_AND_DRY) memcpy(st->dry[channelNo], volumes, sizeof st->dry[0]);
	if (type == CELL_MS_WET || type == CELL_MS_WET_AND_DRY) memcpy(st->wet[channelNo], volumes, sizeof st->wet[0]);
	return 0;
}

float *cellMSCoreGetVolume8(int chNo, const CELL_MS_PATH type, const CELL_MS_CHANNELS channelNo)
{
	ms_stream *st = live_stream(chNo);
	if (!st || !valid_index(channelNo)) return 0;
	return matrix(st, type)[channelNo];
}

int cellMSCoreSetVolume64(int chNo, const CELL_MS_PATH type, const float *volumes)
{
	ms_stream *st = live_stream(chNo);
	if (!st) return -1;
	if (!volumes) { ms_set_error(CELL_MS_ERROR_INVAL); return -1; }
	if (type == CELL_MS_DRY || type == CELL_MS_WET_AND_DRY) memcpy(st->dry, volumes, sizeof st->dry);
	if (type == CELL_MS_WET || type == CELL_MS_WET_AND_DRY) memcpy(st->wet, volumes, sizeof st->wet);
	return 0;
}

float *cellMSCoreGetVolume64(int chNo, const CELL_MS_PATH type)
{
	ms_stream *st = live_stream(chNo);
	return st ? &matrix(st, type)[0][0] : 0;
}

void cellMSCoreSetPause(int chNo, const CELL_MS_PAUSE pause)
{
	ms_stream *st = live_stream(chNo);
	if (!st) return;
	st->paused = pause == CELL_MS_PAUSED;
	/* measured: a paused playing stream reports ON|PAUSE (5) and its position freezes */
	if (st->paused) st->status |= MS_ST_PAUSE; else st->status &= ~MS_ST_PAUSE;
}

CELL_MS_PAUSE cellMSCoreGetPause(int chNo)
{
	ms_stream *st = live_stream(chNo);
	return st && st->paused ? CELL_MS_PAUSED : CELL_MS_NOTPAUSED;
}

void cellMSCoreSetBypass(int chNo, const CELL_MS_PATH type, const CELL_MS_BYPASS bypass)
{
	ms_stream *st = live_stream(chNo);
	if (!st) return;
	const int on = bypass == CELL_MS_BYPASSED;
	if (type == CELL_MS_DRY || type == CELL_MS_WET_AND_DRY) st->bypass_dry = on;
	if (type == CELL_MS_WET || type == CELL_MS_WET_AND_DRY) st->bypass_wet = on;
}

CELL_MS_BYPASS cellMSCoreGetBypass(int chNo, const CELL_MS_PATH type)
{
	ms_stream *st = live_stream(chNo);
	if (!st) return CELL_MS_NOTBYPASSED;
	const int on = type == CELL_MS_WET ? st->bypass_wet : st->bypass_dry;
	return on ? CELL_MS_BYPASSED : CELL_MS_NOTBYPASSED;
}

void cellMSCoreSetWetInGain(int chNo, const float inGain)
{
	ms_stream *st = live_stream(chNo);
	if (st) st->wet_in_gain = inGain;
}

float cellMSCoreGetWetInGain(int chNo)
{
	ms_stream *st = live_stream(chNo);
	return st ? st->wet_in_gain : 0.0f;
}

/* Measured with CELL_MS_STOP: the stream still reports ON right after the call;
 * within the following periods it reports OFF (0) and one FINISHSTREAM callback
 * arrives with the playing buffer's size.  We stop at the next mixed period. */
void cellMSCoreStop(int chNo, const int flag)
{
	ms_stream *st = live_stream(chNo);
	if (!st) return;
	(void)flag;   /* PENDING: CELL_MS_KEYOFF (-1) behaviour is unmeasured; treated as STOP */
	st->stop_pending = 1;
}

/* ---- bus routing -----------------------------------------------------------
 * The first argument is a bus number (0 = master, 1.. = sub-buses; the bus flag
 * is optional), never a stream: streams join a bus through SubBusGroup.  All
 * measured on the platform library. */

static int route_error(int rc)
{
	ms_set_error(rc == MS_ROUTE_ERR_CIRCULAR ? CELL_MS_ERROR_CIRCULARDEPEND : CELL_MS_ERROR_INVAL);
	return -1;
}

int cellMSCoreRoutingInit(int typeBitMask)
{
	(void)typeBitMask;   /* measured: 0, 1 and 2 return 0 with no visible change to the routes */
	if (!ms_sys_live) { ms_set_error(CELL_MS_ERROR_WRONGSTATE); return -1; }
	return 0;
}

int cellMSCoreSetRouting(int busNo, int destBus, const CELL_MS_PATH type, const CELL_MS_ROUTES onOff,
                         const float dryVolume, float wetVolume)
{
	if (!ms_sys_live) { ms_set_error(CELL_MS_ERROR_WRONGSTATE); return -1; }
	const int rc = ms_route_set(&ms_sys, busNo, destBus, (int)type, (int)onOff, dryVolume, wetVolume);
	return rc == 0 ? 0 : route_error(rc);
}

int cellMSCoreGetRouting(int busNo, int destBus, int *dryStatus, int *wetStatus, float *dryVolume, float *wetVolume)
{
	if (!ms_sys_live) { ms_set_error(CELL_MS_ERROR_WRONGSTATE); return -1; }
	const int rc = ms_route_get(&ms_sys, busNo, destBus, dryStatus, wetStatus, dryVolume, wetVolume);
	return rc == 0 ? 0 : route_error(rc);
}

/* Measured: every 8-channel routing call returned -1 with CELL_MS_ERROR_BADMODE
 * (flags, playing streams and sub-buses alike) and left its outputs untouched. */
int cellMSCoreSetRouting8(int busNo, int destBus, const CELL_MS_PATH type, const CELL_MS_ROUTES onOff,
                          const float *dryVolumes, const float *wetVolumes)
{
	(void)busNo; (void)destBus; (void)type; (void)onOff; (void)dryVolumes; (void)wetVolumes;
	ms_set_error(CELL_MS_ERROR_BADMODE);
	return -1;
}

int cellMSCoreGetRouting8(int busNo, int destBus, int *dryStatus, int *wetStatus, float *dryVolumes, float *wetVolumes)
{
	(void)busNo; (void)destBus; (void)dryStatus; (void)wetStatus; (void)dryVolumes; (void)wetVolumes;
	ms_set_error(CELL_MS_ERROR_BADMODE);
	return -1;
}

/* ---- DSP masks ---------------------------------------------------------------
 * Measured with no DSP attached: every mask call fails with
 * CELL_MS_ERROR_INVALID_TYPE, GetMasks returns NULL and GetMask 0, and nothing is
 * stored.  The attached-DSP case comes with the DSP graph. */

void cellMSCoreSetMask(int chNo, const CELL_MS_DSPMASKS dspMask, const CELL_MS_DSPSLOTS dspSlot, const int maskSlot,
                       const char bitMask)
{
	(void)chNo; (void)dspMask; (void)dspSlot; (void)maskSlot; (void)bitMask;
	ms_set_error(CELL_MS_ERROR_INVALID_TYPE);
}

int cellMSCoreGetMask(int chNo, const CELL_MS_DSPMASKS dspMask, const CELL_MS_DSPSLOTS dspSlot, const int maskSlot)
{
	(void)chNo; (void)dspMask; (void)dspSlot; (void)maskSlot;
	ms_set_error(CELL_MS_ERROR_INVALID_TYPE);
	return 0;
}

void cellMSCoreSetMasks(int chNo, const CELL_MS_DSPMASKS dspMask, const CELL_MS_DSPSLOTS dspSlot, const char *bitMasks)
{
	(void)chNo; (void)dspMask; (void)dspSlot; (void)bitMasks;
	ms_set_error(CELL_MS_ERROR_INVALID_TYPE);
}

char *cellMSCoreGetMasks(int chNo, const CELL_MS_DSPMASKS dspMask, const CELL_MS_DSPSLOTS dspSlot)
{
	(void)chNo; (void)dspMask; (void)dspSlot;
	ms_set_error(CELL_MS_ERROR_INVALID_TYPE);
	return 0;
}
