/*
 * Host checks for sdk/libdbg/src/dbg_core.h: the validation and walk core of
 * libdbg.a, compiled here as it is in the library, walking synthetic chains
 * in memory.  Built twice by libdbg-walk-test.sh: DBG_ENTRY_T = uint32_t
 * (the ILP32 entry: low 32 bits of the saved value) and uint64_t (LP64).
 * Each check prints PASS/FAIL; the exit status is the failure count (max 1).
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "dbg_core.h"

#define STRIDE 32u                     /* bytes between synthetic frames */
#define NFRAMES 1100u
static uint8_t area[(NFRAMES + 8) * STRIDE] __attribute__((aligned(16)));
static uint8_t *F(unsigned i) { return area + STRIDE * (i + 4); }   /* F(0) = F0 */

/* saved return address of frame i: high bits set so ILP32 truncation shows */
static uint64_t mark(unsigned i) { return 0x1234567800000000ull | (0x0a0a0000u + 0x100u * i); }

static void put(uint8_t *f, const uint8_t *back, uint64_t lr)
{
    uint64_t b = (uint64_t)(uintptr_t)back;
    memcpy(f, &b, 8);
    memcpy(f + 16, &lr, 8);
}

/* a terminated chain F0 -> F1 -> ... -> Fn -> 0 */
static uintptr_t chain(unsigned n)
{
    memset(area, 0, sizeof area);
    for (unsigned i = 0; i <= n; ++i)
        put(F(i), i < n ? F(i + 1) : 0, mark(i));
    return (uintptr_t)F(0);
}

