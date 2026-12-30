/* libmstream mixer, in two halves so the expensive half can run on an SPU:
 *
 *   ms_plan_period   (PPU)  for each playing stream, copy the input bytes this
 *                           period reads into one contiguous staging area and
 *                           advance the stream's cursor (buffer ends queue their
 *                           callbacks); describe each stream as an ms_voice.
 *   ms_render_period (any)  decode, resample and matrix-mix the staged input
 *                           into an 8-channel float period.  No pointers to the
 *                           application's buffers: only the staging area and the
 *                           voices, so an SPU can DMA them in.
 *
 * ms_mix_period runs both (the PPU development backend and the host tests). */
#ifndef MS_MIX_H
#define MS_MIX_H
#include "ms_names.h"

#include "ms_core.h"

#include "ms_voice.h"

/* Plan one batch of a period of `frames` output frames, starting at stream
 * *next: fills up to max_voices voices and the staging area (capacity
 * staging_cap bytes), stops at the first stream that does not fit, and sets
 * *next to the stream to continue from (config.streams when the period is
 * fully planned).  Returns the voice count; sets *staging_used.  Call with
 * *next = 0 for the first batch of a period.  A system pause plans nothing;
 * a stream's pending stop is applied when the plan reaches that stream.
 * `max_voices` must be at least 2: a stream that changes takes two. */
uint32_t ms_plan_period(ms_system *sys, uint32_t frames, int *next, ms_voice *voices, uint32_t max_voices,
                        uint8_t *staging, uint32_t staging_cap, uint32_t *staging_used);

/* Play and SetFirstRead call this before they change a stream: when it sounds, what the next period would have read is
 * copied, and that period crosses over from it.  Before the period has come, further calls keep the first copy. */
void ms_stream_keep(ms_stream *st);

/* The samples a CELL_MS_ADPCM stream has left in its playing buffer. */
uint64_t ms_adpcm_left(const ms_stream *st);

/* Render one planned batch: `count` voices and `staged` bytes of staging;
 * `batch` is MS_BATCH_FIRST, _MORE or _RESTART (ms_voice.h), `final` 1 for the last.
 * Returns 0 when the batch is rendered, nonzero when it could not be. */
typedef int (*ms_batch_fn)(void *ctx, uint32_t count, uint32_t staged, int batch, int final);

/* One period of `frames` output frames, batch by batch: plan each batch into
 * voices/staging, then render it with `render`.  Returns 0, or -1 when a batch
 * failed: the period stops at that batch (no later batch is planned).  The
 * planned batches have already advanced their streams and raised their
 * callbacks; that input is not played again.  With effects: the streams of the
 * batches before it are done (an effect that ended closes its stream), and an
 * effect that did not run gets the same state in the next period. */
int ms_signal_period(ms_system *sys, uint32_t frames, ms_voice *voices, uint32_t max_voices, uint8_t *staging,
                     uint32_t staging_cap, ms_batch_fn render, void *ctx);

/* Plan and render a whole period, batch by batch, on the calling processor. */
void ms_mix_period(ms_system *sys, float *out, uint32_t frames);

#endif
