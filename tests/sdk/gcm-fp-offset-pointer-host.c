/* Host model of cellGcmSetFragmentProgramOffset and
 * cellGcmSetFragmentProgramParameterPointer over a hand-built Cg binary:
 * exact command words (a vector parameter with two microcode locations, a
 * float4x4 parameter with row leaves, an unreferenced row), the refusal
 * of a ring one word short, and the local-offset-0 cases of
 * cellGcmSetFragmentProgramParameter (offset 0 is a valid RSX address).
 * Built by gcm-fp-offset-pointer-test.sh. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <ppu-types.h>
#include <cell/gcm.h>

#define SENTINEL 0xccccccccu
#define RING 256u
static uint32_t ring[RING];
static int failures;

static CellGcmContextData ctx_with(uint32_t room)
{
    for (unsigned i = 0; i < RING; i++) ring[i] = SENTINEL;
    CellGcmContextData c;
    c.begin = c.current = ring;
    c.end = ring + room;
    c.callback = NULL;
    return c;
}
/* Compare a run at local offset 0 against the same run at offset 0x1000:
 * the word streams must be identical except the destination-address words
 * of every transfer (the OFFSET_DESTIN value word at index 3 of each
 * 16-word transfer), and each of those must differ by exactly 0x1000. */
static void expect_offset0(const char *name, uint32_t *run0, uint32_t *run1,
                           unsigned n0, unsigned n1, unsigned stride,
                           unsigned n_transfers)
{
    int ok = n0 == n1 && n0 == stride * n_transfers && ring[n0] == SENTINEL;
    unsigned diff = 0;
    for (unsigned i = 0; ok && i < n0; i++) {
        if (run0[i] == run1[i]) continue;
        if ((i % stride) != 3u || run1[i] != run0[i] + 0x1000u) { ok = 0; break; }
        diff++;
    }
    if (ok && diff != n_transfers) ok = 0;
    printf("%s %s\n", ok ? "ok  " : "FAIL", name);
    if (!ok) {
        failures++;
        printf("     n0=%u n1=%u transfers=%u differing words=%u\n", n0, n1, n_transfers, diff);
        printf("     offset 0   :");
        for (unsigned i = 0; i < n0; i++) printf(" %08x", run0[i]);
        printf("\n     offset 0x1000:");
        for (unsigned i = 0; i < n1; i++) printf(" %08x", run1[i]);
        printf("\n");
    }
}
static void expect(const char *name, const uint32_t *want, unsigned n, unsigned adv)
{
    int ok = adv == n && ring[n] == SENTINEL;
    for (unsigned i = 0; ok && i < n; i++) ok = ring[i] == want[i];
    printf("%s %s\n", ok ? "ok  " : "FAIL", name);
    if (!ok) {
        failures++;
        printf("     advanced %u, want %u:", adv, n);
        for (unsigned i = 0; i < n + 1 && i < RING; i++) printf(" %08x", ring[i]);
        printf("\n");
    }
}
/* Check a word count on its own, as its own failure with a message. */
static void expect_n(const char *name, unsigned got, unsigned want)
{
    int ok = got == want;
    printf("%s %s\n", ok ? "ok  " : "FAIL", name);
    if (!ok) {
        failures++;
        printf("     got %u words, want %u\n", got, want);
    }
}
#define EXPECT_N(name, got, want) expect_n(name, got, want)

