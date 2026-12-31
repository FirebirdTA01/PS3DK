/* libmstream: planning a period with effects (ms_fx_plan.c), used by ms_mix.c. */
#ifndef MS_FX_PLAN_H
#define MS_FX_PLAN_H
#include "ms_names.h"

#include "ms_core.h"
#include "ms_fx.h"

/* A period begins: finds the effects that run and fills paths[MS_MAX_PATHS]; returns the count. */
int ms_fx_begin(ms_system *sys, ms_path *paths);
/* A batch begins. */
void ms_fx_batch(void);
/* 1 when the batch has room for the chain of another stream. */
int ms_fx_room(void);
/* The chain of stream s, whose input is the batch's voice number `voice`. */
void ms_fx_stream(const ms_system *sys, int s, const ms_stream *st, int voice, int state, int audible, const ms_path *paths, int count);
/* The batch is planned; the last one of a period also runs the buses. */
void ms_fx_close(const ms_system *sys, int final);
/* The batch is rendered; `alive` is ms_done.alive. */
void ms_fx_done(ms_system *sys, uint32_t alive);
/* The batch could not be rendered: its effects get the same state in the next period. */
void ms_fx_failed(ms_system *sys);
/* The period is over, also when a batch failed: closes the streams whose effects have run and
 * have nothing more to say. */
void ms_fx_end(ms_system *sys);
/* What the worker gets for the batch that is planned. */
const ms_fx_job *ms_fx_current(void);

/* The stream was set up for a bus that works on samples. */
static inline int ms_stream_time(const ms_system *sys, const ms_stream *st)
{
	return (int)(sys->now.time_buses >> (st->subbus & MS_MAX_SUBS) & 1u);
}

#endif
