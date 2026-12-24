/* libmstream SPU job: one render batch of a cellMSSystemSignalSPU period, shared
 * by the PPU scheduler adapter and the SPU worker (spu/ms_worker.c).
 *
 * Fixed-width fields only (effective addresses are 64-bit), so the record has
 * the same layout in the PPU ILP32 and LP64 builds and on the SPU; the size
 * checks below run in all three.  The PPU fills the record (cmd MS_JOB_CMD_RUN)
 * and wakes the worker (an SPU thread: its inbound mailbox; a SPURS task:
 * cellSpursSendSignal); the worker DMAs the record,
 * the voices and the staging bytes in, renders, and on the final batch of a
 * period DMAs the period out (to the two audio-ring blocks, or to period_ea).
 * It then writes the job's seq into the ms_done record at done_ea, which the
 * PPU waits on. */
#ifndef MS_JOB_H
#define MS_JOB_H
#include "ms_names.h"

#include <stdint.h>
#include "ms_voice.h"

#define MS_JOB_MAX_VOICES  64
#define MS_JOB_STAGE_BYTES MS_STAGE_BYTES
#define MS_JOB_PERIOD_BYTES ((uint32_t)(MS_PERIOD_FRAMES * MS_CHANNELS * sizeof(float)))

#define MS_JOB_CMD_RUN  1u
#define MS_JOB_CMD_QUIT 2u

typedef struct ms_job {
	uint64_t voices_ea;      /* MS_JOB_MAX_VOICES ms_voice, 128-byte aligned */
	uint64_t staging_ea;     /* MS_JOB_STAGE_BYTES, 128-byte aligned */
	uint64_t block_ea[2];    /* final batch: the two audio-ring blocks (both 0: write period_ea instead) */
	uint64_t period_ea;      /* final batch without a bound port: the whole period, 128-byte aligned */
	uint64_t done_ea;        /* ms_done record, 128-byte aligned */
	uint32_t count;          /* voices in this batch (0 is valid: a silent period or batch) */
	uint32_t staging_bytes;  /* bytes of staging used (DMA rounds up to 16) */
	uint32_t frames;         /* output frames (MS_PERIOD_FRAMES) */
	uint32_t batch;          /* MS_BATCH_*: which batch of the period */
	uint32_t final;          /* 1: last batch of the period: write it out */
	uint32_t seq;            /* echoed into ms_done.seq when the batch is complete */
	uint32_t cmd;            /* MS_JOB_CMD_RUN, or MS_JOB_CMD_QUIT: the worker exits */
	uint32_t pad;
	uint64_t fx_ea;          /* ms_fx_job (ms_fx.h), 128-byte aligned; only the worker with effects reads it */
} __attribute__((aligned(128))) ms_job;

typedef struct ms_done {
	uint32_t seq;
	uint32_t alive;          /* bit n: the effects of the batch's chain n asked to go on (ms_fx.h) */
	uint32_t pad[2];
} __attribute__((aligned(128))) ms_done;

_Static_assert(sizeof(ms_job) == 128, "ms_job: one 128-byte DMA");
_Static_assert(sizeof(ms_done) == 128, "ms_done: own 128-byte line");
_Static_assert(__builtin_offsetof(ms_voice, dry) % 16 == 0, "ms_voice.dry: loaded as vectors on the SPU");
_Static_assert(sizeof(ms_voice) == 336, "ms_voice: same layout on PPU (ILP32/LP64) and SPU");
_Static_assert(MS_JOB_PERIOD_BYTES == 16384, "a period is two 8 KiB audio blocks");

#endif
