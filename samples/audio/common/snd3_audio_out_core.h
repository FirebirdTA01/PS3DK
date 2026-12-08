/* snd3_audio_out_core.h - the device-independent core of the libsnd3 sample
 * player (samples/audio/common/snd3_audio_out.h binds it to cellAudio).
 *
 * It owns no SDK types: every device operation goes through the ops table,
 * so tests/sdk/snd3-audio-out-host.c drives it with deterministic fakes and
 * a fake clock.
 *
 * Playback.  The port is a ring of n_block blocks of SND3_AO_FRAMES stereo
 * float frames; the device reads block *read_index and advances it.  The
 * player tracks how far the read head has moved since its last look
 * (consumed) and renders a tick only into a block it owns - one ahead of
 * the read head and within `lead` blocks of it - so a burst of queued
 * notifications never renders twice into the same block.  Ticks rendered
 * are counted separately from blocks written: playback succeeds only when
 * exactly the requested number of ticks was rendered.
 *
 * Progress.  Any wait, whatever it returns, that leaves the read head where
 * it was counts towards a no-progress deadline (SND3_AO_STALL_US of clock
 * time); past it playback, or the tail drain, fails.  A modulo read index
 * cannot show a whole-ring lap, so when an event arrives after more time
 * than one ring's worth (n_block blocks) since the last look, a lap is
 * possible: that is treated as an underrun.  An underrun resynchronises the writer ahead of
 * the head; more than SND3_AO_MAX_RESYNC of them fail playback.
 *
 * Teardown.  Each step runs only when what it needs is still alive: the
 * tail is drained once (a retry goes straight to stop), the queue is
 * destroyed only after it was detached, the port is closed only after it
 * stopped, and audio is quit only when no port or attached queue remains.
 * A step that fails keeps its resource, and everything that depends on it,
 * so a later close can retry it.
 */
#ifndef SND3_AUDIO_OUT_CORE_H
#define SND3_AUDIO_OUT_CORE_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define SND3_AO_FRAMES        256u          /* one libsnd3 tick = one audio block */
#define SND3_AO_BLOCK_US      5334u         /* 256 frames at 48 kHz, rounded up */
#define SND3_AO_MAX_BLOCKS    64u
#define SND3_AO_STALL_US      500000u       /* no read-head progress for this long fails */
#define SND3_AO_MAX_RESYNC    8u
#define SND3_AO_WAIT_US       100000u       /* one wait */
#define SND3_AO_ERR_LAYOUT    (-1001)
#define SND3_AO_ERR_STALL     (-1002)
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
    uint64_t (*now_us)(void *dev);                      /* a monotonic clock */
} snd3_ao_ops;

typedef int (*snd3_ao_render_fn)(float *l, float *r, void *ctx);

typedef struct snd3_ao {
    const snd3_ao_ops *ops;
    void              *dev;
    /* what is currently held, so teardown releases exactly that */
    int inited, port_open, queue_made, queue_set, started, drained;
    uint32_t           n_block;
    uint32_t           lead;          /* blocks kept written ahead of the read head */
    float             *ring;
    volatile uint64_t *read_index;
    uint64_t           base_ri;       /* read index when the port started: block 0 of the count */
    uint64_t           last_ri;       /* read index at the last look */
    uint64_t           last_look_us;  /* clock at the last look */
    uint64_t           progress_us;   /* clock when the read head last moved */
    uint64_t           consumed;      /* blocks the device has read since start */
    uint64_t           written;       /* blocks the player has written since start */
    uint64_t           rendered;      /* ticks rendered into those blocks */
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

/* Underrun: the read head passed the writer (or may have lapped it).
 * Resynchronise just ahead of the head; bounded. */
static int snd3_ao_resync(snd3_ao *o, const char *why)
{
    if (++o->resyncs > SND3_AO_MAX_RESYNC) {
        snd3_ao_note(o, "repeated underrun", SND3_AO_ERR_OVERRUN);
        return SND3_AO_ERR_OVERRUN;
    }
    printf("  audio: %s, resync %u\n", why, (unsigned)o->resyncs);
    if (o->written < o->consumed + 1u)
        o->written = o->consumed + 1u;
    return 0;
}

/* Look at the read head: advance `consumed` by how far it moved, track
 * progress for the no-progress deadline, and treat a possible lap (more
 * than a ring's worth of time since the last look) as an underrun. */
static int snd3_ao_observe(snd3_ao *o, int got_event)
{
    o->ops->barrier();
    const uint64_t ri = *o->read_index;
    o->ops->barrier();
    const uint64_t now = o->ops->now_us(o->dev);
    if (ri >= o->n_block) {
        snd3_ao_note(o, "read index out of range", SND3_AO_ERR_LAYOUT);
        return SND3_AO_ERR_LAYOUT;
    }
    const uint64_t moved = (ri + o->n_block - o->last_ri) % o->n_block;
    /* Only a device that is still delivering events can have lapped us. */
    const int lapse = got_event && now - o->last_look_us > (uint64_t)o->n_block * SND3_AO_BLOCK_US;
    o->consumed += moved;
    o->last_ri = ri;
    o->last_look_us = now;
    if (moved)
        o->progress_us = now;
    if (lapse) {
        /* Whole laps cannot be counted from a modulo index: assume the head
         * is past everything written, at the next count that still maps to
         * the physical read index ((base_ri + consumed) % n_block == ri),
         * so the block under the head is never treated as owned. */
        const uint64_t target = o->written - 1u;
        if (o->consumed < target) {
            const uint64_t phase = (o->base_ri + target) % o->n_block;
            o->consumed = target + (ri + o->n_block - phase) % o->n_block;
        }
        o->progress_us = now;
        return snd3_ao_resync(o, "possible ring lap");
    }
    if (o->written < o->consumed + 1u)
        return snd3_ao_resync(o, "underrun");
    return 0;
}

/* Write one interleaved block into the block for `written` (owned: ahead of
 * the read head, within the lead) and publish it. */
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
    if (o->last_ri >= blocks) { snd3_ao_note(o, "read index out of range", SND3_AO_ERR_LAYOUT); return SND3_AO_ERR_LAYOUT; }
    o->base_ri = o->last_ri;
    o->written = 1;                     /* the block under the read head is never written */
    if ((rc = ops->port_start(dev)))   { snd3_ao_note(o, "port start", rc); return rc; }
    o->started = 1;
    o->last_look_us = o->progress_us = ops->now_us(dev);
    return 0;
}

