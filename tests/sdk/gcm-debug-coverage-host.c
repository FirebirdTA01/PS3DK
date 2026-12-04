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

#ifdef GCM_DEBUG_REAL
/* Zero-diagnostics mode: the real checker (gcm_debug.c) is linked; each
 * writer with valid arguments must cause no diagnostic. */
#include "../../sdk/libgcm_cmd/src/debug/gcm_debug_internal.h"
static unsigned diag, total_diag;
static uint32_t diag_word;
static void on_diag(uint32_t *cmd) { if (!diag) diag_word = cmd ? cmd[0] : 0u; ++diag; }
#else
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
#endif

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
#ifdef GCM_DEBUG_REAL
    total_words += written;
    total_diag += diag;
    if (diag) {
        printf("FAIL %s: %u diagnostic(s), first packet header 0x%08x\n", name, diag, diag_word);
        ++writers_failed;
    }
    diag = 0;
    (void)bad;
    return;
#endif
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

/* The seven writers that take Cg programs, on crafted program blobs. */
#define N_CG 7
static uint32_t vp_blob[160] __attribute__((aligned(16)));
static uint32_t fp_blob[128] __attribute__((aligned(16)));

static void cg_writers(void)
{
    /* Vertex program: header, 2 parameters at +64, program header at +192,
     * 3 instructions at +256, default values at +320. */
    memset(vp_blob, 0, sizeof vp_blob);
    CgBinaryProgram *vp = (CgBinaryProgram *)vp_blob;
    vp->profile = (CGprofile)7003;
    vp->parameterCount = 2;
    vp->parameterArray = 64;
    vp->program = 192;
    vp->ucode = 256;
    vp->ucodeSize = 48;
    CgBinaryParameter *vpp = (CgBinaryParameter *)((uint8_t *)vp_blob + 64);
    vpp[0].type = CG_FLOAT4; vpp[0].var = CG_UNIFORM; vpp[0].resIndex = 3; vpp[0].defaultValue = 320;
    vpp[1].type = CG_FLOAT4; vpp[1].var = CG_CONSTANT; vpp[1].resIndex = 4; vpp[1].defaultValue = 336;
    vpp[1].paramno = (int32_t)0xFFFFFFFEu;     /* internal constant */
    CgBinaryVertexProgram *vh = (CgBinaryVertexProgram *)((uint8_t *)vp_blob + 192);
    vh->instructionCount = 3; vh->registerCount = 8; vh->attributeInputMask = 1;
    for (unsigned i = 0; i < 12; ++i) vp_blob[64 + i] = 0x40000000u + i;   /* ucode */
    for (unsigned i = 0; i < 8; ++i) vp_blob[80 + i] = 0x3f800000u;       /* defaults */

    /* Fragment program: header, 1 parameter at +64, program header at +128,
     * embedded-constant table at +192 (2 entries). */
    memset(fp_blob, 0, sizeof fp_blob);
    CgBinaryProgram *fp = (CgBinaryProgram *)fp_blob;
    fp->profile = (CGprofile)7004;
    fp->parameterCount = 1;
    fp->parameterArray = 64;
    fp->program = 128;
    fp->ucode = 256;
    fp->ucodeSize = 16;
    CgBinaryParameter *fpp = (CgBinaryParameter *)((uint8_t *)fp_blob + 64);
    fpp[0].type = CG_FLOAT4; fpp[0].var = CG_UNIFORM; fpp[0].embeddedConst = 192;
    CgBinaryFragmentProgram *fh = (CgBinaryFragmentProgram *)((uint8_t *)fp_blob + 128);
    fh->texCoordsInputMask = 0x0003; fh->texCoords2D = 0x0003; fh->registerCount = 2;
    fp_blob[48] = 2; fp_blob[49] = 16; fp_blob[50] = 48;   /* count, offsets */

    ring_reset(); cellGcmSetVertexProgram(&ctx, (CGprogram)vp, &vp_blob[64]); ring_judge("cellGcmSetVertexProgram");
    ring_reset(); cellGcmCgUploadInternalConsts(&ctx, (CGprogram)vp); ring_judge("cellGcmCgUploadInternalConsts");
    ring_reset(); cellGcmSetVertexProgramParameter(&ctx, (CGparameter)&vpp[0], g_scratch); ring_judge("cellGcmSetVertexProgramParameter");
    ring_reset(); cellGcmSetFragmentProgram(&ctx, (CGprogram)fp, 0x1000u); ring_judge("cellGcmSetFragmentProgram");
    ring_reset(); cellGcmSetFragmentProgramParameter(&ctx, (CGprogram)fp, (CGparameter)&fpp[0], g_scratch, 0x2000u);
    ring_judge("cellGcmSetFragmentProgramParameter");
    ring_reset(); cellGcmSetFragmentProgramControl(&ctx, (CGprogram)fp, 1, 0, 0); ring_judge("cellGcmSetFragmentProgramControl");
    ring_reset(); cellGcmSetFragmentProgramControlUnsafe(&ctx, (CGprogram)fp, 1, 0, 0); ring_judge("cellGcmSetFragmentProgramControlUnsafe");
}

int main(void)
{
#ifdef GCM_DEBUG_REAL
    gCellGcmDebugCheckCallback = on_diag;
    cellGcmDebugCheckEnable(1);
    run_all();
    cg_writers();
    ps3tc_gcm_debug_stats st;
    ps3tc_gcm_debug_get_stats(&st);
    printf("gcm-debug-zero: %u writers, %u words, %u packets checked (%u unsupported), %u malformed, %u diagnostics, %u writers failed\n",
           writers_run, total_words, st.packets, st.unsupported, st.malformed, total_diag, writers_failed);
    if (writers_run != N_WRITERS + N_CG || st.packets == 0u) { printf("gcm-debug-zero: FAIL (nothing checked)\n"); return 1; }
    if (writers_failed) { printf("gcm-debug-zero: FAIL\n"); return 1; }
    printf("gcm-debug-zero: PASS\n");
    return 0;
#endif
    run_all();
    const unsigned before_cg = total_words;
    cg_writers();
    const unsigned cg_words = total_words - before_cg;
    printf("gcm-debug-coverage: %u writers, %u words, %u spans, %u padding words, %u failed\n",
           writers_run, total_words, total_spans, padding_words, writers_failed);
    printf("skipped (Cg program arguments, run on crafted blobs below):");
    for (unsigned i = 0; skipped[i]; ++i) printf(" %s", skipped[i]);
    printf("\n");
    printf("library forwarders (hooked in the library emitter):");
    for (unsigned i = 0; forwarders[i]; ++i) printf(" %s", forwarders[i]);
    printf("\n");
    printf("Cg program writers: %d run, %u words\n", N_CG, cg_words);
    if (writers_run != N_WRITERS + N_CG) { printf("FAIL ran %u of %d writers\n", writers_run, N_WRITERS + N_CG); return 1; }
    if (cg_words < 40u) { printf("FAIL Cg program writers wrote only %u words (blobs not exercised)\n", cg_words); return 1; }
    if (writers_failed) { printf("gcm-debug-coverage: FAIL\n"); return 1; }
    printf("gcm-debug-coverage: PASS\n");
    return 0;
}
