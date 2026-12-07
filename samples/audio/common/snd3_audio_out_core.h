/* snd3_audio_out_core.h - the device-independent core of the libsnd3 sample
 * player (samples/audio/common/snd3_audio_out.h binds it to cellAudio).
 *
 * It owns no SDK types: every device operation goes through the ops table,
 * so tests/sdk/snd3-audio-out-host.c drives it with deterministic fakes.
 *
 * The port is a ring of n_block blocks of SND3_AO_FRAMES stereo float
 * frames; the device reads block *read_index and advances it.  The player
 * tracks how far the read head has actually moved since the last look
 * (consumed) and renders a tick only into a block it owns - one that the
 * read head has passed and that is within `lead` blocks ahead of it - so a
 * burst of queued notifications never renders twice into the same block.
 * A timeout is not a tick: nothing is rendered and, past a bound, playback
 * fails.  If the read head overtakes the writer (an underrun), the writer
 * resynchronises ahead of the head; more than SND3_AO_MAX_RESYNC of those
 * fails playback.
 */
#ifndef SND3_AUDIO_OUT_CORE_H
#define SND3_AUDIO_OUT_CORE_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define SND3_AO_FRAMES        256u      /* one libsnd3 tick = one audio block */
#define SND3_AO_MAX_BLOCKS    64u
#define SND3_AO_MAX_TIMEOUTS  4u        /* consecutive event timeouts before failing */
#define SND3_AO_MAX_RESYNC    8u        /* underrun resyncs before failing */
#define SND3_AO_ERR_LAYOUT    (-1001)
#define SND3_AO_ERR_TIMEOUT   (-1002)
#define SND3_AO_ERR_OVERRUN   (-1003)
#define SND3_AO_ERR_STATE     (-1004)

/* Device operations.  Each returns 0 or an error code; wait returns
 * SND3_AO_WAIT_TIMEOUT when no event arrived in time. */
#define SND3_AO_WAIT_TIMEOUT  1
typedef struct snd3_ao_ops {
    int  (*init)(void *dev);
    int  (*port_open)(void *dev);                       /* opens a 2ch port */
    /* the port's layout: channel count, block count, ring and read-index addresses, ring bytes */
    int  (*port_config)(void *dev, uint32_t *channels, uint32_t *blocks, float **ring,
                        volatile uint64_t **read_index, uint32_t *ring_bytes);
    int  (*queue_create)(void *dev);
    int  (*queue_attach)(void *dev);
    int  (*queue_drain)(void *dev);
    int  (*port_start)(void *dev);
    int  (*wait)(void *dev, uint32_t timeout_us);
    int  (*port_stop)(void *dev);
    int  (*queue_detach)(void *dev);
    int  (*queue_destroy)(void *dev);
    int  (*port_close)(void *dev);
    int  (*quit)(void *dev);
    void (*barrier)(void);                              /* orders ring writes / index reads */
} snd3_ao_ops;

typedef int (*snd3_ao_render_fn)(float *l, float *r, void *ctx);

typedef struct snd3_ao {
    const snd3_ao_ops *ops;
    void              *dev;
    /* what is currently held, so teardown releases exactly that */
    int inited, port_open, queue_made, queue_set, started;
    uint32_t           n_block;
    uint32_t           lead;          /* blocks kept written ahead of the read head */
    float             *ring;
    volatile uint64_t *read_index;
    uint64_t           base_ri;       /* read index when the port started: block 0 of the count */
    uint64_t           last_ri;       /* read index at the last look */
    uint64_t           consumed;      /* blocks the device has read since start */
    uint64_t           written;       /* blocks the player has written since start */
    uint32_t           resyncs;
    int                first_err;
} snd3_ao;

static float snd3_ao_l[SND3_AO_FRAMES];
static float snd3_ao_r[SND3_AO_FRAMES];

static void snd3_ao_note(snd3_ao *o, const char *what, int rc)
{
    printf("  audio: %s 0x%08x\n", what, (unsigned)rc);
    if (o->first_err == 0)
        o->first_err = rc;
}

