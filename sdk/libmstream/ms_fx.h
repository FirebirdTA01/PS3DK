/* libmstream: rendering with effects.  Shared by the PPU and the SPU worker with effects
 * (spu/ms_worker.c, -DMS_FX_WORKER); fixed-width fields, the same layout on both.
 *
 * Streams without effects go to the output as they always do.  A bus with effects gets the
 * sum of what plays into it in a block of its own: 1024 samples on 8 channels, a new block
 * every 512.  A block of a bus that works on frequencies, and of the output, already has
 * the window of the equaliser (ms_fft.h); a block of a bus that works on samples has not,
 * and gets it on its way to one of the others (measured).  Two blocks half over each other
 * add up to the sound.
 *
 * A chain is the eight effect slots of one stream or one bus.  A stream's chain takes the
 * stream's wet path, one channel; a bus's chain takes its 8 channels, with the channel
 * masks.  The chains of the buses run after all voices, buses that feed others first. */
#ifndef MS_FX_H
#define MS_FX_H
#include "ms_names.h"

#include <stdint.h>
#include "ms_dsp.h"
#include "ms_voice.h"

#define MS_FX_BLOCK        1024
#define MS_FX_BLOCK_BYTES  ((uint32_t)(MS_CHANNELS * MS_FX_BLOCK * sizeof(float)))
#define MS_FX_BANDS_BYTES  2048u
#define MS_FX_MAX_BUSES    32
#define MS_FX_TARGETS      (MS_FX_MAX_BUSES + 1)
#define MS_FX_MAX_VOICES   16     /* per batch, chains of streams included */
#define MS_FX_MAX_OUTS     256    /* ways out of all chains of a batch */
/* What an effect gets as work memory.  CELL_MS_EFFECT_WORK_BYTES (40960) is what a new effect may
 * use; one made for the platform uses more (49408 bytes, measured with a reverb). */
#define MS_FX_WORK_BYTES   0x10000u

/* One way out of a chain: to the block of `target`, through the equalisers of the buses in
 * `eq` (bit b: bus b), with m[channel][speaker]; a stream's chain uses m[0]. */
typedef struct ms_fx_out {
	int32_t target, raw;
	uint32_t eq;
	int32_t pad;
	float m[MS_CHANNELS][MS_CHANNELS];
} __attribute__((aligned(16))) ms_fx_out;

typedef struct ms_fx_slot {
	int32_t page;            /* -1: the slot is empty, bypassed or names no loaded effect */
	uint32_t entry;          /* the setup function, bytes from the start of the page */
	int32_t start;           /* 1: call init first */
	int32_t pad;
} ms_fx_slot;

typedef struct ms_fx_chain {
	uint64_t slots_ea;       /* the eight parameter blocks, MS_DSP_PARAM_STRIDE apart */
	int32_t bus;             /* the bus, or -1: the chain of a stream */
	int32_t voice;           /* a stream: its voice in this batch (MS_TARGET_CHAIN) */
	int32_t time;            /* 1: works on samples, 0: on frequencies */
	int32_t state;           /* what the effects are told: 0, or 1, 2, ... after the stream's data ended */
	int32_t own_eq;          /* a bus: its own equaliser acts before the effects; a stream's is in its voice */
	uint32_t first_out;      /* in the batch's table */
	uint32_t dry_outs;       /* a bus: ways out for the sum as it is, first in the table */
	uint32_t wet_outs;       /* then those for what the effects made of it */
	uint32_t pad[2];
	float gain[MS_CHANNELS]; /* before the effects: a stream's input channels; a bus uses gain[0] */
	ms_fx_slot slot[MS_DSP_SLOTS];
	uint8_t mask[MS_DSP_SLOTS][2][MS_CHANNELS];   /* a bus: [slot][in, out][call] */
} __attribute__((aligned(16))) ms_fx_chain;

typedef struct ms_fx_page {
	uint32_t epoch;          /* changes when the page is emptied */
	uint32_t used;           /* only grows within an epoch: what is already there stays, with the effects' own data */
} ms_fx_page;

typedef struct ms_fx_job {
	uint64_t chains_ea;      /* ms_fx_chain[stream_chains + bus_chains] */
	uint64_t outs_ea;        /* ms_fx_out[] */
	uint64_t bands_ea;       /* [bus][512] factors of the buses' equalisers */
	uint64_t blocks_ea;      /* [MS_TARGET_*] blocks; that of the output is kept from period to period */
	uint64_t pages_ea;       /* [page][MS_DSP_PAGE_BYTES] */
	uint32_t stream_chains, bus_chains;   /* bus chains only in the last batch of a period */
	uint32_t pages, pad;
	ms_fx_page page[MS_DSP_MAX_PAGES];
} __attribute__((aligned(128))) ms_fx_job;

_Static_assert(sizeof(ms_fx_out) == 272, "ms_fx_out: same layout everywhere");
_Static_assert(sizeof(ms_fx_chain) == 336, "ms_fx_chain: same layout everywhere");
_Static_assert(sizeof(ms_fx_job) == 128, "ms_fx_job: one 128-byte DMA");

/* What an effect is told (the platform's plug-in interface). */
typedef struct ms_fx_info {
	int call;                /* a stream: -1; a bus: which of the 8 calls */
	char in_mask, out_mask;
	int state;
	void *reserved0, *reserved1;
	float *reserved2;
	unsigned char reserved3;
	void *reserved4;
	int reserved5, reserved6;
	int half_blocks, samples;   /* 0 and 1024; effects built for the platform read them (measured) */
} ms_fx_info;

typedef struct ms_fx_plug {
	void (*init)(char *param, void *work, ms_fx_info *info);
	int (*apply)(float *in, float *out, char *param, void *work, ms_fx_info *info);
	int domain;              /* 0 frequencies, 1 samples */
} ms_fx_plug;

/* Render one batch.  When `final`, *out is the period, MS_PERIOD_FRAMES frames of 8 channels; it stays
 * there until the next call.  Returns ms_done.alive. */
uint32_t ms_fx_render(const ms_fx_job *job, const ms_voice *voices, uint32_t count, uint64_t staging_ea,
                      const float **out, int batch, int final);

/* Provided by the worker (and by the host test). */
void ms_fx_get(void *ls, uint64_t ea, uint32_t bytes);         /* both 16-byte aligned, a multiple of 16; done on return */
void ms_fx_put(const void *ls, uint64_t ea, uint32_t bytes);   /* the same; visible before any later get */
void ms_fx_put_params(const uint8_t *ls, uint64_t ea);         /* bytes 128..247 of a parameter block */
void ms_fx_pages(const ms_fx_job *job);                        /* bring the effects' pages up to date */
void ms_fx_setup(int page, uint32_t entry, ms_fx_plug *plug);  /* call an effect's setup function */

#endif
