/*
 * Host model of the overlapped GCM FIFO wrap (sdk/libgcm_cmd/src/ps3tc_fifo_overlap.h).
 *
 * A simulated RSX fetcher reads command words only while GET != PUT.  It
 * parses the stream like the real front end: a method header with count n
 * is followed by n data words; an old-style JUMP moves GET; a CALL pushes the
 * return address and moves GET (here into an external buffer, above or below
 * the ring); a RETURN pops it.  A simulated CPU emits method packets whose
 * data words are a running sequence number, sometimes a CALL to the external
 * buffer (which holds one packet and a RETURN), and sometimes a forward JUMP
 * over a gap inside the ring.  It calls the overlap reserve whenever a packet
 * would pass the writable end, and flushes (PUT = current) at random or never.
 * The fetcher runs a random number of words between CPU steps and inside
 * every pause, so the GPU is sometimes far behind, sometimes caught up, and
 * sometimes stalled; a CALL can keep GET outside the ring for a while.
 *
 * Checked for every run: every sequence word is fetched exactly once and in
 * order, every word parsed as a header is a header the CPU wrote (nothing is
 * overwritten before it is fetched), and after a final flush the fetcher
 * drains to PUT.  A reserve that can never make room fails the run.
 *
 * Deterministic cases: a packet larger than the space below the tail (a 128-word ring, emit 80 words
 * then reserve 80), and packets of the largest size the callback accepts.
 *
 * Built by fifo-overlap-test.sh against the real header (must pass) and
 * against mutants (must fail).
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ps3tc_fifo_overlap.h"

#ifndef WORDS
#define WORDS 512u
#endif
#define BASE      0x10000u                 /* IO offset of ring word 0 = begin */
#define EXT_WORDS 64u
#define GUARD_W   (PS3TC_FIFO_OVERLAP_GUARD_BYTES / 4u)
#define MAX_PKT   (WORDS - 1u - GUARD_W)   /* the callback halts on count + guard > ring */
#define HDR(n)    (((uint32_t)(n) << 18) | 0x0100u)
#define RETURN_W  0x00020000u

typedef struct {
    uint32_t fifo[WORDS];
    uint32_t ext[EXT_WORDS];
    uint32_t ext_base;               /* IO offset of the external buffer */
    volatile uint32_t put, get;
    uint32_t ret;                    /* one-level CALL stack */
    int in_call;
    unsigned data_left;              /* data words left in the current packet */
    int in_ext_packet;
    uint32_t next_expected;
    unsigned long fetched, errors;
    uint64_t rng;
    unsigned stall;
} model;

static model *g_m;
static uint32_t rnd(model *m) { m->rng = m->rng * 6364136223846793005ull + 1442695040888963407ull; return (uint32_t)(m->rng >> 33); }
static int in_ring(uint32_t off) { return off >= BASE && off < BASE + 4u * WORDS; }
static uint32_t *word_at(model *m, uint32_t off)
{
    if (in_ring(off)) return &m->fifo[(off - BASE) / 4u];
    if (off >= m->ext_base && off < m->ext_base + 4u * EXT_WORDS) return &m->ext[(off - m->ext_base) / 4u];
    return NULL;
}
static void bad(model *m, const char *what, uint32_t w)
{
    if (m->errors < 5) fprintf(stderr, "  %s 0x%x at get 0x%x\n", what, w, m->get);
    m->errors++;
}

/* Fetch up to n words (fewer if GET reaches PUT). */
static void fetch(model *m, unsigned n)
{
    while (n-- && m->get != m->put) {
        uint32_t *wp = word_at(m, m->get);
        if (!wp) { bad(m, "GET outside memory", 0); m->get = m->put; return; }
        const uint32_t w = *wp;
        if (m->data_left) {
            if (!m->in_ext_packet) {
                if (w != m->next_expected) { bad(m, "data word", w); m->next_expected = w; }
                m->next_expected++;
                m->fetched++;
            }
            m->data_left--;
            m->get += 4u;
            continue;
        }
        if ((w & 0xe0000003u) == PS3TC_NV40_JUMP_FLAG) { m->get = w & 0x1ffffffcu; continue; }
        if ((w & 3u) == 2u) {
            if (m->in_call) { bad(m, "nested CALL", w); return; }
            m->in_call = 1; m->ret = m->get + 4u; m->get = w & ~3u; continue;
        }
        if (w == RETURN_W) {
            if (!m->in_call) { bad(m, "RETURN outside a CALL", w); return; }
            m->in_call = 0; m->get = m->ret; continue;
        }
        if ((w & ~0x1ffc0000u) != 0x0100u) { bad(m, "not a header", w); m->get += 4u; continue; }
        m->data_left = (w >> 18) & 0x7ffu;
        m->in_ext_packet = !in_ring(m->get);
        m->get += 4u;
    }
}

