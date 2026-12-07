/* Host model of samples/audio/common/snd3_audio_out_core.h against a
 * stateful fake device with a fake clock.  The fake rejects (and counts) any
 * use of a resource after it was released or before what it depends on
 * exists, so every case also proves the core never does that.
 *
 * Covered: owned-block writes (initial fill, a backlog after a multi-block
 * move, ring wrap), exact rendered-tick completion across a resync, an
 * unchanged read head on successful events and on timeouts (bounded by the
 * no-progress deadline, in playback and in the tail drain), a possible
 * whole-ring lap, repeated underruns, render failures, port-layout
 * refusals, a failure at every open stage, every close step failing once
 * (single call and two-call retry), and a failed tail wait.  Built by
 * snd3-audio-out-test.sh. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "snd3_audio_out_core.h"

enum { OP_INIT, OP_OPEN, OP_CONFIG, OP_QCREATE, OP_QATTACH, OP_QDRAIN, OP_START, OP_WAIT,
       OP_STOP, OP_QDETACH, OP_QDESTROY, OP_CLOSE, OP_QUIT, OP_N };
static const char *const op_name[OP_N] = { "init", "open", "config", "qcreate", "qattach", "qdrain", "start", "wait",
                                           "stop", "qdetach", "qdestroy", "close", "quit" };

#define NB 16u
#define TIMEOUT (-1000)
typedef struct { int step; uint64_t extra_us; } wait_ev;   /* step < 0: timeout */
typedef struct fake {
    int      fail[OP_N];           /* error to return from that op ... */
    int      fail_n[OP_N];         /* ... this many times (0 = every time) */
    int      calls[OP_N];
    int      violations;           /* use of a released / missing resource */
    int      audio_up, port_up, running, queue_up, attached;
    uint32_t channels, blocks, bytes;
    int      null_ring, null_ri;
    volatile uint64_t ri;
    uint64_t clock;
    float    ring[64u * SND3_AO_FRAMES * 2u];
    wait_ev  script[64];
    int      n_script, pos;
    int      auto_step;            /* after the script: step per wait (TIMEOUT for timeouts) */
} fake;

static int f_op(fake *f, int op, int needs)
{
    f->calls[op]++;
    if (!needs) { f->violations++; printf("    violation: %s without its resource\n", op_name[op]); return -99; }
    if (f->fail[op]) {
        const int rc = f->fail[op];
        if (f->fail_n[op] && --f->fail_n[op] == 0) f->fail[op] = 0;
        return rc;
    }
    return 0;
}
static int f_init(void *d)    { fake *f = d; int rc = f_op(f, OP_INIT, !f->audio_up); if (!rc) f->audio_up = 1; return rc; }
static int f_open(void *d)    { fake *f = d; int rc = f_op(f, OP_OPEN, f->audio_up && !f->port_up); if (!rc) f->port_up = 1; return rc; }
static int f_config(void *d, uint32_t *ch, uint32_t *bl, float **ring, volatile uint64_t **ri, uint32_t *bytes)
{
    fake *f = d;
    const int rc = f_op(f, OP_CONFIG, f->port_up);
    if (rc) return rc;
    *ch = f->channels; *bl = f->blocks; *bytes = f->bytes;
    *ring = f->null_ring ? NULL : f->ring;
    *ri = f->null_ri ? NULL : &f->ri;
    return 0;
}
static int f_qcreate(void *d)  { fake *f = d; int rc = f_op(f, OP_QCREATE, !f->queue_up); if (!rc) f->queue_up = 1; return rc; }
static int f_qattach(void *d)  { fake *f = d; int rc = f_op(f, OP_QATTACH, f->audio_up && f->queue_up && !f->attached); if (!rc) f->attached = 1; return rc; }
static int f_qdrain(void *d)   { fake *f = d; return f_op(f, OP_QDRAIN, f->queue_up); }
static int f_start(void *d)    { fake *f = d; int rc = f_op(f, OP_START, f->port_up && !f->running); if (!rc) f->running = 1; return rc; }
static int f_wait(void *d, uint32_t t)
{
    fake *f = d;
    (void)t;
    const int rc = f_op(f, OP_WAIT, f->queue_up && f->attached && f->running);
    if (rc) { f->clock += 1000u; return rc; }
    wait_ev ev;
    if (f->pos < f->n_script) ev = f->script[f->pos++];
    else { ev.step = f->auto_step; ev.extra_us = 0; }
    f->clock += ev.extra_us;
    if (ev.step == TIMEOUT) { f->clock += SND3_AO_WAIT_US; return SND3_AO_WAIT_TIMEOUT; }
    f->clock += SND3_AO_BLOCK_US;
    f->ri = (f->ri + (uint64_t)ev.step) % f->blocks;
    return 0;
}
static int f_stop(void *d)     { fake *f = d; int rc = f_op(f, OP_STOP, f->port_up && f->running); if (!rc) f->running = 0; return rc; }
static int f_qdetach(void *d)  { fake *f = d; int rc = f_op(f, OP_QDETACH, f->audio_up && f->queue_up && f->attached); if (!rc) f->attached = 0; return rc; }
static int f_qdestroy(void *d) { fake *f = d; int rc = f_op(f, OP_QDESTROY, f->queue_up && !f->attached); if (!rc) f->queue_up = 0; return rc; }
static int f_close(void *d)    { fake *f = d; int rc = f_op(f, OP_CLOSE, f->port_up && !f->running); if (!rc) f->port_up = 0; return rc; }
static int f_quit(void *d)     { fake *f = d; int rc = f_op(f, OP_QUIT, f->audio_up && !f->port_up && !f->attached); if (!rc) f->audio_up = 0; return rc; }
static void f_barrier(void)    { }
static uint64_t f_now(void *d) { return ((fake *)d)->clock; }

