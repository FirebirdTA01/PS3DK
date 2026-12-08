/* voice-loop-host.c - samples/audio/hello-ppu-voice/source/voice_loop_core.h
 * against a scripted fake device: the open and close order for a failure at
 * every step (what is called, what stays owned), and the loopback stream's
 * byte-count checks and audible-output verdict.  Prints "ok  <name>" or
 * "FAIL <name>" per check; exit 0 when all pass. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "voice_loop_core.h"

static int g_fail;
static void check(int ok, const char *name)
{
    printf("%s %s\n", ok ? "ok  " : "FAIL", name);
    if (!ok)
        g_fail = 1;
}

/* ---- Fake device ---------------------------------------------------------- */
enum { R_PASS, R_ODD, R_OVER, R_LATE, R_ZERO_THEN_PASS, R_HALF, R_ERR };
enum { W_ALL, W_HALF, W_ZERO_THEN_ALL, W_OVER, W_ODD, W_ERR };

typedef struct fake {
    char log[512];
    const char *fail_step;      /* lifecycle step that fails */
    int read_mode, write_mode;
    uint32_t calls_r, calls_w;
    int16_t fifo[65536];
    uint32_t fh, ft;            /* fifo head/tail (samples) */
    uint32_t emitted;           /* samples returned by read (late mode) */
} fake;

static int step(fake *f, const char *name)
{
    if (f->log[0])
        strcat(f->log, " ");
    strcat(f->log, name);
    return f->fail_step && strcmp(f->fail_step, name) == 0 ? -7 : 0;
}

static int f_load(void *d) { return step(d, "load"); }
static int f_init(void *d) { return step(d, "init"); }
static int f_cin(void *d, uint32_t *p) { *p = 11; return step(d, "cin"); }
static int f_cout(void *d, uint32_t *p) { *p = 22; return step(d, "cout"); }
static int f_connect(void *d, uint32_t i, uint32_t o) { return (i == 11 && o == 22) ? step(d, "connect") : -99; }
static int f_cc(void *d) { return step(d, "cc"); }
static int f_start(void *d) { return step(d, "start"); }
static int f_stop(void *d) { return step(d, "stop"); }
static int f_disc(void *d, uint32_t i, uint32_t o) { return (i == 11 && o == 22) ? step(d, "disc") : -99; }
static int f_del(void *d, uint32_t p) { return step(d, p == 22 ? "delout" : p == 11 ? "delin" : "del?"); }
static int f_end(void *d) { return step(d, "end"); }
static int f_cd(void *d) { return step(d, "cd"); }
static int f_unload(void *d) { return step(d, "unload"); }

static int f_write(void *d, uint32_t in, const void *data, uint32_t *size)
{
    fake *f = d;
    const int16_t *s = data;
    (void)in;
    ++f->calls_w;
    uint32_t n = *size / 2u;
    switch (f->write_mode) {
    case W_ERR:  return -5;
    case W_HALF: n = (n + 1u) / 2u; *size = n * 2u; break;
    case W_ZERO_THEN_ALL: if (f->calls_w <= 3u) { *size = 0; return 0; } break;
    case W_OVER: *size += 2u; break;
    case W_ODD:  *size -= 1u; break;
    default: break;
    }
    for (uint32_t i = 0; i < n; ++i)
        f->fifo[f->ft++ % 65536u] = s[i];
    return 0;
}

static int f_read(void *d, uint32_t out, void *data, uint32_t *size)
{
    fake *f = d;
    int16_t *s = data;
    (void)out;
    ++f->calls_r;
    const uint32_t want = *size / 2u;
    uint32_t n = 0;
    switch (f->read_mode) {
    case R_ERR: return -6;
    case R_LATE:
        /* valid sizes; silence until engine sample 30000, loud after */
        for (n = 0; n < want; ++n, ++f->emitted)
            s[n] = f->emitted < 30000u ? 0 : 1000;
        *size = n * 2u;
        return 0;
    case R_ZERO_THEN_PASS:
        if (f->calls_r <= 5u) { *size = 0; return 0; }
        break;
    default: break;
    }
    while (n < want && f->fh != f->ft)
        s[n++] = f->fifo[f->fh++ % 65536u];
    if (f->read_mode == R_HALF && n > 1u)
        n /= 2u;                    /* (the rest stays dropped: only the size rule matters) */
    *size = n * 2u;
    if (f->read_mode == R_ODD && n > 0u)
        *size = n * 2u + 1u;
    if (f->read_mode == R_OVER)
        *size = want * 2u + 2u;
    return 0;
}