static void store(void *arg, uint32_t off, uint32_t word) { *word_at((model *)arg, off) = word; }
static uint32_t load(void *arg, uint32_t off) { return *word_at((model *)arg, off); }
static void barrier(void *arg) { (void)arg; }
static void pause_fn(void *arg, uint32_t spins)
{
    model *m = (model *)arg;
    if (spins > 200000u) {
        fprintf(stderr, "  reserve deadlocked: get 0x%x put 0x%x\n", m->get, m->put);
        exit(1);
    }
    if (m->stall) { m->stall--; return; }
    fetch(m, 1 + rnd(m) % 16u);
}

typedef struct {
    const char *name;
    unsigned flush_pct, maxpkt, gpu_rate, stall_pct, call_pct, jump_pct;
    int ext_below;          /* external buffer below the ring instead of above */
} scenario;

typedef struct { model m; ps3tc_fifo_overlap_state s; ps3tc_fifo_overlap_port p; uint32_t cur, end, value; } rig;

static void rig_init(rig *r, uint64_t seed, int ext_below)
{
    memset(r, 0, sizeof *r);
    r->m.rng = seed; r->m.put = r->m.get = BASE; r->m.next_expected = 1;
    r->m.ext_base = ext_below ? 0x1000u : BASE + 4u * WORDS + 0x1000u;
    /* The external buffer: one 2-word packet (data not checked) and a RETURN. */
    r->m.ext[0] = HDR(2); r->m.ext[1] = 0xdead0001u; r->m.ext[2] = 0xdead0002u; r->m.ext[3] = RETURN_W;
    r->s = (ps3tc_fifo_overlap_state){ BASE, BASE + 4u * (WORDS - 1u), 0, 0, 0, 0 };
    r->p = (ps3tc_fifo_overlap_port){ &r->m.put, &r->m.get, barrier, store, load, pause_fn, &r->m };
    r->cur = BASE; r->end = r->s.end_off; r->value = 1;
}

static int room(rig *r, unsigned words)
{
    if (r->cur + 4u * words > r->end)
        r->end = ps3tc_fifo_overlap_reserve(&r->s, &r->p, &r->cur, 4u * words);
    return r->cur + 4u * words <= r->end;
}

static void emit_packet(rig *r, unsigned n)
{
    r->m.fifo[(r->cur - BASE) / 4u] = HDR(n); r->cur += 4u;
    for (unsigned i = 0; i < n; i++) { r->m.fifo[(r->cur - BASE) / 4u] = r->value++; r->cur += 4u; }
}

static int finish(rig *r, const char *name, uint64_t seed, unsigned long emitted)
{
    r->m.put = r->cur;
    for (unsigned long k = 0; k < 20u * WORDS && r->m.get != r->m.put; k++) fetch(&r->m, 64);
    if (r->m.get != r->m.put) { fprintf(stderr, "%s: fetcher did not drain (get 0x%x put 0x%x)\n", name, r->m.get, r->m.put); return 1; }
    if (r->m.errors || r->m.fetched != emitted || r->m.next_expected != r->value) {
        fprintf(stderr, "%s seed %llu: errors %lu fetched %lu emitted %lu\n", name,
                (unsigned long long)seed, r->m.errors, r->m.fetched, emitted);
        return 1;
    }
    return 0;
}