static const snd3_ao_ops fops = { f_init, f_open, f_config, f_qcreate, f_qattach, f_qdrain, f_start, f_wait,
                                  f_stop, f_qdetach, f_qdestroy, f_close, f_quit, f_barrier, f_now };

static void fake_reset(fake *f, uint64_t ri)
{
    memset(f, 0, sizeof(*f));
    f->channels = 2u; f->blocks = NB; f->bytes = NB * SND3_AO_FRAMES * 2u * (uint32_t)sizeof(float);
    f->ri = ri;
    f->clock = 1000000u;
    f->auto_step = 1;
}
static void script(fake *f, int n, const wait_ev *ev) { memcpy(f->script, ev, (size_t)n * sizeof(*ev)); f->n_script = n; f->pos = 0; }
static int all_released(const fake *f) { return !f->audio_up && !f->port_up && !f->running && !f->queue_up && !f->attached; }

/* Render tick k as the constant value k+1 in both channels. */
typedef struct {
    uint32_t ticks; int fail_at; int fail_rc;
    fake *dev; int slow_at; uint32_t slow_step; uint64_t slow_us;   /* device progress during one render */
} rctx;
static int render(float *l, float *r, void *ctx)
{
    rctx *c = (rctx *)ctx;
    if (c->fail_at >= 0 && (int)c->ticks == c->fail_at) return c->fail_rc;
    if (c->dev && (int)c->ticks == c->slow_at) {
        c->dev->clock += c->slow_us;
        c->dev->ri = (c->dev->ri + c->slow_step) % c->dev->blocks;
    }
    for (uint32_t i = 0; i < SND3_AO_FRAMES; i++) l[i] = r[i] = (float)(c->ticks + 1u);
    c->ticks++;
    return 0;
}
static void rctx_reset(rctx *c) { memset(c, 0, sizeof(*c)); c->fail_at = -1; c->slow_at = -1; }
static float block_value(const fake *f, uint32_t b) { return f->ring[(size_t)b * SND3_AO_FRAMES * 2u]; }

static int failures;
static void ok(int good, const char *what) { printf("%s %s\n", good ? "ok  " : "FAIL", what); failures += !good; }

