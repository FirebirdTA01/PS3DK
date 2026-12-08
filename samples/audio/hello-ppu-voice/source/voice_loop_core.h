/* voice_loop_core.h - the libvoice loopback graph's lifecycle, device-independent.
 *
 * hello-ppu-voice binds these operations to libvoice, the memory container
 * syscalls and the sysmodule loader; tests/sdk/voice-loop-host.c binds them
 * to a scripted fake.  Open builds, in order: module load, libvoice init,
 * IN_PCMAUDIO port, OUT_PCMAUDIO port, connection, memory container, engine
 * start.  A failed step stops the open; what was made stays owned.
 *
 * Close releases only what is owned, and a step runs only once the steps it
 * depends on have succeeded:
 *   - stop: if it fails the engine may still be running, so nothing else is
 *     released (ports, libvoice, container and module all stay owned);
 *   - disconnect, then the two ports: a port is deleted only once it is no
 *     longer connected;
 *   - end: libvoice releases every port it still has; if it fails, the
 *     engine's memory may still be in use, so the container and the module
 *     stay owned;
 *   - the container, and the module, only after a successful end (or when
 *     libvoice was never initialised).
 * A failed step keeps its resource owned.  Close returns the first failure
 * of the whole session (open or close), else 0. */
#ifndef VOICE_LOOP_CORE_H
#define VOICE_LOOP_CORE_H

#include <stdint.h>

typedef struct voice_ops {
    int (*load)(void *d);
    int (*init)(void *d);
    int (*create_in)(void *d, uint32_t *port);
    int (*create_out)(void *d, uint32_t *port);
    int (*connect)(void *d, uint32_t in, uint32_t out);
    int (*container_create)(void *d);
    int (*start)(void *d);
    int (*stop)(void *d);
    int (*disconnect)(void *d, uint32_t in, uint32_t out);
    int (*delete_port)(void *d, uint32_t port);
    int (*end)(void *d);
    int (*container_destroy)(void *d);
    int (*unload)(void *d);
    /* data path: *size is bytes offered/requested in, bytes done out */
    int (*write)(void *d, uint32_t in, const void *data, uint32_t *size);
    int (*read)(void *d, uint32_t out, void *data, uint32_t *size);
} voice_ops;

typedef struct voice_graph {
    const voice_ops *ops;
    void *dev;
    uint32_t in_port, out_port;
    int loaded, inited, in_made, out_made, linked, container, started;
    int first_err;
    const char *first_step;     /* the step that failed first */
} voice_graph;

static void voice_note(voice_graph *g, const char *step, int rc)
{
    if (g->first_err == 0) {
        g->first_err = rc;
        g->first_step = step;
    }
}

/* Builds the graph; returns 0, or the failing step's code (also kept as the
 * session's first failure). */
static int voice_open(voice_graph *g, const voice_ops *ops, void *dev)
{
    int rc;
    g->ops = ops;
    g->dev = dev;
    g->in_port = g->out_port = 0;
    g->loaded = g->inited = g->in_made = g->out_made = 0;
    g->linked = g->container = g->started = 0;
    g->first_err = 0;
    g->first_step = 0;
    if ((rc = ops->load(dev)))                                { voice_note(g, "load", rc); return rc; }
    g->loaded = 1;
    if ((rc = ops->init(dev)))                                { voice_note(g, "init", rc); return rc; }
    g->inited = 1;
    if ((rc = ops->create_in(dev, &g->in_port)))              { voice_note(g, "create in", rc); return rc; }
    g->in_made = 1;
    if ((rc = ops->create_out(dev, &g->out_port)))            { voice_note(g, "create out", rc); return rc; }
    g->out_made = 1;
    if ((rc = ops->connect(dev, g->in_port, g->out_port)))    { voice_note(g, "connect", rc); return rc; }
    g->linked = 1;
    if ((rc = ops->container_create(dev)))                    { voice_note(g, "container", rc); return rc; }
    g->container = 1;
    if ((rc = ops->start(dev)))                               { voice_note(g, "start", rc); return rc; }
    g->started = 1;
    return 0;
}

/* Records a failure seen while the graph was in use (playback, a read). */
static void voice_fail(voice_graph *g, const char *step, int rc)
{
    if (rc)
        voice_note(g, step, rc);
}

static int voice_close(voice_graph *g)
{
    const voice_ops *ops = g->ops;
    void *d = g->dev;
    int rc;

    if (g->started) {
        if ((rc = ops->stop(d))) {
            voice_note(g, "stop", rc);
            return g->first_err;        /* the engine may still run: keep everything */
        }
        g->started = 0;
    }
    if (g->linked) {
        if ((rc = ops->disconnect(d, g->in_port, g->out_port)))
            voice_note(g, "disconnect", rc);
        else
            g->linked = 0;
    }
    if (!g->linked) {
        if (g->out_made) {
            if ((rc = ops->delete_port(d, g->out_port)))
                voice_note(g, "delete out", rc);
            else
                g->out_made = 0;
        }
        if (g->in_made) {
            if ((rc = ops->delete_port(d, g->in_port)))
                voice_note(g, "delete in", rc);
            else
                g->in_made = 0;
        }
    }
    if (g->inited) {
        if ((rc = ops->end(d))) {
            voice_note(g, "end", rc);
        } else {
            g->inited = 0;
            /* libvoice released whatever ports and edges it still had */
            g->linked = g->in_made = g->out_made = 0;
        }
    }
    if (!g->inited) {
        if (g->container) {
            if ((rc = ops->container_destroy(d)))
                voice_note(g, "container destroy", rc);
            else
                g->container = 0;
        }
        if (g->loaded) {
            if ((rc = ops->unload(d)))
                voice_note(g, "unload", rc);
            else
                g->loaded = 0;
        }
    }
    return g->first_err;
}