/* The Cg binary: header, 6 parameters, fragment header, patch lists. */
static uint32_t blob[256] __attribute__((aligned(16)));
enum { PARAMS = 0x40, FPHDR = 0x200, EC_VEC = 0x240, EC_ROW0 = 0x260, EC_ROW2 = 0x280, EC_SCALAR = 0x2A0 };
static void build_blob(void)
{
    memset(blob, 0, sizeof blob);
    uint8_t *b = (uint8_t *)blob;
    CgBinaryProgram *p = (CgBinaryProgram *)b;
    p->parameterCount = 6;
    p->parameterArray = PARAMS;
    p->program = FPHDR;
    CgBinaryParameter *pa = (CgBinaryParameter *)(b + PARAMS);
    pa[0].type = CG_FLOAT4; pa[0].res = 0x0C00; pa[0].var = 0x1006; pa[0].embeddedConst = EC_VEC;
    pa[1].type = CG_FLOAT4x4; pa[1].res = 0x0CB8; pa[1].var = 0x1006; pa[1].embeddedConst = 0;
    for (int r = 0; r < 4; r++) { pa[2 + r].type = CG_FLOAT4; pa[2 + r].var = 0x1006; }
    pa[2].embeddedConst = EC_ROW0;        /* row 0: one location */
    pa[3].embeddedConst = 0;              /* row 1: unreferenced */
    pa[4].embeddedConst = EC_ROW2;        /* row 2: two locations */
    pa[5].var = 0x1004;                   /* row 3 marked non-uniform: the walk stops before it */
    pa[5].embeddedConst = EC_ROW0;
    CgBinaryFragmentProgram *fp = (CgBinaryFragmentProgram *)(b + FPHDR);
    fp->attributeInputMask = 0x5;
    uint32_t *ec = (uint32_t *)(b + EC_VEC);  ec[0] = 2; ec[1] = 0x10; ec[2] = 0x90;
    ec = (uint32_t *)(b + EC_ROW0);           ec[0] = 1; ec[1] = 0x30;
    ec = (uint32_t *)(b + EC_ROW2);           ec[0] = 2; ec[1] = 0x50; ec[2] = 0x70;
}

/* The 14 words of one main-to-local transfer of len bytes (one line). */
static unsigned tx(uint32_t *w, uint32_t dst, uint32_t src, uint32_t len)
{
    const uint32_t t[14] = { 0x00082184u, 0xfeed0001u, 0xfeed0000u, 0x0020230cu, src, dst, 0, 0, len, 1,
                             0x00000101u, 0, 0x00042310u, 0 };
    memcpy(w, t, sizeof t);
    return 14;
}

