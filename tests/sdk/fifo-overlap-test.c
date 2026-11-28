/*
 * Host model of the overlapped GCM FIFO wrap (sdk/libgcm_cmd/src/ps3tc_fifo_overlap.h).
 *
 * A simulated RSX fetcher reads words only while GET != PUT and follows a JUMP
 * by moving GET to its target.  A simulated CPU emits packets of numbered
 * words (sizes 1..maxpkt), calls the overlap reserve whenever a packet would
 * pass the writable end, and flushes (PUT = current) at random or never.
 * The fetcher runs a random number of words between CPU steps and inside
 * every pause, so the GPU is sometimes far behind, sometimes caught up.
 *
 * Checked, for every run:
 *   order    the fetcher sees every emitted word exactly once, in order;
 *            nothing is overwritten before it is fetched, nothing repeated;
 *   jumps    every non-JUMP word the fetcher reads is a payload word;
 *   finish   after a final flush the fetcher drains to PUT.
 * Scenarios: random flush rates, a CPU that never flushes (the never-published
 * lap of the drain protocol's E5 defect), a fetcher that stalls for long
 * stretches, and packets near the guard size.
 *
 * Built by fifo-overlap-test.sh against the real header (must pass) and
 * against mutants (must fail): no guard, the lap test without PUT (GET <=
 * current alone), and publishing PUT while current is still at begin.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ps3tc_fifo_overlap.h"

#ifndef WORDS
#define WORDS 512u
#endif
#define BASE 0x1000u

typedef struct {
    uint32_t fifo[WORDS];
    volatile uint32_t put, get;
    uint32_t next_expected;   /* next payload value the fetcher must see */
    unsigned long fetched, errors;
    uint64_t rng;
    unsigned stall;           /* fetcher stalls this many steps */
} model;

static uint32_t rnd(model *m) { m->rng = m->rng * 6364136223846793005ull + 1442695040888963407ull; return (uint32_t)(m->rng >> 33); }
static uint32_t idx(uint32_t off) { return (off - BASE) / 4u; }

/* Fetch up to n words (fewer if GET reaches PUT). */
static void fetch(model *m, unsigned n)
{
    while (n-- && m->get != m->put) {
        uint32_t w = m->fifo[idx(m->get)];
        if (w & PS3TC_NV40_JUMP_FLAG) {
            m->get = w & ~PS3TC_NV40_JUMP_FLAG;
            continue;
        }
        if (w != m->next_expected) {
            if (m->errors < 5)
                fprintf(stderr, "  fetched 0x%x at 0x%x, expected 0x%x\n", w, m->get, m->next_expected);
            m->errors++;
            m->next_expected = w + 1;   /* resync to count further errors */
        } else {
            m->next_expected++;
        }
        m->fetched++;
        m->get += 4u;
    }
}

static void store(void *arg, uint32_t off, uint32_t word) { ((model *)arg)->fifo[idx(off)] = word; }
static void barrier(void *arg) { (void)arg; }
static void pause_fn(void *arg, uint32_t spins)
{
    model *m = (model *)arg;
    /* A reserve that can never get room (a deadlock) ends the run as a failure. */
    if (spins > 200000u) {
        fprintf(stderr, "  reserve deadlocked: get 0x%x put 0x%x\n", m->get, m->put);
        exit(1);
    }
    if (m->stall) { m->stall--; return; }
    fetch(m, 1 + rnd(m) % 16u);
}

typedef struct { const char *name; unsigned flush_pct; unsigned maxpkt; unsigned gpu_rate; unsigned stall_pct; } scenario;

static int run(const scenario *sc, uint64_t seed, unsigned long words_total)
{
    model m; memset(&m, 0, sizeof m);
    m.rng = seed; m.put = m.get = BASE; m.next_expected = 1;
    ps3tc_fifo_overlap_state s = { BASE, BASE + 4u * (WORDS - 1u), 0, 0, 0 };
    const ps3tc_fifo_overlap_port p = { &m.put, &m.get, barrier, store, pause_fn, &m };
    uint32_t cur = BASE, end = s.end_off, value = 1;
    unsigned long emitted = 0, guard = 0;

    while (emitted < words_total) {
        /* A packet larger than the ring can never fit; the PPU callback halts on that
         * before reserving, so the model keeps packets to a quarter of the ring. */
        unsigned maxpkt = sc->maxpkt < WORDS / 4u ? sc->maxpkt : WORDS / 4u;
        unsigned n = 1 + rnd(&m) % maxpkt;
        if (cur + 4u * n > end)
            end = ps3tc_fifo_overlap_reserve(&s, &p, &cur, 4u * n);
        if (cur + 4u * n > end) { fprintf(stderr, "%s: reserve returned too little room\n", sc->name); return 1; }
        for (unsigned i = 0; i < n; i++) { m.fifo[idx(cur)] = value++; cur += 4u; }
        emitted += n;
        if (rnd(&m) % 100u < sc->flush_pct) m.put = cur;          /* cellGcmFlush */
        if (rnd(&m) % 100u < sc->stall_pct) m.stall = 50 + rnd(&m) % 200u;
        if (m.stall) m.stall--; else fetch(&m, rnd(&m) % (sc->gpu_rate + 1u));
        if (++guard > 50u * words_total) { fprintf(stderr, "%s: no progress\n", sc->name); return 1; }
    }
    m.put = cur;                                                  /* final flush */
    for (unsigned long k = 0; k < 10u * WORDS && m.get != m.put; k++) fetch(&m, 64);
    if (m.get != m.put) { fprintf(stderr, "%s: fetcher did not drain (get 0x%x put 0x%x)\n", sc->name, m.get, m.put); return 1; }
    if (m.errors || m.fetched != emitted || m.next_expected != value) {
        fprintf(stderr, "%s seed %llu: errors %lu fetched %lu emitted %lu next %u want %u\n", sc->name,
                (unsigned long long)seed, m.errors, m.fetched, emitted, m.next_expected, value);
        return 1;
    }
    return 0;
}

int main(void)
{
    static const scenario sc[] = {
        { "flush-often",   50, 24, 40, 0 },
        { "flush-rare",     3, 24, 40, 0 },
        { "never-flush",    0, 24, 40, 0 },   /* only the reserve publishes: E5 shape */
        { "slow-gpu",      20, 24,  2, 0 },
        { "stalling-gpu",  20, 24, 40, 5 },
        { "big-packets",   10, 200, 40, 2 },
        { "tiny-packets",  30,  1, 40, 2 },
    };
    unsigned fails = 0;
    for (unsigned i = 0; i < sizeof sc / sizeof sc[0]; i++) {
        unsigned bad = 0;
        for (uint64_t seed = 1; seed <= 200; seed++)
            bad += run(&sc[i], seed * 0x9e3779b97f4a7c15ull, 20u * WORDS) != 0;
        printf("fifo-overlap: %-13s %s (%u/200 seeds failed)\n", sc[i].name, bad ? "FAIL" : "ok  ", bad);
        fails += bad != 0;
    }
    printf("fifo-overlap: %s\n", fails ? "FAIL" : "PASS");
    return fails ? 1 : 0;
}
