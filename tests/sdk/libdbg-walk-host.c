/*
 * Host checks for sdk/libdbg/src/dbg_core.h: the validation and walk core of
 * libdbg.a, compiled here as it is in the library, walking synthetic chains
 * in memory.  Built twice by libdbg-walk-test.sh: DBG_ENTRY_T = uint32_t
 * (the ILP32 entry: low 32 bits of the saved value) and uint64_t (LP64).
 *
 * Every load of the walk goes through a recording loader (DBG_LOAD64), so a
 * check can prove an address range was never read.  Output checks compare
 * the whole buffer (expected entries, every word after them, and guard words
 * on both sides); the count word and the option word have guards too.
 * Each check prints PASS/FAIL; the exit status is the failure count (max 1).
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* the recording loader: counts reads inside [forbid_lo, forbid_hi) */
static uintptr_t forbid_lo, forbid_hi;
static unsigned forbidden_reads;
static uint64_t test_load64(uintptr_t address)
{
    if (address + 8 > forbid_lo && address < forbid_hi) ++forbidden_reads;
    uint64_t v;
    memcpy(&v, (const void *)address, sizeof v);
    return v;
}
#define DBG_LOAD64(address) test_load64(address)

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

/* output buffer with 16 guard words on each side */
#define CAP 1200u
#define GUARD 16u
#define SENT ((DBG_ENTRY_T)0xa5a5a5a5u)
static DBG_ENTRY_T big[GUARD + CAP + GUARD];
static DBG_ENTRY_T *const out = big + GUARD;
static void clear(void) { for (unsigned i = 0; i < GUARD + CAP + GUARD; ++i) big[i] = SENT; }

/* exactly n entries, frames first_frame.., then nothing else anywhere */
static int exact(unsigned first_frame, unsigned n)
{
    for (unsigned k = 0; k < n; ++k)
        if (out[k] != (DBG_ENTRY_T)mark(first_frame + k)) return 0;
    for (unsigned i = 0; i < GUARD; ++i)
        if (big[i] != SENT) return 0;
    for (unsigned k = n; k < CAP + GUARD; ++k)
        if (out[k] != SENT) return 0;
    return 1;
}
static int untouched(void) { return exact(0, 0); }

/* count word with a guard on each side */
static uint32_t cbox[3];
static void cclear(void) { cbox[0] = cbox[1] = cbox[2] = 0xa5a5a5a5u; }
static int cguards(void) { return cbox[0] == 0xa5a5a5a5u && cbox[2] == 0xa5a5a5a5u; }