/* Fill every owned block, rendering ticks until `ticks` have been rendered
 * (render == NULL writes silence and renders nothing). */
static int snd3_ao_fill(snd3_ao *o, snd3_ao_render_fn render, void *ctx, uint64_t ticks)
{
    while (o->written < o->consumed + 1u + o->lead) {
        if (render) {
            if (o->rendered >= ticks)
                break;
            int rc = render(snd3_ao_l, snd3_ao_r, ctx);
            if (rc != 0) {
                snd3_ao_note(o, "render", rc);
                return rc;
            }
            /* Rendering takes time: look at the head again before publishing,
             * so the block goes only where it is still owned (an underrun or
             * possible lap during the render retargets it ahead of the head). */
            if ((rc = snd3_ao_observe(o, 1)) != 0)
                return rc;
            snd3_ao_put(o, snd3_ao_l, snd3_ao_r);
            o->rendered++;
        } else {
            snd3_ao_put(o, NULL, NULL);
        }
    }
    return 0;
}

/* Wait for the next event and look at the read head; fails when the head
 * made no progress for SND3_AO_STALL_US, whatever the waits returned. */
static int snd3_ao_step(snd3_ao *o, const char *phase)
{
    int rc = o->ops->wait(o->dev, SND3_AO_WAIT_US);
    if (rc != 0 && rc != SND3_AO_WAIT_TIMEOUT) {
        snd3_ao_note(o, phase, rc);
        return rc;
    }
    if ((rc = snd3_ao_observe(o, rc == 0)) != 0)
        return rc;
    if (o->ops->now_us(o->dev) - o->progress_us > SND3_AO_STALL_US) {
        snd3_ao_note(o, "no read-head progress", SND3_AO_ERR_STALL);
        return SND3_AO_ERR_STALL;
    }
    return 0;
}

/* Render and play exactly `ticks` ticks.  Returns 0 only then; otherwise
 * the first device failure, a stall or repeated underrun, or the render
 * callback's non-zero result. */
static int snd3_ao_play(snd3_ao *o, uint32_t ticks, snd3_ao_render_fn render, void *ctx)
{
    if (!o->started || o->drained) {
        snd3_ao_note(o, "play on a port that is not playing", SND3_AO_ERR_STATE);
        return SND3_AO_ERR_STATE;
    }
    const uint64_t want = o->rendered + ticks;
    int rc = snd3_ao_fill(o, render, ctx, want);
    while (rc == 0 && o->rendered < want) {
        if ((rc = snd3_ao_step(o, "event wait")) == 0)
            rc = snd3_ao_fill(o, render, ctx, want);
    }
    return rc;
}

/* Let the written audio play out (then a ring of silence) once, stop and
 * release what is held - each step only when what it depends on is alive.
 * Returns the first failure of the session.  Calling it again retries the
 * steps that failed. */
static int snd3_ao_close(snd3_ao *o)
{
    int rc;
    if (o->started && !o->drained) {
        o->drained = 1;                                  /* one drain; a retry goes straight to stop */
        const uint64_t end = o->written + o->n_block;
        while (o->consumed + 1u < end) {
            if (snd3_ao_step(o, "tail drain: event wait") != 0)
                break;                                   /* a failed or stalled wait is not a drained tail */
            while (o->written < o->consumed + 1u + o->lead && o->written < end)
                snd3_ao_put(o, NULL, NULL);
        }
    }
    if (o->started) {
        if ((rc = o->ops->port_stop(o->dev))) snd3_ao_note(o, "port stop", rc); else o->started = 0;
    }
    if (o->queue_set) {
        if ((rc = o->ops->queue_detach(o->dev))) snd3_ao_note(o, "event queue detach", rc); else o->queue_set = 0;
    }
    if (o->queue_made && !o->queue_set) {
        if ((rc = o->ops->queue_destroy(o->dev))) snd3_ao_note(o, "event queue destroy", rc); else o->queue_made = 0;
    }
    if (o->port_open && !o->started) {
        if ((rc = o->ops->port_close(o->dev))) snd3_ao_note(o, "port close", rc); else o->port_open = 0;
    }
    if (o->inited && !o->port_open && !o->queue_set) {
        if ((rc = o->ops->quit(o->dev))) snd3_ao_note(o, "quit", rc); else o->inited = 0;
    }
    return o->first_err;
}

#endif /* SND3_AUDIO_OUT_CORE_H */