static const voice_ops g_ops = {
    f_load, f_init, f_cin, f_cout, f_connect, f_cc, f_start,
    f_stop, f_disc, f_del, f_end, f_cd, f_unload, f_write, f_read,
};

#define OPEN_ALL  "load init cin cout connect cc start"

static fake g_f;
static voice_graph g_g;

static void fresh(const char *fail)
{
    memset(&g_f, 0, sizeof(g_f));
    g_f.fail_step = fail;
}

static int owned(const voice_graph *g)
{
    return g->loaded | g->inited | g->in_made | g->out_made | g->linked | g->container | g->started;
}

/* open with a failure at <fail>, then close: the full call log must equal
 * <expect> and nothing may stay owned */
static void open_fail_case(const char *fail, const char *core_step, const char *expect)
{
    char name[160];
    fresh(fail);
    int orc = voice_open(&g_g, &g_ops, &g_f);
    int crc = voice_close(&g_g);
    snprintf(name, sizeof(name), "open fails at %s: log '%s'", fail, expect);
    check(orc == -7 && crc == -7 && strcmp(g_f.log, expect) == 0 && !owned(&g_g)
          && g_g.first_step && strcmp(g_g.first_step, core_step) == 0 ? 1 : 0, name);
    if (strcmp(g_f.log, expect) != 0)
        printf("     got '%s'\n", g_f.log);
}

/* full open, then a close failure at <fail>: log and what stays owned */
static void close_fail_case(const char *fail, const char *expect_close,
                            int started, int linked, int ports, int inited, int container, int loaded)
{
    char name[200], expect[300];
    fresh(NULL);
    int orc = voice_open(&g_g, &g_ops, &g_f);
    g_f.fail_step = fail;
    int crc = voice_close(&g_g);
    snprintf(expect, sizeof(expect), OPEN_ALL " %s", expect_close);
    snprintf(name, sizeof(name), "close fails at %s: log '%s', owned s%d l%d p%d i%d c%d m%d",
             fail, expect_close, started, linked, ports, inited, container, loaded);
    check(orc == 0 && crc == -7 && strcmp(g_f.log, expect) == 0
          && g_g.started == started && g_g.linked == linked
          && (g_g.in_made + g_g.out_made) == ports && g_g.inited == inited
          && g_g.container == container && g_g.loaded == loaded ? 1 : 0, name);
    if (strcmp(g_f.log, expect) != 0)
        printf("     got '%s'\n", g_f.log);
}

/* ---- Stream ---------------------------------------------------------------- */
#define PHRASE 19200u
#define TICKS  450u

static int16_t loud_source(uint32_t f) { return (f & 1u) ? 8000 : -8000; }

static voice_stream g_s;
static float g_l[VOICE_OUT_FRAMES], g_r[VOICE_OUT_FRAMES];

static void run_stream(int read_mode, int write_mode, float *emitted_peak)
{
    fresh(NULL);
    g_f.read_mode = read_mode;
    g_f.write_mode = write_mode;
    (void)voice_open(&g_g, &g_ops, &g_f);
    voice_stream_init(&g_s, &g_g, loud_source, PHRASE);
    float peak = 0.0f;
    for (uint32_t t = 0; t < TICKS; ++t) {
        voice_stream_render(g_l, g_r, &g_s);
        for (uint32_t i = 0; i < VOICE_OUT_FRAMES; ++i) {
            float a = g_l[i] < 0.0f ? -g_l[i] : g_l[i];
            if (a > peak)
                peak = a;
        }
    }
    *emitted_peak = peak;
}

