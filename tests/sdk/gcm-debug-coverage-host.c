/*
 * gcm-debug-coverage-host.c - every header command writer, built with
 * CELL_GCM_DEBUG, runs once on a scratch ring; the debug hooks it calls are
 * recorded (this file defines the two hook entry points instead of linking
 * the checker).  For each writer:
 *   - every recorded span lies inside the words the writer wrote;
 *   - every written word is covered by exactly one span, except zero
 *     padding words (alignment padding is not a packet);
 *   - nothing is written past the final current.
 * The calls come from gcm-debug-coverage-gen.py (gcm-debug-coverage-calls.inc).
 */
#include <stdio.h>
#include <string.h>
#include <cell/gcm.h>

#define RING_WORDS 65536u
#define SENTINEL   0xcdcdcdcdu
#define MAX_SPANS  8192

static uint32_t ring[RING_WORDS] __attribute__((aligned(128)));
static CellGcmContextData ctx;
static float g_scratch[4096] __attribute__((aligned(128)));
static void *g_ptr;
static CellGcmTexture g_tex;
static uint64_t g_blob[1024] __attribute__((aligned(128)));
static CellCgbVertexProgramConfiguration g_vpconf;
static CellCgbFragmentProgramConfiguration g_fpconf;
gcmContextData *gGcmContext;   /* gCellGcmCurrentContext: the scratch context */

static struct { const uint32_t *start; uint32_t n; int header; } spans[MAX_SPANS];
static unsigned nspans, writers_run, writers_failed, padding_words, total_words, total_spans;
static unsigned char cover[RING_WORDS];

void ps3tc_gcm_debug_check_span(const uint32_t *start, uint32_t nwords)
{
    if (nspans < MAX_SPANS) { spans[nspans].start = start; spans[nspans].n = nwords; spans[nspans].header = 0; }
    ++nspans;
}

void ps3tc_gcm_debug_check_header(const uint32_t *start, uint32_t nwords)
{
    if (nspans < MAX_SPANS) { spans[nspans].start = start; spans[nspans].n = nwords; spans[nspans].header = 1; }
    ++nspans;
}

static void ring_reset(void)
{
    for (unsigned i = 0; i < RING_WORDS; ++i) ring[i] = SENTINEL;
    memset(&ctx, 0, sizeof ctx);
    ctx.begin = ctx.current = ring;
    ctx.end = ring + RING_WORDS;
    nspans = 0;
    g_ptr = 0;
    memset(&g_tex, 0, sizeof g_tex);
    g_tex.width = g_tex.height = g_tex.depth = 4; g_tex.mipmap = 1; g_tex.dimension = 2;
    gGcmContext = (gcmContextData *)&ctx;
    memset(&g_vpconf, 0, sizeof g_vpconf);
    g_vpconf.instructionCount = 3; g_vpconf.attributeInputMask = 0x0101; g_vpconf.registerCount = 8;
    memset(&g_fpconf, 0, sizeof g_fpconf);
    g_fpconf.texCoordsInputMask = 0x0003; g_fpconf.texCoords2D = 0x0003; g_fpconf.registerCount = 2;
}

static void ring_judge(const char *name)
{
    const uint32_t *cur = (const uint32_t *)ctx.current;
    const unsigned written = (unsigned)(cur - ring);
    int bad = 0;
    ++writers_run;
    memset(cover, 0, written ? written : 1);
    if (nspans > MAX_SPANS) { printf("FAIL %s: %u spans (more than %d)\n", name, nspans, MAX_SPANS); bad = 1; }
    for (unsigned k = 0; k < nspans && k < MAX_SPANS; ++k) {
        const uint32_t *s = spans[k].start;
        const uint32_t n = spans[k].n;
        if (s < ring || s > cur || n > (uint32_t)(cur - s)) {
            printf("FAIL %s: span %u [%ld, +%u) outside the %u written words\n", name, k, (long)(s - ring), n, written);
            bad = 1;
            continue;
        }
        for (uint32_t i = 0; i < n; ++i) cover[(s - ring) + i]++;
    }
    for (unsigned i = 0; i < written && !bad; ++i) {
        if (cover[i] == 1) continue;
        /* Only the aligned pointer writers pad (1..3 zero NOP words before
         * the header); anywhere else an uncovered word is a missed hook. */
        if (cover[i] == 0 && ring[i] == 0u && strstr(name, "aligned_pointer")) { ++padding_words; continue; }
        printf("FAIL %s: word %u covered %u times (value 0x%08x)\n", name, i, cover[i], ring[i]);
        bad = 1;
    }
    for (unsigned i = written; i < written + 64u && i < RING_WORDS; ++i)
        if (ring[i] != SENTINEL) { printf("FAIL %s: word %u written past current\n", name, i); bad = 1; break; }
    total_words += written;
    total_spans += nspans;
    if (bad) ++writers_failed;
}

#include "gcm-debug-coverage-calls.inc"

int main(void)
{
    run_all();
    printf("gcm-debug-coverage: %u writers, %u words, %u spans, %u padding words, %u failed\n",
           writers_run, total_words, total_spans, padding_words, writers_failed);
    printf("skipped (Cg program arguments, covered separately):");
    for (unsigned i = 0; skipped[i]; ++i) printf(" %s", skipped[i]);
    printf("\n");
    printf("library forwarders (hooked in the library emitter):");
    for (unsigned i = 0; forwarders[i]; ++i) printf(" %s", forwarders[i]);
    printf("\n");
    if (writers_run != N_WRITERS) { printf("FAIL ran %u of %d writers\n", writers_run, N_WRITERS); return 1; }
    if (writers_failed) { printf("gcm-debug-coverage: FAIL\n"); return 1; }
    printf("gcm-debug-coverage: PASS\n");
    return 0;
}
