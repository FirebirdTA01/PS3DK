/* libmstream SPU scheduling: the part shared by the SPU-thread and SPURS
 * adapters (ms_sched_spu.c) and the three calls each adapter provides.
 * An archive links ms_sched_spu.c with exactly one adapter. */
#ifndef MS_SCHED_H
#define MS_SCHED_H
#include "ms_names.h"

#include <stdint.h>
#include "ms_job.h"

extern ms_job ms_jobrec;   /* the record the worker reads (its EA is the worker's argument) */

static inline uint64_t ms_ea(const volatile void *p) { return (uint64_t)(uintptr_t)p; }

/* Adapter: wake the worker for the record's cmd; 0 on success. */
int ms_sched_wake(void);
/* Adapter: stop the worker (cmd QUIT, wake, join) and free its resources; on
 * failure keep everything and return nonzero. */
int ms_sched_stop(void);
/* Adapter: 1 while its worker runs. */
int ms_sched_running(void);

#endif