static int failures;
static void check(int ok, const char *what)
{
    printf("  %s %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) ++failures;
}

#define SENT ((DBG_ENTRY_T)0xa5a5a5a5u)
static DBG_ENTRY_T out[1200];
static void clear(void) { for (unsigned i = 0; i < 1200; ++i) out[i] = SENT; }
static unsigned written(void) { unsigned n = 0; while (n < 1200 && out[n] != SENT) ++n; return n; }
static int entries_are(unsigned first_frame, unsigned n)
{
    for (unsigned k = 0; k < n; ++k)
        if (out[k] != (DBG_ENTRY_T)mark(first_frame + k)) return 0;
    return written() == n;
}

int main(void)
{
    uint32_t c;
    uint64_t opt = 0;
    char msg[160];

    /* argument rules: ENULL first, then option, then the skip+number rule */
    uintptr_t f0 = chain(4);
    check(dbg_count_from(f0, NULL) == DBG_ENULL, "count NULL -> ENULL");
    clear();
    check(dbg_trace_from(f0, 0, 1, NULL, NULL) == DBG_ENULL, "trace NULL buffer -> ENULL");
    check(dbg_trace_from(f0, 0, 0xffffffffu, NULL, NULL) == DBG_ENULL, "NULL buffer beats an invalid number");
    check(dbg_trace_from(f0, 0xffffffffu, 1, NULL, NULL) == DBG_ENULL, "NULL buffer beats an invalid skip");
    check(dbg_trace_from(f0, 0, 1, NULL, &opt) == DBG_ENULL, "NULL buffer beats a non-NULL option");
    check(dbg_trace_from(f0, 0, 1, out, &opt) == DBG_EINVAL && written() == 0, "non-NULL option (0) -> EINVAL, nothing written");
    opt = 0x123456789abcdef0ull;
    check(dbg_trace_from(f0, 0, 1, out, &opt) == DBG_EINVAL && written() == 0, "non-NULL option (nonzero) -> EINVAL");
    static const uint32_t ok_pairs[][2] = { {0, 0xfffffffeu}, {0x80000000u, 1}, {0x7ffffffeu, 1}, {0x7fffffffu, 1},
                                            {0, 0x7ffffffeu}, {0, 0x80000000u}, {0x7fffffffu, 0x7fffffffu} };
    static const uint32_t bad_pairs[][2] = { {0, 0xffffffffu}, {0xffffffffu, 0}, {0xffffffffu, 1}, {0xfffffffeu, 1},
                                             {1, 0xfffffffeu}, {1, 0xffffffffu}, {2, 0xfffffffeu},
                                             {0x80000000u, 0x80000000u}, {0x7fffffffu, 0x80000001u},
                                             {0x7fffffffu, 0x80000000u} };
    int ok = 1;
    for (unsigned i = 0; i < sizeof ok_pairs / sizeof ok_pairs[0]; ++i) {
        clear();
        ok &= dbg_trace_from(f0, ok_pairs[i][0], ok_pairs[i][1], out, NULL) == 0;
    }
    check(ok, "accepted skip/number pairs (sum below 0xFFFFFFFF) -> rc 0");
    ok = 1;
    for (unsigned i = 0; i < sizeof bad_pairs / sizeof bad_pairs[0]; ++i) {
        clear();
        ok &= dbg_trace_from(f0, bad_pairs[i][0], bad_pairs[i][1], out, NULL) == DBG_EINVAL && written() == 0;
    }
    check(ok, "refused pairs (sum at or past 0xFFFFFFFF, no wrap) -> EINVAL, nothing written");

    /* valid chains: entries are F1..Fn's saved values, innermost first */
    for (unsigned n = 2; n <= 4; ++n) {
        f0 = chain(n);
        clear();
        int rc = dbg_trace_from(f0, 0, 64, out, NULL);
        snprintf(msg, sizeof msg, "chain of %u: trace = frames 1..%u", n, n);
        check(rc == 0 && entries_are(1, n), msg);
        c = 0xa5a5a5a5u;
        snprintf(msg, sizeof msg, "chain of %u: count = %u", n, n);
        check(dbg_count_from(f0, &c) == 0 && c == n, msg);
    }
    check((DBG_ENTRY_T)mark(1) == (sizeof(DBG_ENTRY_T) == 4 ? (DBG_ENTRY_T)0x0a0a0100u : (DBG_ENTRY_T)mark(1)),
          sizeof(DBG_ENTRY_T) == 4 ? "ILP32 entry keeps the low 32 bits" : "LP64 entry keeps all 64 bits");
    f0 = chain(4);
    clear();
    check(dbg_trace_from(f0, 1, 2, out, NULL) == 0 && entries_are(2, 2), "skip 1, number 2 -> frames 2..3");
    clear();
    check(dbg_trace_from(f0, 2, 64, out, NULL) == 0 && entries_are(3, 2), "number past the remainder truncates, rc 0");
    clear();
    check(dbg_trace_from(f0, 4, 1, out, NULL) == 0 && written() == 0, "skip at the end writes nothing, rc 0");
    clear();
    check(dbg_trace_from(f0, 9, 1, out, NULL) == 0 && written() == 0, "skip past the end writes nothing, rc 0");

    /* number = 0: one entry at skip 0, none at skip 1 and 2 */
    clear();
    check(dbg_trace_from(f0, 0, 0, out, NULL) == 0 && entries_are(1, 1), "skip 0, number 0 writes one entry");
    clear();
    check(dbg_trace_from(f0, 1, 0, out, NULL) == 0 && written() == 0, "skip 1, number 0 writes nothing");
    clear();
    check(dbg_trace_from(f0, 2, 0, out, NULL) == 0 && written() == 0, "skip 2, number 0 writes nothing");

    /* short chains: EABORT; the count is written 0, the trace nothing */
    for (unsigned n = 0; n <= 1; ++n) {
        f0 = chain(n);
        clear();
        snprintf(msg, sizeof msg, "chain of %u: trace EABORT, nothing written", n);
        check(dbg_trace_from(f0, 0, 64, out, NULL) == DBG_EABORT && written() == 0, msg);
        clear();
        snprintf(msg, sizeof msg, "chain of %u: number 0 still EABORT (short chain first)", n);
        check(dbg_trace_from(f0, 0, 0, out, NULL) == DBG_EABORT && written() == 0, msg);
        c = 0xa5a5a5a5u;
        snprintf(msg, sizeof msg, "chain of %u: count EABORT, count written 0", n);
        check(dbg_count_from(f0, &c) == DBG_EABORT && c == 0, msg);
    }

    /* the 1024-frame bound, skipped frames included */
    f0 = chain(1023);
    c = 0; check(dbg_count_from(f0, &c) == 0 && c == 1023, "1023 frames: count 1023");
    f0 = chain(1024);
    c = 0; check(dbg_count_from(f0, &c) == 0 && c == 1024, "exactly 1024 frames, terminated: count 1024");
    clear(); check(dbg_trace_from(f0, 0, 2000, out, NULL) == 0 && entries_are(1, 1024), "exactly 1024 frames: trace 1024 entries");
    f0 = chain(1025);
    c = 0; check(dbg_count_from(f0, &c) == DBG_EABORT && c == 0xffffffffu, "1025 frames: count EABORT, 0xFFFFFFFF");
    clear(); check(dbg_trace_from(f0, 0, 2000, out, NULL) == 0 && entries_are(1, 1024), "1025 frames: trace stops at 1024, rc 0");
    clear(); check(dbg_trace_from(f0, 1020, 10, out, NULL) == 0 && entries_are(1021, 4), "skip 1020 across the bound: 4 entries, rc 0");
    clear(); check(dbg_trace_from(f0, 1024, 10, out, NULL) == 0 && written() == 0, "skip 1024 (at the bound): nothing, rc 0");
    /* frame 1025 is never read: poison its LR slot and point its back chain at nonsense */
    put(F(1025), (const uint8_t *)(uintptr_t)8, 0xdeadull);
    c = 0; check(dbg_count_from(f0, &c) == DBG_EABORT && c == 0xffffffffu, "bound: frame 1025 is not dereferenced");

    /* cycles: the count hits the bound; the trace fills what it was asked for */
    memset(area, 0, sizeof area);
    put(F(0), F(1), mark(0)); put(F(1), F(1), mark(1));
    f0 = (uintptr_t)F(0);
    c = 0; check(dbg_count_from(f0, &c) == DBG_EABORT && c == 0xffffffffu, "self-cycle: count EABORT, 0xFFFFFFFF");
    clear();
    ok = dbg_trace_from(f0, 0, 64, out, NULL) == 0 && written() == 64;
    for (unsigned k = 0; k < 64 && ok; ++k) ok = out[k] == (DBG_ENTRY_T)mark(1);
    check(ok, "self-cycle: trace fills 64 entries, rc 0");
    clear(); check(dbg_trace_from(f0, 2000, 1, out, NULL) == 0 && written() == 0, "self-cycle: skip past the bound terminates, rc 0");

    /* readable backward and misaligned links are followed */
    memset(area, 0, sizeof area);
    put(F(0), F(1), mark(0)); put(F(1), F(0) - 2 * STRIDE, mark(1)); put(F(0) - 2 * STRIDE, 0, mark(0x0b));
    f0 = (uintptr_t)F(0);
    clear();
    check(dbg_trace_from(f0, 0, 64, out, NULL) == 0 && written() == 2 && out[0] == (DBG_ENTRY_T)mark(1)
          && out[1] == (DBG_ENTRY_T)mark(0x0b), "backward link followed");
    memset(area, 0, sizeof area);
    put(F(0), F(1), mark(0)); put(F(1), F(2) + 4, mark(1)); put(F(2), 0, mark(2));
    f0 = (uintptr_t)F(0);
    uint64_t misread; memcpy(&misread, F(2) + 4 + 16, 8);
    clear();
    check(dbg_trace_from(f0, 0, 64, out, NULL) == 0 && written() == 2 && out[1] == (DBG_ENTRY_T)misread,
          "misaligned link followed with a byte-copy load");

    printf("libdbg core (%u-byte entries): %d failure(s)\n", (unsigned)sizeof(DBG_ENTRY_T), failures);
    return failures ? 1 : 0;
}