/* ---- The loopback stream ------------------------------------------------
 * Each 48 kHz output block: offer the engine the next slice of the input
 * phrase, take what it has produced, then emit 256 frames, holding each
 * 16 kHz engine sample for three frames (silence while nothing is queued).
 * A returned byte count is accepted only when it is a whole number of
 * samples no larger than what was offered or requested; anything else is a
 * failure and nothing of it is counted.  The verdict is judged on what was
 * emitted to the audio player, not on what was read back. */

#define VOICE_IN_RATE      16000u
#define VOICE_SLICE        256u                         /* samples per write/read */
#define VOICE_RING         16384u                       /* engine samples waiting */
#define VOICE_OUT_FRAMES   256u                         /* one audio block */

typedef int16_t (*voice_source_fn)(uint32_t frame);     /* the input phrase */

typedef struct voice_stream {
    voice_graph *g;
    voice_source_fn source;
    uint32_t source_frames;     /* input length, engine samples */
    uint32_t written;           /* input samples the engine accepted */
    uint32_t read;              /* engine samples queued for playback */
    int16_t  ring[VOICE_RING];
    uint32_t head, tail;        /* tail - head samples queued */
    uint32_t phase;             /* 48 kHz frames emitted from the ring */
    uint32_t played;            /* engine samples fully emitted */
    float    played_peak;       /* largest |value| handed to the player */
    uint32_t played_loud;       /* emitted engine samples above the floor */
    int      err;               /* first stream failure (also noted on g) */
} voice_stream;

#define VOICE_LOUD_FLOOR   (512.0f / 32768.0f)          /* -36 dBFS */
#define VOICE_ERR_SIZE     (-0x5653)                    /* a byte count out of range */

static void voice_stream_init(voice_stream *s, voice_graph *g, voice_source_fn src, uint32_t frames)
{
    s->g = g;
    s->source = src;
    s->source_frames = frames;
    s->written = s->read = s->head = s->tail = s->phase = s->played = s->played_loud = 0;
    s->played_peak = 0.0f;
    s->err = 0;
}

static void voice_stream_fail(voice_stream *s, const char *step, int rc)
{
    if (!s->err)
        s->err = rc;
    voice_fail(s->g, step, rc);
}

static int voice_size_ok(uint32_t got, uint32_t asked)
{
    return got <= asked && (got % (uint32_t)sizeof(int16_t)) == 0u;
}

static void voice_stream_pump(voice_stream *s)
{
    const voice_ops *ops = s->g->ops;
    void *d = s->g->dev;
    int16_t buf[VOICE_SLICE];

    if (s->err)
        return;
    if (s->written < s->source_frames) {
        uint32_t n = s->source_frames - s->written;
        if (n > VOICE_SLICE)
            n = VOICE_SLICE;
        for (uint32_t i = 0; i < n; ++i)
            buf[i] = s->source(s->written + i);
        const uint32_t asked = n * (uint32_t)sizeof(int16_t);
        uint32_t size = asked;
        const int rc = ops->write(d, s->g->in_port, buf, &size);
        if (rc) {
            voice_stream_fail(s, "write", rc);
            return;
        }
        if (!voice_size_ok(size, asked)) {
            voice_stream_fail(s, "write size", VOICE_ERR_SIZE);
            return;
        }
        s->written += size / (uint32_t)sizeof(int16_t);
    }
    {
        const uint32_t room = VOICE_RING - (s->tail - s->head);
        const uint32_t want = room < VOICE_SLICE ? room : VOICE_SLICE;
        if (want == 0u)
            return;
        const uint32_t asked = want * (uint32_t)sizeof(int16_t);
        uint32_t size = asked;
        const int rc = ops->read(d, s->g->out_port, buf, &size);
        if (rc) {
            voice_stream_fail(s, "read", rc);
            return;
        }
        if (!voice_size_ok(size, asked)) {
            voice_stream_fail(s, "read size", VOICE_ERR_SIZE);
            return;
        }
        const uint32_t got = size / (uint32_t)sizeof(int16_t);
        for (uint32_t i = 0; i < got; ++i)
            s->ring[s->tail++ % VOICE_RING] = buf[i];
        s->read += got;
    }
}

/* One audio block for the player.  Returns 0; a stream failure is kept on
 * the stream and the graph and judged after playback. */
static int voice_stream_render(float *l, float *r, void *ctx)
{
    voice_stream *s = (voice_stream *)ctx;
    voice_stream_pump(s);
    for (uint32_t i = 0; i < VOICE_OUT_FRAMES; ++i) {
        float v = 0.0f;
        if (s->head != s->tail) {
            v = (float)s->ring[s->head % VOICE_RING] / 32768.0f;
            const float a = v < 0.0f ? -v : v;
            if (a > s->played_peak)
                s->played_peak = a;
            if (++s->phase % 3u == 0u) {
                if (a >= VOICE_LOUD_FLOOR)
                    ++s->played_loud;
                ++s->played;
                ++s->head;
            }
        }
        l[i] = r[i] = v;
    }
    return 0;
}

/* Audible: no stream failure, and at least half the phrase's length of
 * engine samples above -36 dBFS was handed to the player. */
static int voice_stream_audible(const voice_stream *s)
{
    return s->err == 0 && s->played_loud >= s->source_frames / 2u
        && s->played_peak >= VOICE_LOUD_FLOOR;
}

#endif /* VOICE_LOOP_CORE_H */
