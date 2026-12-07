/* Host model of samples/audio/common/snd3_audio_out_core.h with a scripted
 * fake device: block ownership under a backlog of notifications, an
 * unchanged read index, ring wrap, timeouts (never a tick), a skipped read
 * head and repeated underruns, port-layout validation, and first-failure
 * reporting with full teardown for every open stage and every close step.
 * Built by snd3-audio-out-test.sh. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "snd3_audio_out_core.h"

enum { OP_INIT, OP_OPEN, OP_CONFIG, OP_QCREATE, OP_QATTACH, OP_QDRAIN, OP_START, OP_WAIT,
       OP_STOP, OP_QDETACH, OP_QDESTROY, OP_CLOSE, OP_QUIT, OP_N };
static const char *const op_name[OP_N] = { "init", "open", "config", "qcreate", "qattach", "qdrain", "start", "wait",
                                           "stop", "qdetach", "qdestroy", "close", "quit" };

#define NB 16u
typedef struct fake {
    int      fail[OP_N];          /* error to return from that op (wait: every call) */
    int      calls[OP_N];
    uint32_t channels, blocks, bytes;
    int      null_ring, null_ri;
    volatile uint64_t ri;
    float    ring[64u * SND3_AO_FRAMES * 2u];
    /* scripted waits: each entry is the read-index step taken before the
     * event is delivered, or -1 for a timeout */
    int      script[64];
    int      n_script, pos;
    int      auto_step;           /* after the script: advance by this per wait (0 = timeout) */
} fake;

static int f_op(fake *f, int op) { f->calls[op]++; return f->fail[op]; }
static int f_init(void *d)    { return f_op((fake *)d, OP_INIT); }
static int f_open(void *d)    { return f_op((fake *)d, OP_OPEN); }
static int f_config(void *d, uint32_t *ch, uint32_t *bl, float **ring, volatile uint64_t **ri, uint32_t *bytes)
{
    fake *f = (fake *)d;
    const int rc = f_op(f, OP_CONFIG);
    if (rc) return rc;
    *ch = f->channels; *bl = f->blocks; *bytes = f->bytes;
    *ring = f->null_ring ? NULL : f->ring;
    *ri = f->null_ri ? NULL : &f->ri;
    return 0;
}
static int f_qcreate(void *d)  { return f_op((fake *)d, OP_QCREATE); }
static int f_qattach(void *d)  { return f_op((fake *)d, OP_QATTACH); }
static int f_qdrain(void *d)   { return f_op((fake *)d, OP_QDRAIN); }
static int f_start(void *d)    { return f_op((fake *)d, OP_START); }
static int f_wait(void *d, uint32_t t)
{
    fake *f = (fake *)d;
    (void)t;
    const int rc = f_op(f, OP_WAIT);
    if (rc) return rc;
    int step;
    if (f->pos < f->n_script) step = f->script[f->pos++];
    else step = f->auto_step ? f->auto_step : -1;
    if (step < 0) return SND3_AO_WAIT_TIMEOUT;
    f->ri = (f->ri + (uint64_t)step) % f->blocks;
    return 0;
}
static int f_stop(void *d)     { return f_op((fake *)d, OP_STOP); }
static int f_qdetach(void *d)  { return f_op((fake *)d, OP_QDETACH); }
static int f_qdestroy(void *d) { return f_op((fake *)d, OP_QDESTROY); }
static int f_close(void *d)    { return f_op((fake *)d, OP_CLOSE); }
static int f_quit(void *d)     { return f_op((fake *)d, OP_QUIT); }
static void f_barrier(void)    { }

static const snd3_ao_ops fops = { f_init, f_open, f_config, f_qcreate, f_qattach, f_qdrain, f_start, f_wait,
                                  f_stop, f_qdetach, f_qdestroy, f_close, f_quit, f_barrier };

static void fake_reset(fake *f, uint64_t ri)
{
    memset(f, 0, sizeof(*f));
    f->channels = 2u; f->blocks = NB; f->bytes = NB * SND3_AO_FRAMES * 2u * (uint32_t)sizeof(float);
    f->ri = ri;
    f->auto_step = 1;
}

/* Render tick k as the constant value k+1 in both channels. */
typedef struct { uint32_t ticks; int fail_at; int fail_rc; } rctx;
static int render(float *l, float *r, void *ctx)
{
    rctx *c = (rctx *)ctx;
    if (c->fail_at >= 0 && (int)c->ticks == c->fail_at) return c->fail_rc;
    for (uint32_t i = 0; i < SND3_AO_FRAMES; i++) l[i] = r[i] = (float)(c->ticks + 1u);
    c->ticks++;
    return 0;
}
static float block_value(const fake *f, uint32_t b) { return f->ring[(size_t)b * SND3_AO_FRAMES * 2u]; }