int main(void)
{
    build_blob();
    CGprogram prog = (CGprogram)blob;
    const CgBinaryParameter *pa = (const CgBinaryParameter *)((const uint8_t *)blob + PARAMS);
    CellGcmContextData c;

    {   /* FP_ADDRESS = offset | (location + 1), VP_RESULT_EN = inputs | 0x20 */
        static const uint32_t want[] = { 0x000408e4u, 0x00012342u, 0x00041ff4u, 0x00000025u };
        c = ctx_with(RING - 1); cellGcmSetFragmentProgramOffset(&c, prog, 0x12340u, 1);
        expect("SetFragmentProgramOffset(main)", want, 4, (unsigned)(c.current - ring));
        static const uint32_t want0[] = { 0x000408e4u, 0x00001001u, 0x00041ff4u, 0x00000025u };
        c = ctx_with(RING - 1); cellGcmSetFragmentProgramOffset(&c, prog, 0x1000u, 0);
        expect("SetFragmentProgramOffset(local)", want0, 4, (unsigned)(c.current - ring));
        c = ctx_with(3); cellGcmSetFragmentProgramOffset(&c, prog, 0x1000u, 0);
        static const uint32_t none[1] = { 0 };
        expect("SetFragmentProgramOffset ring one word short", none, 0, (unsigned)(c.current - ring));
    }
    {   /* vector parameter: one transfer per microcode location, 16 bytes each, same source */
        uint32_t want[28]; unsigned n = 0;
        n += tx(want + n, 0x1000u + 0x10u, 0x2000u, 16);
        n += tx(want + n, 0x1000u + 0x90u, 0x2000u, 16);
        c = ctx_with(RING - 1);
        cellGcmSetFragmentProgramParameterPointer(&c, prog, (CGparameter)&pa[0], 0x1000u, 0x2000u);
        expect("SetFragmentProgramParameterPointer(float4, 2 locations)", want, n, (unsigned)(c.current - ring));
    }
    {   /* float4x4: row 0 (one location) from src, row 1 skipped, row 2 (two) from src + 32, row 3 not reached */
        uint32_t want[42]; unsigned n = 0;
        n += tx(want + n, 0x40000u + 0x30u, 0x123450u, 16);
        n += tx(want + n, 0x40000u + 0x50u, 0x123450u + 32u, 16);
        n += tx(want + n, 0x40000u + 0x70u, 0x123450u + 32u, 16);
        c = ctx_with(RING - 1);
        cellGcmSetFragmentProgramParameterPointer(&c, prog, (CGparameter)&pa[1], 0x40000u, 0x123450u);
        expect("SetFragmentProgramParameterPointer(float4x4 rows)", want, n, (unsigned)(c.current - ring));
    }
    {   /* cellGcmSetFragmentProgramParameter: local offset 0 is a valid RSX
         * address, so the words it writes at offset 0 must be the words it
         * writes at offset 0x1000 except the destination-address words.
         * Compare every word of the two runs: the differing words must be
         * exactly the OFFSET_DESTIN value word of each transfer (the word at
         * index 3 of every transfer: index 3 of a 16-word transfer for a
         * float4 / float4x4, index 3 of a 14-word transfer for a scalar),
         * and each must differ by 0x1000.  A scalar, a float4 (two
         * microcode locations) and a float4x4 (row leaves), checked and
         * Unsafe, plus the null arguments that must still write nothing. */
        static const float vals[16] = {
            1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f, 7.0f, 8.0f,
            9.0f, 10.0f, 11.0f, 12.0f, 13.0f, 14.0f, 15.0f, 16.0f
        };
        CgBinaryParameter scalar = pa[0];
        scalar.type = CG_FLOAT; scalar.embeddedConst = EC_SCALAR;
        memcpy((uint8_t *)blob + EC_SCALAR, "\x01\x00\x00\x00\x20\x00\x00\x00", 8);
        uint32_t run0[64], run1[64];
        unsigned n0, n1;

        {   /* float4: two transfers, 16 words each */
            memset(run0, 0, sizeof run0);
            c = ctx_with(RING - 1);
            cellGcmSetFragmentProgramParameter(&c, prog, (CGparameter)&pa[0], vals, 0x0000u);
            n0 = (unsigned)(c.current - ring);
            memcpy(run0, ring, n0 * sizeof run0[0]);
            c = ctx_with(RING - 1);
            cellGcmSetFragmentProgramParameter(&c, prog, (CGparameter)&pa[0], vals, 0x1000u);
            n1 = (unsigned)(c.current - ring);
            memcpy(run1, ring, n1 * sizeof run1[0]);
            expect_offset0("SetFragmentProgramParameter(float4, offset 0 vs 0x1000)",
                          run0, run1, n0, n1, 16, 2);
        }
        {   /* scalar: one transfer, 14 words (12 header + 2 payload) */
            memset(run0, 0, sizeof run0);
            c = ctx_with(RING - 1);
            cellGcmSetFragmentProgramParameter(&c, prog, (CGparameter)&scalar, vals, 0x0000u);
            n0 = (unsigned)(c.current - ring);
            memcpy(run0, ring, n0 * sizeof run0[0]);
            c = ctx_with(RING - 1);
            cellGcmSetFragmentProgramParameter(&c, prog, (CGparameter)&scalar, vals, 0x1000u);
            n1 = (unsigned)(c.current - ring);
            memcpy(run1, ring, n1 * sizeof run1[0]);
            expect_offset0("SetFragmentProgramParameter(scalar, offset 0 vs 0x1000)",
                          run0, run1, n0, n1, 14, 1);
        }
        {   /* matrix: three transfers, 16 words each */
            memset(run0, 0, sizeof run0);
            c = ctx_with(RING - 1);
            cellGcmSetFragmentProgramParameter(&c, prog, (CGparameter)&pa[1], vals, 0x0000u);
            n0 = (unsigned)(c.current - ring);
            memcpy(run0, ring, n0 * sizeof run0[0]);
            c = ctx_with(RING - 1);
            cellGcmSetFragmentProgramParameter(&c, prog, (CGparameter)&pa[1], vals, 0x1000u);
            n1 = (unsigned)(c.current - ring);
            memcpy(run1, ring, n1 * sizeof run1[0]);
            expect_offset0("SetFragmentProgramParameter(float4x4, offset 0 vs 0x1000)",
                          run0, run1, n0, n1, 16, 3);
        }
        {   /* Unsafe forms: same words and same advance as the checked forms
             * at offset 0.  Check how far c.current moved as well as the
             * words, for the scalar, the float4 and the float4x4.  run0 is
             * cleared before each call so that words left from the case
             * before cannot stand in for missing ones. */
            c = ctx_with(RING - 1);
            memset(run0, 0, sizeof run0);
            cellGcmSetFragmentProgramParameterUnsafe(&c, prog, (CGparameter)&scalar, vals, 0x0000u);
            n0 = (unsigned)(c.current - ring);
            memcpy(run0, ring, n0 * sizeof run0[0]);
            EXPECT_N("SetFragmentProgramParameterUnsafe(scalar, offset 0) canary", ring[n0], SENTINEL);
            c = ctx_with(RING - 1);
            cellGcmSetFragmentProgramParameter(&c, prog, (CGparameter)&scalar, vals, 0x0000u);
            expect("SetFragmentProgramParameterUnsafe(scalar, offset 0)",
                   run0, 14, (unsigned)(c.current - ring));
            EXPECT_N("SetFragmentProgramParameterUnsafe(scalar, offset 0) advance", n0, 14);

            c = ctx_with(RING - 1);
            memset(run0, 0, sizeof run0);
            cellGcmSetFragmentProgramParameterUnsafe(&c, prog, (CGparameter)&pa[0], vals, 0x0000u);
            n0 = (unsigned)(c.current - ring);
            memcpy(run0, ring, n0 * sizeof run0[0]);
            EXPECT_N("SetFragmentProgramParameterUnsafe(float4, offset 0) canary", ring[n0], SENTINEL);
            c = ctx_with(RING - 1);
            cellGcmSetFragmentProgramParameter(&c, prog, (CGparameter)&pa[0], vals, 0x0000u);
            expect("SetFragmentProgramParameterUnsafe(float4, offset 0)",
                   run0, 32, (unsigned)(c.current - ring));
            EXPECT_N("SetFragmentProgramParameterUnsafe(float4, offset 0) advance", n0, 32);

            c = ctx_with(RING - 1);
            memset(run0, 0, sizeof run0);
            cellGcmSetFragmentProgramParameterUnsafe(&c, prog, (CGparameter)&pa[1], vals, 0x0000u);
            n0 = (unsigned)(c.current - ring);
            memcpy(run0, ring, n0 * sizeof run0[0]);
            EXPECT_N("SetFragmentProgramParameterUnsafe(float4x4, offset 0) canary", ring[n0], SENTINEL);
            c = ctx_with(RING - 1);
            cellGcmSetFragmentProgramParameter(&c, prog, (CGparameter)&pa[1], vals, 0x0000u);
            expect("SetFragmentProgramParameterUnsafe(float4x4, offset 0)",
                   run0, 48, (unsigned)(c.current - ring));
            EXPECT_N("SetFragmentProgramParameterUnsafe(float4x4, offset 0) advance", n0, 48);
        }
        {   /* Null prog, param and values must still write nothing, at any offset. */
            c = ctx_with(RING - 1);
            cellGcmSetFragmentProgramParameter(&c, NULL, (CGparameter)&pa[0], vals, 0x0000u);
            expect("SetFragmentProgramParameter(null prog, offset 0)", NULL, 0, (unsigned)(c.current - ring));
            c = ctx_with(RING - 1);
            cellGcmSetFragmentProgramParameter(&c, prog, NULL, vals, 0x0000u);
            expect("SetFragmentProgramParameter(null param, offset 0)", NULL, 0, (unsigned)(c.current - ring));
            c = ctx_with(RING - 1);
            cellGcmSetFragmentProgramParameter(&c, prog, (CGparameter)&pa[0], NULL, 0x0000u);
            expect("SetFragmentProgramParameter(null values, offset 0)", NULL, 0, (unsigned)(c.current - ring));
        }
    }
    if (failures) { printf("gcm-fp-offset-pointer: FAIL (%d)\n", failures); return 1; }
    printf("gcm-fp-offset-pointer: PASS\n");
    return 0;
}
