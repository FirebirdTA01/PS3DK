/* libmstream: per-stream bus routing (batch 2).  See docs/sdk/libmstream.md.
 *
 * Mode rule: with CELL_MS_ROUTABLE_STREAMS_FLAG a stream may feed any number of
 * buses (SetRouting / Dry / Wet, ClearRouting); without it a stream feeds one
 * bus, chosen with SetSub.  The calls of the other mode, and the 8-channel
 * forms, are refused with CELL_MS_ERROR_BADMODE.  An invalid stream or bus is
 * refused with CELL_MS_ERROR_INVAL (the calls return -1, or 0.0f for the
 * gain getter) instead of stopping the program. */
#include <cell/mstream.h>

#include <string.h>

#include "ms_core.h"
#include "ms_lock.h"

extern ms_system ms_sys;
extern int ms_sys_live;
void ms_set_error(int err);

static ms_stream *route_stream(int s)
{
	if (!ms_sys_live) {
		ms_set_error(CELL_MS_ERROR_WRONGSTATE);
		return 0;
	}
	if (s < 0 || s >= ms_sys.config.streams || ms_sys.streams[s].status == MS_ST_CLOSED) {
		ms_set_error(CELL_MS_ERROR_INVAL);
		return 0;
	}
	return &ms_sys.streams[s];
}

/* The bus index (0 = master) of a CELL_MS_BUS_FLAG bus number, or -1. */
static int bus_index(int bus)
{
	if (!(bus & MS_BUS_FLAG))
		return -1;
	const int i = bus & ~MS_BUS_FLAG;
	return i >= 0 && i <= ms_sys.config.subs ? i : -1;
}

/* Measured: a stream stays with the kind of bus (samples or frequencies) it was set up for. */
static int same_kind(const ms_stream *st, int bus)
{
	if (!((ms_sys.time_buses >> bus ^ ms_sys.time_buses >> (st->subbus & MS_MAX_SUBS)) & 1u)) return 1;
	ms_set_error(CELL_MS_ERROR_BUSMISMATCH);
	return 0;
}

static int routable(void) { return (ms_sys.config.flags & MS_FLAG_ROUTABLE) != 0; }

/* Shared by SetRouting / Dry / Wet: which sides to set. */
static int set_route(int s, int bus, float gain, int dry, int wet)
{
	ms_stream *st = route_stream(s);
	if (!st)
		return -1;
	if (!routable()) {
		ms_set_error(CELL_MS_ERROR_BADMODE);
		return -1;
	}
	const int i = bus_index(bus);
	if (i < 0) {
		ms_set_error(CELL_MS_ERROR_INVAL);
		return -1;
	}
	if (!same_kind(st, i))
		return -1;
	if (dry)
		st->route_dry[i] = gain;
	if (wet)
		st->route_wet[i] = gain;
	return 0;
}

int cellMSStreamSetRouting(const int streamNo, const int busNo, float subGain)
{
	ms_set_error(0);
	MS_LOCKED();
	return set_route(streamNo, busNo, subGain, 1, 1);
}

int cellMSStreamSetRoutingDry(const int streamNo, const int busNo, float drySubGain)
{
	ms_set_error(0);
	MS_LOCKED();
	return set_route(streamNo, busNo, drySubGain, 1, 0);
}

int cellMSStreamSetRoutingWet(const int streamNo, const int busNo, float wetSubGain)
{
	ms_set_error(0);
	MS_LOCKED();
	return set_route(streamNo, busNo, wetSubGain, 0, 1);
}

static int refuse8(int s)
{
	if (route_stream(s))
		ms_set_error(CELL_MS_ERROR_BADMODE);
	return -1;
}

int cellMSStreamSetRouting8(const int streamNo, const int busNo, float *drySubGain)
{
	ms_set_error(0);
	MS_LOCKED();
	(void)busNo, (void)drySubGain;
	return refuse8(streamNo);
}

int cellMSStreamSetRoutingDry8(const int streamNo, const int busNo, float *drySubGain)
{
	ms_set_error(0);
	MS_LOCKED();
	(void)busNo, (void)drySubGain;
	return refuse8(streamNo);
}

int cellMSStreamSetRoutingWet8(const int streamNo, const int busNo, float *wetSubGain)
{
	ms_set_error(0);
	MS_LOCKED();
	(void)busNo, (void)wetSubGain;
	return refuse8(streamNo);
}

void cellMSStreamClearRouting(int streamNum, CELL_MS_PATH path)
{
	ms_set_error(0);
	MS_LOCKED();
	ms_stream *st = route_stream(streamNum);
	if (!st || !routable())
		return;
	if (path == CELL_MS_WET || path == CELL_MS_WET_AND_DRY)
		memset(st->route_wet, 0, sizeof st->route_wet);
	if (path == CELL_MS_DRY || path == CELL_MS_WET_AND_DRY)
		memset(st->route_dry, 0, sizeof st->route_dry);
}

float cellMSStreamGetRouting(const int streamNo, const int busNo)
{
	ms_set_error(0);
	MS_LOCKED();
	ms_stream *st = route_stream(streamNo);
	if (!st)
		return 0.0f;
	const int i = bus_index(busNo);
	if (i < 0) {
		ms_set_error(CELL_MS_ERROR_INVAL);
		return 0.0f;
	}
	return st->route_dry[i];
}

int cellMSStreamGetRoutingMask(const int streamNo)
{
	ms_set_error(0);
	MS_LOCKED();
	ms_stream *st = route_stream(streamNo);
	if (!st)
		return 0;
	uint32_t mask = 0;   /* measured: the buses it feeds, dry or wet, with a gain that is not 0 */
	for (int i = 0; i <= MS_MAX_SUBS; i++)
		if (st->route_dry[i] != 0.0f || st->route_wet[i] != 0.0f)
			mask |= 1u << i;
	return (int)mask;
}

int cellMSStreamGetRoutingWetDry(const int streamNo, const int busNo, float *dryGain, float *wetGain)
{
	ms_set_error(0);
	MS_LOCKED();
	ms_stream *st = route_stream(streamNo);
	if (!st)
		return -1;
	const int i = bus_index(busNo);
	if (i < 0) {
		ms_set_error(CELL_MS_ERROR_INVAL);
		return -1;
	}
	if (dryGain)
		*dryGain = st->route_dry[i];
	if (wetGain)
		*wetGain = st->route_wet[i];
	return 0;
}

void cellMSStreamSetWetInGains(int chNo, const float *ptr)
{
	ms_set_error(0);
	MS_LOCKED();
	ms_stream *st = route_stream(chNo);
	if (!st)
		return;
	if (!ptr) {
		ms_set_error(CELL_MS_ERROR_INVAL);
		return;
	}
	memcpy(st->wet_in_gains, ptr, sizeof st->wet_in_gains);
}

int cellMSStreamSetSub(const int streamNo, const int busNo)
{
	ms_set_error(0);
	MS_LOCKED();
	ms_stream *st = route_stream(streamNo);
	if (!st)
		return -1;
	if (routable()) {
		ms_set_error(CELL_MS_ERROR_BADMODE);
		return -1;
	}
	const int i = bus_index(busNo);
	if (i < 0) {
		ms_set_error(CELL_MS_ERROR_INVAL);
		return -1;
	}
	if (!same_kind(st, i))
		return -1;
	st->subbus = busNo;
	ms_stream_route_reset(st, busNo, ms_sys.config.subs);
	return 0;
}
