/* Shared by the generated XMeasure / XMeasureSize files (scripts/gen-gcm-measure.py).
 *
 * A measure runs the real writer X on a scratch context.  The scratch holds
 * the largest single reservation any writer makes (vertex-program constants:
 * 468 vectors and their headers); when a reservation does not fit, the
 * callback adds the words written so far to the total and rewinds, so a
 * command of any length is counted exactly and nothing reaches the caller's
 * buffer or callback.  A measure is never debug-checked. */
#ifndef PS3TC_GCM_MEASURE_IMPL_H
#define PS3TC_GCM_MEASURE_IMPL_H

#undef CELL_GCM_DEBUG
#include <cell/gcm.h>
#include <cell/gcm/gcm_measure.h>

#define PS3TC_GCM_MEASURE_SCRATCH 2304u

typedef struct {
	CellGcmContextData ctx;        /* first: the callback casts back */
	uint32_t total;
	uint32_t buf[PS3TC_GCM_MEASURE_SCRATCH];
} ps3tc_gcm_measure_t;

static int32_t ps3tc_gcm_measure_callback(CellGcmContextData *c, uint32_t count)
{
	ps3tc_gcm_measure_t *m = (ps3tc_gcm_measure_t *)c;
	m->total += (uint32_t)(c->current - c->begin);
	c->current = c->begin;
	return count <= PS3TC_GCM_MEASURE_SCRATCH ? 0 : -1;
}

static inline void ps3tc_gcm_measure_init(ps3tc_gcm_measure_t *m)
{
	m->ctx.begin = m->buf;
	m->ctx.current = m->buf;
	m->ctx.end = m->buf + PS3TC_GCM_MEASURE_SCRATCH;
	m->ctx.callback = ps3tc_gcm_measure_callback;
	m->total = 0;
}

static inline uint32_t ps3tc_gcm_measure_words(const ps3tc_gcm_measure_t *m)
{
	return m->total + (uint32_t)(m->ctx.current - m->ctx.begin);
}

#endif