int main(void)
{
    char msg[160];
    uint64_t opt;

    /* argument rules: ENULL first, then option, then the skip+number rule */
    uintptr_t f0 = chain(4);
    check(dbg_count_from(f0, NULL) == DBG_ENULL, "count NULL -> ENULL");
    check(dbg_trace_from(f0, 0, 1, NULL, NULL) == DBG_ENULL, "trace NULL buffer -> ENULL");
    check(dbg_trace_from(f0, 0, 0xffffffffu, NULL, NULL) == DBG_ENULL, "NULL buffer beats an invalid number");
    check(dbg_trace_from(f0, 0xffffffffu, 1, NULL, NULL) == DBG_ENULL, "NULL buffer beats an invalid skip");
    opt = 0; check(dbg_trace_from(f0, 0, 1, NULL, &opt) == DBG_ENULL && opt == 0, "NULL buffer beats a non-NULL option");
    clear(); opt = 0;
    check(dbg_trace_from(f0, 0, 1, out, &opt) == DBG_EINVAL && untouched() && opt == 0,
          "non-NULL option (0) -> EINVAL, nothing written, option kept");
    clear(); opt = 0x123456789abcdef0ull;
    check(dbg_trace_from(f0, 0, 1, out, &opt) == DBG_EINVAL && untouched() && opt == 0x123456789abcdef0ull,
          "non-NULL option (nonzero) -> EINVAL, nothing written, option kept");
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
        ok &= dbg_trace_from(f0, bad_pairs[i][0], bad_pairs[i][1], out, NULL) == DBG_EINVAL && untouched();
    }
    check(ok, "refused pairs (sum at or past 0xFFFFFFFF, no wrap) -> EINVAL, nothing written");

    /* valid chains: entries are F1..Fn's saved values, innermost first */
    for (unsigned n = 2; n <= 4; ++n) {
        f0 = chain(n);
        clear();
        int rc = dbg_trace_from(f0, 0, 64, out, NULL);
        snprintf(msg, sizeof msg, "chain of %u: trace = frames 1..%u, nothing else", n, n);
        check(rc == 0 && exact(1, n), msg);
        cclear();
        snprintf(msg, sizeof msg, "chain of %u: count = %u, guards intact", n, n);
        check(dbg_count_from(f0, &cbox[1]) == 0 && cbox[1] == n && cguards(), msg);
    }
    check((DBG_ENTRY_T)mark(1) == (sizeof(DBG_ENTRY_T) == 4 ? (DBG_ENTRY_T)0x0a0a0100u : (DBG_ENTRY_T)mark(1)),
          sizeof(DBG_ENTRY_T) == 4 ? "ILP32 entry keeps the low 32 bits" : "LP64 entry keeps all 64 bits");
    f0 = chain(4);
    clear(); check(dbg_trace_from(f0, 1, 2, out, NULL) == 0 && exact(2, 2), "skip 1, number 2 -> frames 2..3");
    clear(); check(dbg_trace_from(f0, 2, 64, out, NULL) == 0 && exact(3, 2), "number past the remainder truncates, rc 0");
    clear(); check(dbg_trace_from(f0, 4, 1, out, NULL) == 0 && untouched(), "skip at the end writes nothing, rc 0");
    clear(); check(dbg_trace_from(f0, 9, 1, out, NULL) == 0 && untouched(), "skip past the end writes nothing, rc 0");

    /* number = 0: one entry at skip 0, none at skip 1 and 2 */
    clear(); check(dbg_trace_from(f0, 0, 0, out, NULL) == 0 && exact(1, 1), "skip 0, number 0 writes one entry");
    clear(); check(dbg_trace_from(f0, 1, 0, out, NULL) == 0 && untouched(), "skip 1, number 0 writes nothing");
    clear(); check(dbg_trace_from(f0, 2, 0, out, NULL) == 0 && untouched(), "skip 2, number 0 writes nothing");

    /* short chains: EABORT; the count is written 0, the trace nothing */
    for (unsigned n = 0; n <= 1; ++n) {
        f0 = chain(n);
        clear();
        snprintf(msg, sizeof msg, "chain of %u: trace EABORT, nothing written", n);
        check(dbg_trace_from(f0, 0, 64, out, NULL) == DBG_EABORT && untouched(), msg);
        clear();
        snprintf(msg, sizeof msg, "chain of %u: number 0 still EABORT (short chain first)", n);
        check(dbg_trace_from(f0, 0, 0, out, NULL) == DBG_EABORT && untouched(), msg);
        cclear();
        snprintf(msg, sizeof msg, "chain of %u: count EABORT, count written 0", n);
        check(dbg_count_from(f0, &cbox[1]) == DBG_EABORT && cbox[1] == 0 && cguards(), msg);
    }

    /* the 1024-frame bound, skipped frames included */
    f0 = chain(1023);
    cclear(); check(dbg_count_from(f0, &cbox[1]) == 0 && cbox[1] == 1023, "1023 frames: count 1023");
    f0 = chain(1024);
    cclear(); check(dbg_count_from(f0, &cbox[1]) == 0 && cbox[1] == 1024, "exactly 1024 frames, terminated: count 1024");
    clear(); check(dbg_trace_from(f0, 0, 2000, out, NULL) == 0 && exact(1, 1024), "exactly 1024 frames: trace 1024 entries");
    f0 = chain(1025);
    /* frame 1025 is never read by the count or by the trace */
    forbid_lo = (uintptr_t)F(1025); forbid_hi = forbid_lo + STRIDE;
    forbidden_reads = 0;
    cclear();
    int rc = dbg_count_from(f0, &cbox[1]);
    check(rc == DBG_EABORT && cbox[1] == 0xffffffffu && cguards(), "1025 frames: count EABORT, 0xFFFFFFFF");
    check(forbidden_reads == 0, "bound: count never reads frame 1025");
    forbidden_reads = 0;
    clear();
    rc = dbg_trace_from(f0, 0, 2000, out, NULL);
    check(rc == 0 && exact(1, 1024), "1025 frames: trace stops at 1024, rc 0");
    check(forbidden_reads == 0, "bound: trace never reads frame 1025");
    forbidden_reads = 0;
    clear(); check(dbg_trace_from(f0, 1020, 10, out, NULL) == 0 && exact(1021, 4), "skip 1020 across the bound: 4 entries, rc 0");
    clear(); check(dbg_trace_from(f0, 1024, 10, out, NULL) == 0 && untouched(), "skip 1024 (at the bound): nothing, rc 0");
    check(forbidden_reads == 0, "bound with skip: frame 1025 never read");
    forbid_lo = forbid_hi = 0;

    /* cycles: the count hits the bound; the trace fills what it was asked for */
    memset(area, 0, sizeof area);
    put(F(0), F(1), mark(0)); put(F(1), F(1), mark(1));
    f0 = (uintptr_t)F(0);
    cclear(); check(dbg_count_from(f0, &cbox[1]) == DBG_EABORT && cbox[1] == 0xffffffffu && cguards(),
                    "self-cycle: count EABORT, 0xFFFFFFFF");
    clear();
    ok = dbg_trace_from(f0, 0, 64, out, NULL) == 0;
    for (unsigned k = 0; k < 64 && ok; ++k) ok = out[k] == (DBG_ENTRY_T)mark(1);
    for (unsigned k = 64; k < CAP + GUARD && ok; ++k) ok = out[k] == SENT;
    check(ok, "self-cycle: trace fills exactly 64 entries, rc 0");
    clear(); check(dbg_trace_from(f0, 2000, 1, out, NULL) == 0 && untouched(), "self-cycle: skip past the bound terminates, rc 0");

    /* readable backward and misaligned links are followed */
    memset(area, 0, sizeof area);
    put(F(0), F(1), mark(0)); put(F(1), F(0) - 2 * STRIDE, mark(1)); put(F(0) - 2 * STRIDE, 0, mark(0x0b));
    f0 = (uintptr_t)F(0);
    clear();
    ok = dbg_trace_from(f0, 0, 64, out, NULL) == 0 && out[0] == (DBG_ENTRY_T)mark(1) && out[1] == (DBG_ENTRY_T)mark(0x0b);
    for (unsigned k = 2; k < CAP + GUARD && ok; ++k) ok = out[k] == SENT;
    check(ok, "backward link followed");
    memset(area, 0, sizeof area);
    put(F(0), F(1), mark(0)); put(F(1), F(2) + 4, mark(1)); put(F(2), 0, mark(2));
    f0 = (uintptr_t)F(0);
    uint64_t misread; memcpy(&misread, F(2) + 4 + 16, 8);
    clear();
    ok = dbg_trace_from(f0, 0, 64, out, NULL) == 0 && out[0] == (DBG_ENTRY_T)mark(1) && out[1] == (DBG_ENTRY_T)misread;
    for (unsigned k = 2; k < CAP + GUARD && ok; ++k) ok = out[k] == SENT;
    check(ok, "misaligned link followed with a byte-copy load");

    printf("libdbg core (%u-byte entries): %d failure(s)\n", (unsigned)sizeof(DBG_ENTRY_T), failures);
    return failures ? 1 : 0;
}