/* Advance `consumed` by how far the read head moved since the last look. */
static int snd3_ao_observe(snd3_ao *o)
{
    o->ops->barrier();
    const uint64_t ri = *o->read_index;
    o->ops->barrier();
    if (ri >= o->n_block) {
        snd3_ao_note(o, "read index out of range", SND3_AO_ERR_LAYOUT);
        return SND3_AO_ERR_LAYOUT;
    }
    o->consumed += (ri + o->n_block - o->last_ri) % o->n_block;
    o->last_ri = ri;
    return 0;
}

/* Write one interleaved block into the block for `written` (which the
 * caller has checked is owned) and publish it. */
static void snd3_ao_put(snd3_ao *o, const float *l, const float *r)
{
    float *dst = &o->ring[(size_t)((o->base_ri + o->written) % o->n_block) * SND3_AO_FRAMES * 2u];
    for (uint32_t i = 0; i < SND3_AO_FRAMES; i++) {
        dst[2u * i + 0u] = l ? l[i] : 0.0f;
        dst[2u * i + 1u] = r ? r[i] : 0.0f;
    }
    o->ops->barrier();
    o->written++;
}

static int snd3_ao_open(snd3_ao *o, const snd3_ao_ops *ops, void *dev)
{
    int rc;
    memset(o, 0, sizeof(*o));
    o->ops = ops;
    o->dev = dev;
    if ((rc = ops->init(dev)))       { snd3_ao_note(o, "init", rc); return rc; }
    o->inited = 1;
    if ((rc = ops->port_open(dev)))  { snd3_ao_note(o, "port open", rc); return rc; }
    o->port_open = 1;

    uint32_t channels = 0, blocks = 0, bytes = 0;
    float *ring = NULL;
    volatile uint64_t *ri = NULL;
    if ((rc = ops->port_config(dev, &channels, &blocks, &ring, &ri, &bytes))) {
        snd3_ao_note(o, "port config", rc); return rc;
    }
    /* Layout checks before any index arithmetic or copy: two channels, a
     * legal block count, real addresses, and a ring big enough for every
     * block (the product is formed in 64 bits). */
    const uint64_t need = (uint64_t)blocks * SND3_AO_FRAMES * 2u * sizeof(float);
    if (channels != 2u || blocks < 2u || blocks > SND3_AO_MAX_BLOCKS || ring == NULL || ri == NULL
        || need > (uint64_t)bytes) {
        printf("  audio: unusable port layout (%u channels, %u blocks, %u bytes)\n",
               (unsigned)channels, (unsigned)blocks, (unsigned)bytes);
        snd3_ao_note(o, "port layout", SND3_AO_ERR_LAYOUT);
        return SND3_AO_ERR_LAYOUT;
    }
    o->n_block = blocks;
    o->lead = blocks / 2u;
    o->ring = ring;
    o->read_index = ri;

    if ((rc = ops->queue_create(dev))) { snd3_ao_note(o, "event queue create", rc); return rc; }
    o->queue_made = 1;
    if ((rc = ops->queue_attach(dev))) { snd3_ao_note(o, "event queue attach", rc); return rc; }
    o->queue_set = 1;
    if ((rc = ops->queue_drain(dev)))  { snd3_ao_note(o, "event queue drain", rc); return rc; }

    memset(ring, 0, (size_t)need);
    ops->barrier();
    o->last_ri = *ri;
    o->base_ri = o->last_ri;
    if (o->last_ri >= blocks) { snd3_ao_note(o, "read index out of range", SND3_AO_ERR_LAYOUT); return SND3_AO_ERR_LAYOUT; }
    o->written = 1;                     /* the block under the read head is never written */
    if ((rc = ops->port_start(dev)))   { snd3_ao_note(o, "port start", rc); return rc; }
    o->started = 1;
    return 0;
}

/* Fill every owned block up to `lead` ahead of the read head.  render is
 * called once per block filled; NULL writes silence.  `limit` caps the
 * total blocks written (the song length). */