int main(void)
{
    /* lifecycle: clean open/close */
    fresh(NULL);
    int orc = voice_open(&g_g, &g_ops, &g_f);
    int crc = voice_close(&g_g);
    check(orc == 0 && crc == 0 && !owned(&g_g)
          && strcmp(g_f.log, OPEN_ALL " stop disc delout delin end cd unload") == 0,
          "clean open and close, full order");

    /* open failure at every step: only what was made is released, in order */
    open_fail_case("load", "load", "load");
    open_fail_case("init", "init", "load init unload");
    open_fail_case("cin", "create in", "load init cin end unload");
    open_fail_case("cout", "create out", "load init cin cout delin end unload");
    open_fail_case("connect", "connect", "load init cin cout connect delout delin end unload");
    open_fail_case("cc", "container", "load init cin cout connect cc disc delout delin end unload");
    open_fail_case("start", "start", "load init cin cout connect cc start disc delout delin end cd unload");

    /* close failure at every step */
    close_fail_case("stop", "stop", 1, 1, 2, 1, 1, 1);
    close_fail_case("disc", "stop disc end cd unload", 0, 0, 0, 0, 0, 0);
    close_fail_case("delout", "stop disc delout delin end cd unload", 0, 0, 0, 0, 0, 0);
    close_fail_case("delin", "stop disc delout delin end cd unload", 0, 0, 0, 0, 0, 0);
    close_fail_case("end", "stop disc delout delin end", 0, 0, 0, 1, 1, 1);
    close_fail_case("cd", "stop disc delout delin end cd unload", 0, 0, 0, 0, 1, 0);
    close_fail_case("unload", "stop disc delout delin end cd unload", 0, 0, 0, 0, 0, 1);

    /* a failure during use is the session's first failure */
    fresh(NULL);
    (void)voice_open(&g_g, &g_ops, &g_f);
    voice_fail(&g_g, "playback", -3);
    g_f.fail_step = "end";
    check(voice_close(&g_g) == -3 && strcmp(g_g.first_step, "playback") == 0 && g_g.container == 1,
          "use failure reported first; end failure still keeps the container");

    /* stream: valid sizes */
    float pk;
    run_stream(R_PASS, W_ALL, &pk);
    check(g_s.err == 0 && g_s.written == PHRASE && voice_stream_audible(&g_s) && pk > 0.2f,
          "passthrough: whole phrase written, audible output emitted");
    run_stream(R_ZERO_THEN_PASS, W_ZERO_THEN_ALL, &pk);
    check(g_s.err == 0 && g_s.written == PHRASE && voice_stream_audible(&g_s),
          "zero-byte writes and reads first are valid");
    run_stream(R_HALF, W_HALF, &pk);
    check(g_s.err == 0 && g_s.written == PHRASE && g_s.read > 0u,
          "partial even writes and reads are valid");

    /* stream: invalid sizes are failures and are not counted */
    run_stream(R_ODD, W_ALL, &pk);
    check(g_s.err == VOICE_ERR_SIZE && g_s.read == 0u && !voice_stream_audible(&g_s),
          "odd read size fails, nothing counted");
    run_stream(R_OVER, W_ALL, &pk);
    check(g_s.err == VOICE_ERR_SIZE && g_s.read == 0u && !voice_stream_audible(&g_s),
          "read size above the request fails, nothing counted");
    run_stream(R_PASS, W_OVER, &pk);
    check(g_s.err == VOICE_ERR_SIZE && g_s.written <= PHRASE && !voice_stream_audible(&g_s),
          "write size above the offer fails, written never passes the phrase");
    run_stream(R_PASS, W_ODD, &pk);
    check(g_s.err == VOICE_ERR_SIZE && g_s.written == 0u && !voice_stream_audible(&g_s),
          "odd write size fails, nothing counted");
    run_stream(R_ERR, W_ALL, &pk);
    check(g_s.err == -6 && g_g.first_err == -6 && !voice_stream_audible(&g_s),
          "read error fails the stream and the session");
    run_stream(R_PASS, W_ERR, &pk);
    check(g_s.err == -5 && g_g.first_err == -5 && !voice_stream_audible(&g_s),
          "write error fails the stream and the session");

    /* stream: judged on what was emitted to the player */
    run_stream(R_LATE, W_ALL, &pk);
    check(g_s.err == 0 && g_s.read > 30000u && !voice_stream_audible(&g_s),
          "late signal: too little emitted to the player is not audible");

    printf(g_fail ? "voice-loop-host: FAIL\n" : "voice-loop-host: PASS\n");
    return g_fail;
}