static int run(const scenario *sc, uint64_t seed, unsigned long words_total)
{
    rig r; rig_init(&r, seed, sc->ext_below); g_m = &r.m;
    unsigned long emitted = 0, steps = 0;
    while (emitted < words_total) {
        /* A method header counts at most 0x7ff data words. */
        unsigned maxpkt = sc->maxpkt < MAX_PKT ? sc->maxpkt : MAX_PKT;
        if (maxpkt > 0x800u) maxpkt = 0x800u;
        const unsigned kind = rnd(&r.m) % 100u;
        if (kind < sc->call_pct) {                         /* CALL into the external buffer */
            if (!room(&r, 1)) return 1;
            r.m.fifo[(r.cur - BASE) / 4u] = r.m.ext_base | 2u; r.cur += 4u;
        } else if (kind < sc->call_pct + sc->jump_pct) {   /* forward JUMP over a small gap */
            const unsigned gap = 1 + rnd(&r.m) % 8u;
            if (!room(&r, 1 + gap)) return 1;
            r.m.fifo[(r.cur - BASE) / 4u] = (r.cur + 4u * (1 + gap)) | PS3TC_NV40_JUMP_FLAG;
            for (unsigned i = 1; i <= gap; i++) r.m.fifo[(r.cur - BASE) / 4u + i] = 0xbadbad00u | i;
            r.cur += 4u * (1 + gap);
        } else {
            const unsigned n = rnd(&r.m) % maxpkt;         /* header + n data words <= maxpkt */
            if (!room(&r, 1 + n)) { fprintf(stderr, "%s: too little room\n", sc->name); return 1; }
            emit_packet(&r, n);
            emitted += n;
        }
        if (rnd(&r.m) % 100u < sc->flush_pct) r.m.put = r.cur;
        if (rnd(&r.m) % 100u < sc->stall_pct) r.m.stall = 50 + rnd(&r.m) % 200u;
        if (r.m.stall) r.m.stall--; else fetch(&r.m, rnd(&r.m) % (sc->gpu_rate + 1u));
        if (++steps > 100u * words_total) { fprintf(stderr, "%s: no progress\n", sc->name); return 1; }
    }
    return finish(&r, sc->name, seed, emitted);
}

/* A packet larger than the space below the tail: emit 80 words, then reserve 80, in a 128-word ring. */
static int deterministic_large(void)
{
    if (WORDS != 128u) return 0;
    rig r; rig_init(&r, 1, 0); g_m = &r.m;
    if (!room(&r, 80)) return 1;
    emit_packet(&r, 79);
    r.m.put = r.cur;
    for (int i = 0; i < 3; i++) {
        if (!room(&r, 80)) { fprintf(stderr, "large: no room\n"); return 1; }
        emit_packet(&r, 79);
        r.m.put = r.cur;
        fetch(&r.m, 1000);
    }
    return finish(&r, "large-80", 1, 4u * 79u);
}

/* A linear old lap whose JUMP the GPU takes straight into a CALL in the NEW
 * lap, while the CPU keeps writing (128-word ring).  Before the fix the CPU
 * could fill the new lap up to the old tail, the app's flush then made PUT
 * equal the old tail, and "PUT == tail" kept the JUMP pending for ever: the
 * next reserve deadlocked. */
static int deterministic_new_lap_call(void)
{
    if (WORDS != 128u) return 0;
    rig r; rig_init(&r, 7, 0); g_m = &r.m;
    if (!room(&r, 80)) return 1;
    emit_packet(&r, 79);                                   /* a linear 80-word lap */
    r.m.put = r.cur;
    fetch(&r.m, 1000);                                     /* the GPU runs it and parks before the JUMP */
    if (!room(&r, 48)) { fprintf(stderr, "new-lap-call: no room for 48\n"); return 1; }
    r.m.fifo[(r.cur - BASE) / 4u] = r.m.ext_base | 2u; r.cur += 4u;   /* CALL */
    emit_packet(&r, 46);
    r.m.put = r.cur;
    fetch(&r.m, 2);                                        /* take the old JUMP and the CALL */
    for (int i = 0; i < 6; i++) {                          /* keep writing while GET is outside */
        if (!room(&r, 32)) { fprintf(stderr, "new-lap-call: no room for 32\n"); return 1; }
        emit_packet(&r, 31);
        r.m.put = r.cur;
        if (i == 2) fetch(&r.m, 1000);                     /* finish the CALL and RETURN */
    }
    if (!room(&r, 1)) return 1;                            /* the reserve that used to deadlock */
    return finish(&r, "new-lap-call", 7, 79u + 46u + 6u * 31u);
}

