/* Runs the real SPU workers of libmstream on the host (see worker.c). */
#ifndef HOST_WORKER_H
#define HOST_WORKER_H
#include "ms_job.h"
/* One job; `fx`: the worker with effects.  Returns what went wrong, or 0. */
const char *worker_run(const ms_job *job, int fx);
#endif