int main(void)
{
    static fake f;
    snd3_ao o;
    rctx c;
    int rc;

    /* Initial fill from read index 5: 8 ticks fill blocks 6..13 at once. */
    fake_reset(&f, 5u);
    ok(snd3_ao_open(&o, &fops, &f) == 0, "open at read index 5");
    rctx_reset(&c);
    rc = snd3_ao_play(&o, 8u, render, &c);
    ok(rc == 0 && c.ticks == 8u && o.rendered == 8u && f.calls[OP_WAIT] == 0, "initial fill renders 8 ticks without waiting");
    ok(block_value(&f, 6u) == 1.0f && block_value(&f, 13u) == 8.0f && block_value(&f, 5u) == 0.0f,
       "ticks 1..8 land in blocks 6..13; the block under the read head is untouched");
    ok(snd3_ao_close(&o) == 0 && all_released(&f) && f.violations == 0, "close plays out the tail and releases everything");

    /* Backlog: the head moved 3 blocks before one notification. */
    fake_reset(&f, 5u);
    snd3_ao_open(&o, &fops, &f);
    rctx_reset(&c);
    { const wait_ev ev[] = { { 3, 0 } }; script(&f, 1, ev); }
    f.auto_step = TIMEOUT;                         /* nothing more after that one event */
    rc = snd3_ao_play(&o, 11u, render, &c);
    ok(rc == 0 && c.ticks == 11u && f.calls[OP_WAIT] == 1, "backlog: the head moved 3, exactly 3 more ticks rendered on that one event");
    ok(block_value(&f, 14u) == 9.0f && block_value(&f, 15u) == 10.0f && block_value(&f, 0u) == 11.0f
       && block_value(&f, 13u) == 8.0f, "backlog: ticks 9..11 land in blocks 14, 15, 0 (wrap), none overwritten");
    snd3_ao_close(&o);

    /* Exact completion across a resync: head 0, 20 ticks, the first event
     * moves the head 12 (past the 9 written). */
    fake_reset(&f, 0u);
    snd3_ao_open(&o, &fops, &f);
    rctx_reset(&c);
    { const wait_ev ev[] = { { 12, 0 } }; script(&f, 1, ev); }
    rc = snd3_ao_play(&o, 20u, render, &c);
    ok(rc == 0 && c.ticks == 20u && o.rendered == 20u && o.resyncs == 1u,
       "resync does not truncate: all 20 requested ticks rendered");
    snd3_ao_close(&o);

    /* Timeouts are not ticks: two timeouts, then one block of progress. */
    fake_reset(&f, 0u);
    snd3_ao_open(&o, &fops, &f);
    rctx_reset(&c);
    { const wait_ev ev[] = { { TIMEOUT, 0 }, { TIMEOUT, 0 }, { 1, 0 } }; script(&f, 3, ev); }
    rc = snd3_ao_play(&o, 9u, render, &c);
    ok(rc == 0 && c.ticks == 9u, "two timeouts render nothing; the next event renders one tick");
    snd3_ao_close(&o);

    /* Successful events that never move the head: the deadline fails
     * playback, and the tail drain is bounded the same way. */
    fake_reset(&f, 0u);
    snd3_ao_open(&o, &fops, &f);
    rctx_reset(&c);
    f.auto_step = 0;
    rc = snd3_ao_play(&o, 20u, render, &c);
    ok(rc == SND3_AO_ERR_STALL && c.ticks == 8u && f.calls[OP_WAIT] < 200,
       "stale successful events: no extra ticks, no-progress deadline fails playback");
    const int waits_before = f.calls[OP_WAIT];
    ok(snd3_ao_close(&o) == SND3_AO_ERR_STALL && f.calls[OP_WAIT] - waits_before < 200 && all_released(&f)
       && f.violations == 0, "stale events in the tail drain: bounded, then everything released");
    fake_reset(&f, 0u);
    snd3_ao_open(&o, &fops, &f);
    rctx_reset(&c);
    f.auto_step = TIMEOUT;
    rc = snd3_ao_play(&o, 20u, render, &c);
    ok(rc == SND3_AO_ERR_STALL && f.calls[OP_WAIT] <= 6, "timeouts only: the no-progress deadline fails playback");
    snd3_ao_close(&o);
    ok(all_released(&f) && f.violations == 0, "after a stalled playback, close releases everything");

    /* A possible whole-ring lap (more than a ring's worth of time between
     * looks, index apparently unchanged) is treated as an underrun. */
    fake_reset(&f, 0u);
    snd3_ao_open(&o, &fops, &f);
    rctx_reset(&c);
    { const wait_ev ev[] = { { 0, (uint64_t)NB * SND3_AO_BLOCK_US } }; script(&f, 1, ev); }
    rc = snd3_ao_play(&o, 12u, render, &c);
    ok(rc == 0 && o.resyncs == 1u && c.ticks == 12u, "possible ring lap: resync, playback completes exactly");
    snd3_ao_close(&o);

    /* A delayed event with the head unchanged, then a fill of the whole lead:
     * the block under the read head stays untouched, at head 0 and at a
     * nonzero head, and the count keeps mapping to the physical head. */
    {
        const uint64_t heads[2] = { 0u, 5u };
        for (unsigned k = 0; k < 2u; k++) {
            fake_reset(&f, heads[k]);
            snd3_ao_open(&o, &fops, &f);
            rctx_reset(&c);
            { const wait_ev ev[] = { { 0, (uint64_t)NB * SND3_AO_BLOCK_US } }; script(&f, 1, ev); }
            f.auto_step = TIMEOUT;
            rc = snd3_ao_play(&o, 16u, render, &c);
            char msg[112];
            snprintf(msg, sizeof msg, "delayed unchanged head at %u: lead refilled, active block %u untouched, count maps to it",
                     (unsigned)heads[k], (unsigned)heads[k]);
            ok(rc == 0 && c.ticks == 16u && block_value(&f, (uint32_t)heads[k]) == 0.0f
               && (o.base_ri + o.consumed) % NB == f.ri, msg);
            snd3_ao_close(&o);
        }
    }

    /* A slow render: the head reaches the prepared block while the first
     * tick renders.  The block is published ahead of the head instead. */
    fake_reset(&f, 0u);
    snd3_ao_open(&o, &fops, &f);
    rctx_reset(&c); c.dev = &f; c.slow_at = 0; c.slow_step = 1u; c.slow_us = SND3_AO_BLOCK_US;
    f.auto_step = TIMEOUT;
    rc = snd3_ao_play(&o, 8u, render, &c);
    ok(rc == 0 && f.ri == 1u && block_value(&f, 1u) == 0.0f && block_value(&f, 2u) == 1.0f && c.ticks == 8u,
       "slow render: the head moved onto the prepared block; tick 1 published ahead of it instead");
    snd3_ao_close(&o);

    /* A render slow enough for a possible full lap (head index unchanged). */
    fake_reset(&f, 3u);
    snd3_ao_open(&o, &fops, &f);
    rctx_reset(&c); c.dev = &f; c.slow_at = 2; c.slow_step = 0u; c.slow_us = (uint64_t)NB * SND3_AO_BLOCK_US + 1u;
    f.auto_step = TIMEOUT;
    rc = snd3_ao_play(&o, 8u, render, &c);
    ok(rc == 0 && block_value(&f, 3u) == 0.0f && o.resyncs == 1u && (o.base_ri + o.consumed) % NB == f.ri,
       "render across a possible lap: retargeted, the active block untouched, count maps to the head");
    snd3_ao_close(&o);

    /* Repeated underruns fail after the bound. */
    fake_reset(&f, 0u);
    snd3_ao_open(&o, &fops, &f);
    rctx_reset(&c);
    f.auto_step = 15;
    rc = snd3_ao_play(&o, 1000u, render, &c);
    ok(rc == SND3_AO_ERR_OVERRUN && o.resyncs == SND3_AO_MAX_RESYNC + 1u, "repeated underruns fail playback after the bound");
    snd3_ao_close(&o);

    /* Render failure stops playback with its code. */
    fake_reset(&f, 0u);
    snd3_ao_open(&o, &fops, &f);
    rctx_reset(&c); c.fail_at = 3; c.fail_rc = -55;
    ok(snd3_ao_play(&o, 20u, render, &c) == -55, "render failure returns its code");
    ok(snd3_ao_close(&o) == -55 && all_released(&f), "close after a render failure reports it and releases everything");

    /* Layout validation. */
    struct { const char *what; uint32_t ch, bl, bytes; int nr, ni; } lay[] = {
        { "4 channels", 4u, NB, NB * 2048u, 0, 0 }, { "0 blocks", 2u, 0u, 0u, 0, 0 },
        { "1 block", 2u, 1u, 2048u, 0, 0 }, { "65 blocks", 2u, 65u, 65u * 2048u, 0, 0 },
        { "ring too small", 2u, NB, NB * 2048u - 4u, 0, 0 }, { "null ring", 2u, NB, NB * 2048u, 1, 0 },
        { "null read index", 2u, NB, NB * 2048u, 0, 1 },
    };
    for (unsigned k = 0; k < sizeof(lay) / sizeof(lay[0]); k++) {
        fake_reset(&f, 0u);
        f.channels = lay[k].ch; f.blocks = lay[k].bl; f.bytes = lay[k].bytes;
        f.null_ring = lay[k].nr; f.null_ri = lay[k].ni;
        rc = snd3_ao_open(&o, &fops, &f);
        const int crc = snd3_ao_close(&o);
        char msg[96];
        snprintf(msg, sizeof msg, "layout %s refused before any copy; everything released", lay[k].what);
        ok(rc == SND3_AO_ERR_LAYOUT && crc == SND3_AO_ERR_LAYOUT && f.calls[OP_QCREATE] == 0 && all_released(&f)
           && f.violations == 0, msg);
    }
    fake_reset(&f, 99u);
    rc = snd3_ao_open(&o, &fops, &f);
    snd3_ao_close(&o);
    ok(rc == SND3_AO_ERR_LAYOUT && f.calls[OP_START] == 0 && all_released(&f), "read index outside the ring refused before start");

    /* A failure at each open stage: reported, and close releases exactly
     * what was acquired. */
    {
        const int stage[] = { OP_INIT, OP_OPEN, OP_CONFIG, OP_QCREATE, OP_QATTACH, OP_QDRAIN, OP_START };
        for (unsigned k = 0; k < sizeof(stage) / sizeof(stage[0]); k++) {
            fake_reset(&f, 0u);
            f.fail[stage[k]] = -88;
            rc = snd3_ao_open(&o, &fops, &f);
            const int crc = snd3_ao_close(&o);
            char msg[96];
            snprintf(msg, sizeof msg, "open fails at %s: reported, partial state released", op_name[stage[k]]);
            ok(rc == -88 && crc == -88 && all_released(&f) && f.violations == 0, msg);
        }
    }

    /* Each close step failing every time: the first failure is returned, the
     * independent steps still run, nothing is used after release. */
    {
        const int step[] = { OP_STOP, OP_QDETACH, OP_QDESTROY, OP_CLOSE, OP_QUIT };
        for (unsigned k = 0; k < sizeof(step) / sizeof(step[0]); k++) {
            fake_reset(&f, 0u);
            snd3_ao_open(&o, &fops, &f);
            f.fail[step[k]] = -77;
            const int crc = snd3_ao_close(&o);
            int good = crc == -77 && f.violations == 0;
            if (step[k] == OP_STOP)     good = good && f.running && f.port_up && f.audio_up && !f.attached && !f.queue_up;
            if (step[k] == OP_QDETACH)  good = good && f.attached && f.queue_up && f.audio_up && !f.port_up;
            if (step[k] == OP_QDESTROY) good = good && f.queue_up && !f.attached && !f.port_up && !f.audio_up;
            if (step[k] == OP_CLOSE)    good = good && f.port_up && f.audio_up && !f.queue_up;
            if (step[k] == OP_QUIT)     good = good && f.audio_up && !f.port_up && !f.queue_up;
            char msg[112];
            snprintf(msg, sizeof msg, "close step %s fails: reported, dependants kept, independent steps done", op_name[step[k]]);
            ok(good, msg);
        }
    }

    /* Two-call retry: the step fails once; the second close completes it
     * without using anything already released (and without a second drain). */
    {
        const int step[] = { OP_STOP, OP_QDETACH, OP_QDESTROY, OP_CLOSE, OP_QUIT };
        for (unsigned k = 0; k < sizeof(step) / sizeof(step[0]); k++) {
            fake_reset(&f, 0u);
            snd3_ao_open(&o, &fops, &f);
            f.fail[step[k]] = -77; f.fail_n[step[k]] = 1;
            const int c1 = snd3_ao_close(&o);
            const int waits = f.calls[OP_WAIT];
            const int c2 = snd3_ao_close(&o);
            char msg[112];
            snprintf(msg, sizeof msg, "close step %s fails once: a second close completes it, no reuse, no second drain",
                     op_name[step[k]]);
            ok(c1 == -77 && c2 == -77 && all_released(&f) && f.violations == 0 && f.calls[OP_WAIT] == waits
               && f.calls[step[k]] == 2, msg);
        }
    }

    /* A failed tail wait is not a drained tail: drain stops, stop still runs. */
    fake_reset(&f, 0u);
    snd3_ao_open(&o, &fops, &f);
    f.fail[OP_WAIT] = -77;
    ok(snd3_ao_close(&o) == -77 && f.calls[OP_WAIT] == 1 && all_released(&f) && f.violations == 0,
       "failed tail wait: reported, drain stopped, everything released");

    if (failures) { printf("snd3-audio-out: FAIL (%d)\n", failures); return 1; }
    printf("snd3-audio-out: PASS\n");
    return 0;
}