/* Requests at the top of the accepted range: capacity - 32 (fits with the
 * guard), capacity - 31 and capacity (the guard does not fit: the wrap must
 * drain and hand over the whole ring).  capacity = WORDS - 1 (the last word is
 * the reserved JUMP).  Before each such reserve, current is left past the
 * middle of the ring (~70% of capacity) so the request does not fit the space
 * below the tail and must force a wrap; after the reserve we assert the wrap
 * really happened (current moved back to begin) - otherwise the case is just
 * a linear append and says nothing about the wrap's whole-ring capacity check.
 * Header counts stay within 0x7ff. */
static int deterministic_capacity(void)
{
    const unsigned cap = WORDS - 1u;
    const unsigned sizes[3] = { cap - GUARD_W, cap - GUARD_W + 1u, cap };
    const unsigned prime = cap * 70u / 100u < 1u ? 1u : cap * 70u / 100u; /* ~70% of capacity, past the middle */
    for (unsigned k = 0; k < 3; k++) {
        if (sizes[k] - 1u > 0x7ffu) continue;
        rig r; rig_init(&r, 11 + k, 0);   /* &r.m reaches pause/fetch via the port's `arg`; `g_m` need not be set (and a loop-body local's address in a global is what -Wdangling-pointer flags) */
        if (prime > 0x7ffu) return 1;     /* the prime packet must fit one header */
        if (!room(&r, 1u + prime)) return 1;
        emit_packet(&r, prime);
        r.m.put = r.cur;
        const uint32_t before = r.cur;
        if (!room(&r, sizes[k])) { fprintf(stderr, "capacity: no room for %u words\n", sizes[k]); return 1; }
        if (!(r.cur < before)) { fprintf(stderr, "capacity: %u-word request did not wrap (cur 0x%x)\n", sizes[k], (unsigned)r.cur); return 1; }
        emit_packet(&r, sizes[k] - 1u);
        r.m.put = r.cur;
        fetch(&r.m, 100000);
        if (!room(&r, 8)) return 1;
        emit_packet(&r, 7);
        if (finish(&r, "capacity", 11 + k, (unsigned long)prime + (sizes[k] - 1u) + 7u)) {
            fprintf(stderr, "capacity: %u-word request failed\n", sizes[k]);
            return 1;
        }
    }
    return 0;
}

int main(void)
{
    static const scenario sc[] = {
        { "flush-often",   50, 24, 40, 0, 0, 0, 0 },
        { "flush-rare",     3, 24, 40, 0, 0, 0, 0 },
        { "never-flush",    0, 24, 40, 0, 0, 0, 0 },
        { "slow-gpu",      20, 24,  2, 0, 0, 0, 0 },
        { "stalling-gpu",  20, 24, 40, 5, 0, 0, 0 },
        { "max-packets",   10, MAX_PKT, 40, 2, 0, 0, 0 },
        { "tiny-packets",  30,  2, 40, 2, 0, 0, 0 },
        { "calls-above",   20, 24, 40, 3, 3, 0, 0 },
        { "calls-below",   20, 24, 40, 3, 3, 0, 1 },
        { "calls-stall",    5, 24,  8, 10, 6, 0, 0 },
        { "jumps",         20, 24, 40, 2, 0, 5, 0 },
        { "mixed",         15, 64, 20, 4, 2, 3, 1 },
    };
    unsigned fails = 0;
    for (unsigned i = 0; i < sizeof sc / sizeof sc[0]; i++) {
        unsigned bad = 0;
        for (uint64_t seed = 1; seed <= 200; seed++)
            bad += run(&sc[i], seed * 0x9e3779b97f4a7c15ull, 20u * WORDS) != 0;
        printf("fifo-overlap: %-13s %s (%u/200 seeds failed)\n", sc[i].name, bad ? "FAIL" : "ok  ", bad);
        fails += bad != 0;
    }
    if (deterministic_large()) { printf("fifo-overlap: large-80      FAIL\n"); fails++; }
    else if (WORDS == 128u) printf("fifo-overlap: large-80      ok\n");
    if (deterministic_capacity()) { printf("fifo-overlap: capacity      FAIL\n"); fails++; }
    else printf("fifo-overlap: capacity      ok\n");
    if (deterministic_new_lap_call()) { printf("fifo-overlap: new-lap-call  FAIL\n"); fails++; }
    else if (WORDS == 128u) printf("fifo-overlap: new-lap-call  ok\n");
    printf("fifo-overlap: %s (%u-word ring)\n", fails ? "FAIL" : "PASS", (unsigned)WORDS);
    return fails ? 1 : 0;
}