static int snd3_ao_fill(snd3_ao *o, snd3_ao_render_fn render, void *ctx, uint64_t limit)
{
    if (o->written < o->consumed + 1u) {
        /* The read head passed the writer: skip ahead, bounded. */
        if (++o->resyncs > SND3_AO_MAX_RESYNC) {
            snd3_ao_note(o, "repeated underrun", SND3_AO_ERR_OVERRUN);
            return SND3_AO_ERR_OVERRUN;
        }
        printf("  audio: underrun, resync %u\n", (unsigned)o->resyncs);
        o->written = o->consumed + 1u;
    }
    while (o->written < o->consumed + 1u + o->lead && o->written < limit) {
        if (render) {
            const int rc = render(snd3_ao_l, snd3_ao_r, ctx);
            if (rc != 0)
                return rc;
            snd3_ao_put(o, snd3_ao_l, snd3_ao_r);
        } else {
            snd3_ao_put(o, NULL, NULL);
        }
    }
    return 0;
}

/* Render and play `ticks` ticks.  Returns 0, the first device failure, or
 * the render callback's non-zero result. */
static int snd3_ao_play(snd3_ao *o, uint32_t ticks, snd3_ao_render_fn render, void *ctx)
{
    if (!o->started) { snd3_ao_note(o, "play on a port that is not started", SND3_AO_ERR_STATE); return SND3_AO_ERR_STATE; }
    const uint64_t limit = 1u + (uint64_t)ticks;        /* written starts at 1 */
    uint32_t timeouts = 0;
    int rc = snd3_ao_fill(o, render, ctx, limit);
    while (rc == 0 && o->written < limit) {
        rc = o->ops->wait(o->dev, 4u * 1000u * 1000u);
        if (rc == SND3_AO_WAIT_TIMEOUT) {
            rc = 0;
            if (++timeouts > SND3_AO_MAX_TIMEOUTS) { snd3_ao_note(o, "no audio events", SND3_AO_ERR_TIMEOUT); return SND3_AO_ERR_TIMEOUT; }
            continue;                    /* not a tick: nothing rendered */
        }
        if (rc) { snd3_ao_note(o, "event wait", rc); return rc; }
        timeouts = 0;
        if ((rc = snd3_ao_observe(o)) == 0)
            rc = snd3_ao_fill(o, render, ctx, limit);
    }
    return rc;
}

/* Let the written audio play out (then one ring of silence), stop and
 * release everything held, attempting each valid step whatever failed
 * before.  Returns the first failure of the whole session.  A step that
 * fails keeps its ownership flag set, so a retry can release it. */
static int snd3_ao_close(snd3_ao *o)
{
    int rc;
    if (o->started) {
        const uint64_t end = o->written + o->n_block;   /* audio already written, then a ring of silence */
        uint32_t timeouts = 0;
        while (o->consumed + 1u < end) {
            rc = o->ops->wait(o->dev, 100u * 1000u);
            if (rc == SND3_AO_WAIT_TIMEOUT) {
                if (++timeouts > SND3_AO_MAX_TIMEOUTS) { snd3_ao_note(o, "tail drain: no audio events", SND3_AO_ERR_TIMEOUT); break; }
                continue;
            }
            if (rc) { snd3_ao_note(o, "tail drain: event wait", rc); break; }   /* a failed wait is not a drained tail */
            timeouts = 0;
            if (snd3_ao_observe(o) != 0) break;
            if (o->written < o->consumed + 1u) o->written = o->consumed + 1u;
            while (o->written < o->consumed + 1u + o->lead && o->written < end)
                snd3_ao_put(o, NULL, NULL);
        }
        if ((rc = o->ops->port_stop(o->dev))) snd3_ao_note(o, "port stop", rc); else o->started = 0;
    }
    if (o->queue_set) {
        if ((rc = o->ops->queue_detach(o->dev))) snd3_ao_note(o, "event queue detach", rc); else o->queue_set = 0;
    }
    if (o->queue_made) {
        if ((rc = o->ops->queue_destroy(o->dev))) snd3_ao_note(o, "event queue destroy", rc); else o->queue_made = 0;
    }
    if (o->port_open && !o->started) {
        if ((rc = o->ops->port_close(o->dev))) snd3_ao_note(o, "port close", rc); else o->port_open = 0;
    }
    if (o->inited && !o->port_open) {
        if ((rc = o->ops->quit(o->dev))) snd3_ao_note(o, "quit", rc); else o->inited = 0;
    }
    return o->first_err;
}

#endif /* SND3_AUDIO_OUT_CORE_H */