static int failures;
static void ok(int good, const char *what) { printf("%s %s\n", good ? "ok  " : "FAIL", what); failures += !good; }

/* Teardown released exactly what open had acquired, in the right count. */
static int released_all(const fake *f, int started, int queue, int port, int inited)
{
    return f->calls[OP_STOP] == started && f->calls[OP_QDETACH] == queue && f->calls[OP_QDESTROY] == queue
        && f->calls[OP_CLOSE] == port && f->calls[OP_QUIT] == inited;
}

int main(void)
{
    static fake f;
    snd3_ao o;
    rctx c;

    /* Normal start at read index 5: lead = 8 blocks filled at once, ahead of the head. */
    fake_reset(&f, 5u);
    ok(snd3_ao_open(&o, &fops, &f) == 0, "open at read index 5");
    memset(&c, 0, sizeof(c)); c.fail_at = -1;
    f.n_script = 1; f.script[0] = 0;               /* first event: index unchanged */
    f.auto_step = -1;
    ok(snd3_ao_play(&o, 8u, render, &c) == 0 && c.ticks == 8u, "initial fill renders the lead (8 ticks) and stops at the song length");
    ok(block_value(&f, 6u) == 1.0f && block_value(&f, 13u) == 8.0f && block_value(&f, 5u) == 0.0f,
       "ticks 1..8 land in blocks 6..13; the block under the read head is untouched");
    snd3_ao_close(&o);

    /* Backlog: the head moved 3 blocks before one notification arrived (the
     * others coalesced) - three new blocks rendered into three distinct
     * blocks, none lost, none rendered twice. */
    fake_reset(&f, 5u);
    snd3_ao_open(&o, &fops, &f);
    memset(&c, 0, sizeof(c)); c.fail_at = -1;
    f.n_script = 1; f.script[0] = 3;
    f.auto_step = -1;
    ok(snd3_ao_play(&o, 11u, render, &c) == 0 && c.ticks == 11u, "backlog: the head moved 3, exactly 3 more ticks rendered");
    ok(block_value(&f, 14u) == 9.0f && block_value(&f, 15u) == 10.0f && block_value(&f, 0u) == 11.0f,
       "backlog: ticks 9..11 land in blocks 14, 15, 0 (wrap), none overwritten");
    ok(block_value(&f, 13u) == 8.0f, "backlog: tick 8 still in block 13");
    snd3_ao_close(&o);

    /* Unchanged index on repeated events: nothing new is rendered. */
    fake_reset(&f, 0u);
    snd3_ao_open(&o, &fops, &f);
    memset(&c, 0, sizeof(c)); c.fail_at = -1;
    f.n_script = 4; f.script[0] = 0; f.script[1] = 0; f.script[2] = 0; f.script[3] = 0;
    f.auto_step = -1;
    ok(snd3_ao_play(&o, 20u, render, &c) == SND3_AO_ERR_TIMEOUT && c.ticks == 8u,
       "unchanged index: no extra ticks; the following timeouts fail playback");
    snd3_ao_close(&o);

    /* Timeout is not a tick: a couple of timeouts in between change nothing. */
    fake_reset(&f, 0u);
    snd3_ao_open(&o, &fops, &f);
    memset(&c, 0, sizeof(c)); c.fail_at = -1;
    f.n_script = 3; f.script[0] = -1; f.script[1] = -1; f.script[2] = 1;
    f.auto_step = -1;
    ok(snd3_ao_play(&o, 9u, render, &c) == 0 && c.ticks == 9u, "two timeouts render nothing; the next event renders one tick");
    snd3_ao_close(&o);

    /* Skipped read head (the head passed the writer): resync ahead, bounded. */
    fake_reset(&f, 0u);
    snd3_ao_open(&o, &fops, &f);
    memset(&c, 0, sizeof(c)); c.fail_at = -1;
    f.n_script = 1; f.script[0] = 12;             /* written = 9, head now at 12 */
    f.auto_step = -1;
    ok(snd3_ao_play(&o, 30u, render, &c) == SND3_AO_ERR_TIMEOUT && o.resyncs == 1u && block_value(&f, 13u) == 9.0f,
       "skipped read head: one resync, the next tick goes just ahead of the head");
    snd3_ao_close(&o);
    fake_reset(&f, 0u);
    snd3_ao_open(&o, &fops, &f);
    memset(&c, 0, sizeof(c)); c.fail_at = -1;
    f.auto_step = 15;                              /* keeps lapping the writer */
    ok(snd3_ao_play(&o, 1000u, render, &c) == SND3_AO_ERR_OVERRUN && o.resyncs == SND3_AO_MAX_RESYNC + 1u,
       "repeated underruns fail playback after the bound");
    snd3_ao_close(&o);

    /* Render failure stops playback with its code. */
    fake_reset(&f, 0u);
    snd3_ao_open(&o, &fops, &f);
    memset(&c, 0, sizeof(c)); c.fail_at = 3; c.fail_rc = -55;
    ok(snd3_ao_play(&o, 20u, render, &c) == -55, "render failure returns its code");
    snd3_ao_close(&o);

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
        const int rc = snd3_ao_open(&o, &fops, &f);
        const int crc = snd3_ao_close(&o);
        char msg[96];
        snprintf(msg, sizeof msg, "layout %s refused before any copy; port and audio released", lay[k].what);
        ok(rc == SND3_AO_ERR_LAYOUT && crc == SND3_AO_ERR_LAYOUT && f.calls[OP_QCREATE] == 0
           && released_all(&f, 0, 0, 1, 1), msg);
    }
    fake_reset(&f, 99u);
    {
        const int rc = snd3_ao_open(&o, &fops, &f);
        snd3_ao_close(&o);
        ok(rc == SND3_AO_ERR_LAYOUT && f.calls[OP_START] == 0, "read index outside the ring refused before start");
    }

    /* A failure at each open stage: open returns it, close returns the same
     * first failure and releases exactly what was acquired. */
    {
        const int stage[] = { OP_INIT, OP_OPEN, OP_CONFIG, OP_QCREATE, OP_QATTACH, OP_QDRAIN, OP_START };
        for (unsigned k = 0; k < sizeof(stage) / sizeof(stage[0]); k++) {
            fake_reset(&f, 0u);
            f.fail[stage[k]] = -88;
            const int rc = snd3_ao_open(&o, &fops, &f);
            const int crc = snd3_ao_close(&o);
            const int inited = stage[k] > OP_INIT, port = stage[k] > OP_OPEN;
            const int queue = stage[k] > OP_QATTACH;      /* create and attach both done */
            const int qmade = stage[k] > OP_QCREATE;
            int good = rc == -88 && crc == -88 && f.calls[OP_STOP] == 0 && f.calls[OP_CLOSE] == port
                    && f.calls[OP_QUIT] == inited && f.calls[OP_QDESTROY] == qmade && f.calls[OP_QDETACH] == queue;
            char msg[96];
            snprintf(msg, sizeof msg, "open fails at %s: reported, partial state released", op_name[stage[k]]);
            ok(good, msg);
        }
    }

    /* Close-step failures: the first is returned, every other valid step is
     * still attempted, and the failed step keeps its ownership. */
    {
        const int step[] = { OP_WAIT, OP_STOP, OP_QDETACH, OP_QDESTROY, OP_CLOSE, OP_QUIT };
        for (unsigned k = 0; k < sizeof(step) / sizeof(step[0]); k++) {
            fake_reset(&f, 0u);
            snd3_ao_open(&o, &fops, &f);
            f.fail[step[k]] = -77;
            const int crc = snd3_ao_close(&o);
            int good = crc == -77;
            if (step[k] == OP_WAIT) good = good && f.calls[OP_WAIT] == 1 && f.calls[OP_STOP] == 1 && f.calls[OP_QUIT] == 1;
            if (step[k] == OP_STOP) good = good && o.started == 1 && f.calls[OP_QDETACH] == 1 && f.calls[OP_QDESTROY] == 1
                                          && f.calls[OP_CLOSE] == 0 && f.calls[OP_QUIT] == 0;
            if (step[k] == OP_QDETACH) good = good && o.queue_set == 1 && f.calls[OP_QDESTROY] == 1 && f.calls[OP_CLOSE] == 1;
            if (step[k] == OP_QDESTROY) good = good && o.queue_made == 1 && f.calls[OP_CLOSE] == 1 && f.calls[OP_QUIT] == 1;
            if (step[k] == OP_CLOSE) good = good && o.port_open == 1 && f.calls[OP_QUIT] == 0;
            if (step[k] == OP_QUIT) good = good && o.inited == 1;
            char msg[96];
            snprintf(msg, sizeof msg, "close step %s fails: first failure returned, other steps attempted", op_name[step[k]]);
            ok(good, msg);
        }
    }

    /* A wait failure during close is not a drained tail: stop still runs. */
    fake_reset(&f, 0u);
    snd3_ao_open(&o, &fops, &f);
    f.fail[OP_WAIT] = -77;
    ok(snd3_ao_close(&o) == -77 && f.calls[OP_WAIT] == 1, "failed tail wait stops the drain at once and is reported");

    if (failures) { printf("snd3-audio-out: FAIL (%d)\n", failures); return 1; }
    printf("snd3-audio-out: PASS\n");
    return 0;
}
