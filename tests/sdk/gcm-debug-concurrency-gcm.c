/*
 * gcm-debug-concurrency-gcm.c - the GCM side of the concurrency test
 * (built with the SDK headers): callbacks, one round of packets on a
 * thread-private context, and the summary.  The threads live in
 * gcm-debug-concurrency-host.c, which is built without the SDK headers
 * so it uses the host's pthreads.
 */
#include <stdio.h>
#include <string.h>
#include <cell/gcm.h>
#include "../../sdk/libgcm_cmd/src/debug/gcm_debug_internal.h"

#define M(m, n) (((uint32_t)(n) << 18) | (uint32_t)(m))

static unsigned bad_reports;   /* diagnostics on a valid packet */
static unsigned reports;       /* all diagnostics */
static unsigned fin_calls;     /* finish callbacks */

static void on_check(uint32_t *cmd)
{
    __atomic_add_fetch(&reports, 1u, __ATOMIC_RELAXED);
    /* Invalid packets in this test always carry BEGIN_END 0xbad. */
    if (!cmd || cmd[1] != 0xbadu) __atomic_add_fetch(&bad_reports, 1u, __ATOMIC_RELAXED);
}

static void on_finish(CellGcmContextData *c)
{
    __atomic_add_fetch(&fin_calls, 1u, __ATOMIC_RELAXED);
    cellGcmDebugFinish(c);   /* re-entry on this thread: must return at once */
}

void cc_install(void)
{
    gCellGcmDebugCheckCallback = on_check;   /* before any thread starts (policy A) */
    gCellGcmDebugCallback = on_finish;
    cellGcmDebugCheckEnable(1);
}

void cc_toggle(unsigned on) { cellGcmDebugCheckEnable(on); }

void cc_rounds(int rounds)
{
    static __thread uint32_t ring[64];
    CellGcmContextData ctx;
    memset(&ctx, 0, sizeof ctx);
    for (int r = 0; r < rounds; ++r) {
        ctx.begin = ring;
        ctx.end = ring + 64;
        ring[0] = M(NV40TCL_BEGIN_END, 1); ring[1] = 5u;      /* valid */
        ring[2] = M(NV40TCL_BEGIN_END, 1); ring[3] = 0xbadu;  /* invalid */
        ctx.current = ring + 4;
        ps3tc_gcm_debug_check_span(ring, 4);
        cellGcmDebugFinish(&ctx);
    }
}

int cc_summary(int rounds_total)
{
    ps3tc_gcm_debug_stats st;
    ps3tc_gcm_debug_get_stats(&st);
    const unsigned rep = __atomic_load_n(&reports, __ATOMIC_RELAXED);
    const unsigned bad = __atomic_load_n(&bad_reports, __ATOMIC_RELAXED);
    const unsigned fin = __atomic_load_n(&fin_calls, __ATOMIC_RELAXED);
    printf("gcm-debug-concurrency: %u diagnostics (%u on valid packets), %u finish callbacks, %u packets checked\n",
           rep, bad, fin, st.packets);
    int ok = 1;
    if (bad) { printf("FAIL a valid packet was reported\n"); ok = 0; }
    if (fin != (unsigned)rounds_total) {
        printf("FAIL finish callbacks %u, expected %d (one per finish, re-entry blocked)\n", fin, rounds_total);
        ok = 0;
    }
    if (rep == 0u || st.packets == 0u) { printf("FAIL nothing was checked\n"); ok = 0; }
    if (rep != st.failures) { printf("FAIL callback count %u != checker failures %u\n", rep, st.failures); ok = 0; }
    printf("gcm-debug-concurrency: %s\n", ok ? "PASS" : "FAIL");
    return ok;
}
