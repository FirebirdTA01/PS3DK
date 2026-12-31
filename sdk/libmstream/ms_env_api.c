/* libmstream: per-stream volume envelopes (batch 2).  See docs/sdk/libmstream.md.
 *
 * cellMSEnvSetup takes up to 33 points (X in milliseconds, strictly increasing;
 * Y the gain), an optional loop point and a linear or squared (EXP) shape per
 * segment.  The mixer evaluates the envelope once per 128-frame block from the
 * time the stream has played (ms_env_value in ms_core.c).  An invalid stream is
 * refused with CELL_MS_ERROR_INVAL instead of stopping the program. */
#include <cell/mstream.h>

#include <string.h>

#include "ms_core.h"
#include "ms_lock.h"
#include "ms_voice.h"

extern ms_system ms_sys;
extern int ms_sys_live;
void ms_set_error(int err);

static ms_stream *env_stream(int s)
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

/* Refused with INVALIDENV (measured): no points or more than 33, X not strictly
 * increasing, a loop point past the last point, an unknown type.  Y is not
 * range-checked and the first point may start after 0 (both measured). */
int cellMSEnvSetup(const int streamNo, CellMSEnvelope *env)
{
	ms_set_error(0);
	MS_LOCKED();
	ms_stream *st = env_stream(streamNo);
	if (!st) return -1;
	if (!env) { ms_set_error(CELL_MS_ERROR_INVAL); return -1; }
	const uint32_t n = env->NumPoints;
	int bad = n < 1 || n > CELL_MS_ENVELOPE_MAX_POINTS || env->Type > CELL_MS_ENVELOPE_EXP ||
	          (env->LoopStart != CELL_MS_ENVELOPE_NO_LOOP && env->LoopStart >= n);
	for (uint32_t i = 1; !bad && i < n && i < CELL_MS_ENVELOPE_MAX_POINTS; i++)
		if (env->Point[i].X <= env->Point[i - 1].X) bad = 1;
	if (bad) { ms_set_error(CELL_MS_ERROR_INVALIDENV); return -1; }
	for (uint32_t i = 0; i < n && i < MS_ENV_MAX_POINTS; i++) {
		st->env_x[i] = env->Point[i].X * (uint32_t)(MS_OUTPUT_RATE / 1000);
		st->env_y[i] = env->Point[i].Y;
	}
	st->env_points = n;
	st->env_release_ms = env->ReleaseRate;
	st->env_loop = env->LoopStart == CELL_MS_ENVELOPE_NO_LOOP ? MS_ENV_NO_LOOP : env->LoopStart;
	st->env_exp = env->Type == CELL_MS_ENVELOPE_EXP;
	st->env_time = 0;
	st->release_value = 1.0f;   /* measured: a release that is under way starts again */
	st->env_on = 1;
	st->since |= MS_SINCE_ENV;
	return 0;
}

/* Bypassed: the envelope keeps advancing but no longer changes the sound (measured). */
void cellMSStreamSetEnvBypass(const int streamNo, const CELL_MS_BYPASS Switch)
{
	ms_set_error(0);
	MS_LOCKED();
	ms_stream *st = env_stream(streamNo);
	if (st) st->env_bypass = Switch == CELL_MS_BYPASSED;
}

CELL_MS_BYPASS cellMSStreamGetEnvBypass(const int streamNo)
{
	ms_set_error(0);
	MS_LOCKED();
	ms_stream *st = env_stream(streamNo);
	return st && st->env_bypass ? CELL_MS_BYPASSED : CELL_MS_NOTBYPASSED;
}

/* The value the last mixed block used; 1 for a stream without an envelope. */
float cellMSStreamGetCurrentEnv(const int streamNo)
{
	ms_set_error(0);
	MS_LOCKED();
	/* measured: a closed stream keeps its value, and that is no error; 0 when it was never opened (no channels) */
	if (ms_sys_live && streamNo >= 0 && streamNo < ms_sys.config.streams && ms_sys.streams[streamNo].status == MS_ST_CLOSED) {
		const ms_stream *was = &ms_sys.streams[streamNo];
		return was->env_on ? was->env_value : was->channels ? 1.0f : 0.0f;
	}
	const ms_stream *st = env_stream(streamNo);
	if (!st) return 0.0f;
	return st->env_on ? st->env_value : 1.0f;
}
