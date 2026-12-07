/* Host model: the Cg program writers' Unsafe forms (cellGcmSetVertexProgram,
 * SetFragmentProgram, SetVertexProgramParameter, SetFragmentProgramParameter)
 * write exactly the words of their checked forms and advance current alike,
 * on crafted program blobs.  Built by gcm-cg-unsafe-test.sh. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <ppu-types.h>
#include <cell/gcm.h>

#define SENT 0xccccccccu
#define RING 512u
static uint32_t ring[RING];
static int failures;
static uint32_t vp_blob[160] __attribute__((aligned(16)));
static uint32_t fp_blob[128] __attribute__((aligned(16)));
static float g_scratch[16] = { 1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f, 7.0f, 8.0f, 9.0f, 10.0f, 11.0f, 12.0f, 13.0f, 14.0f, 15.0f, 16.0f };
static CgBinaryProgram *vp, *fp;
static CgBinaryParameter *vpp, *fpp;

static void blobs(void)
{
    /* Vertex program: header, 2 parameters at +64, program header at +192,
     * 3 instructions at +256, default values at +320. */
    memset(vp_blob, 0, sizeof vp_blob);
    vp = (CgBinaryProgram *)vp_blob;
    vp->profile = (CGprofile)7003;
    vp->parameterCount = 2;
    vp->parameterArray = 64;
    vp->program = 192;
    vp->ucode = 256;
    vp->ucodeSize = 48;
    vpp = (CgBinaryParameter *)((uint8_t *)vp_blob + 64);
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
    fp = (CgBinaryProgram *)fp_blob;
    fp->profile = (CGprofile)7004;
    fp->parameterCount = 1;
    fp->parameterArray = 64;
    fp->program = 128;
    fp->ucode = 256;
    fp->ucodeSize = 16;
    fpp = (CgBinaryParameter *)((uint8_t *)fp_blob + 64);
    fpp[0].type = CG_FLOAT4; fpp[0].var = CG_UNIFORM; fpp[0].embeddedConst = 192;
    CgBinaryFragmentProgram *fh = (CgBinaryFragmentProgram *)((uint8_t *)fp_blob + 128);
    fh->texCoordsInputMask = 0x0003; fh->texCoords2D = 0x0003; fh->registerCount = 2;
    fp_blob[48] = 2; fp_blob[49] = 16; fp_blob[50] = 48;   /* count, offsets */
    (void)0;
}

typedef void (*emit_fn)(CellGcmContextData *c);
static unsigned emit(emit_fn fn)
{
    for (unsigned i = 0; i < RING; i++) ring[i] = SENT;
    CellGcmContextData c;
    c.begin = c.current = ring; c.end = ring + RING; c.callback = NULL;
    fn(&c);
    return (unsigned)(c.current - c.begin);
}
#define PAIR(id, safe_call, unsafe_call)     static void id##_s(CellGcmContextData *c) { safe_call; }     static void id##_u(CellGcmContextData *c) { unsafe_call; }
PAIR(vp,  cellGcmSetVertexProgram(c, (CGprogram)vp, &vp_blob[64]), cellGcmSetVertexProgramUnsafe(c, (CGprogram)vp, &vp_blob[64]))
PAIR(fp,  cellGcmSetFragmentProgram(c, (CGprogram)fp, 0x1000u), cellGcmSetFragmentProgramUnsafe(c, (CGprogram)fp, 0x1000u))
PAIR(vpp, cellGcmSetVertexProgramParameter(c, (CGparameter)&vpp[0], g_scratch), cellGcmSetVertexProgramParameterUnsafe(c, (CGparameter)&vpp[0], g_scratch))
PAIR(fpp, cellGcmSetFragmentProgramParameter(c, (CGprogram)fp, (CGparameter)&fpp[0], g_scratch, 0x2000u),
          cellGcmSetFragmentProgramParameterUnsafe(c, (CGprogram)fp, (CGparameter)&fpp[0], g_scratch, 0x2000u))
PAIR(fpo, cellGcmSetFragmentProgramOffset(c, (CGprogram)fp, 0x1000u, CELL_GCM_LOCATION_LOCAL),
          cellGcmSetFragmentProgramOffsetUnsafe(c, (CGprogram)fp, 0x1000u, CELL_GCM_LOCATION_LOCAL))
PAIR(fpptr, cellGcmSetFragmentProgramParameterPointer(c, (CGprogram)fp, (CGparameter)&fpp[0], 0x2000u, 0x30000u),
            cellGcmSetFragmentProgramParameterPointerUnsafe(c, (CGprogram)fp, (CGparameter)&fpp[0], 0x2000u, 0x30000u))
static CellCgbVertexProgramConfiguration vconf;
static CellCgbFragmentProgramConfiguration fconf;
static uint32_t vucode[4 * 9];
static void load_confs(void)
{
    memset(&vconf, 0, sizeof vconf); memset(&fconf, 0, sizeof fconf);
    vconf.instructionSlot = 5; vconf.instructionCount = 9; vconf.attributeInputMask = 0x0003; vconf.registerCount = 40;
    for (unsigned i = 0; i < 4 * 9; i++) vucode[i] = 0x40000000u + i;
    fconf.offset = 0x12340u; fconf.attributeInputMask = 0x0005; fconf.texCoordsInputMask = 0x0005; fconf.texCoords2D = 0x0001;
    fconf.texCoordsCentroid = 0x0004; fconf.registerCount = 3; fconf.fragmentControl = 0x00050000u;
}
PAIR(vls, cellGcmSetVertexProgramLoadSlot(c, 5, 9, vucode), cellGcmSetVertexProgramLoadSlotUnsafe(c, 5, 9, vucode))
PAIR(vl,  cellGcmSetVertexProgramLoad(c, &vconf, vucode), cellGcmSetVertexProgramLoadUnsafe(c, &vconf, vucode))
PAIR(fll, cellGcmSetFragmentProgramLoadLocation(c, &fconf, 1), cellGcmSetFragmentProgramLoadLocationUnsafe(c, &fconf, 1))
PAIR(fl,  cellGcmSetFragmentProgramLoad(c, &fconf), cellGcmSetFragmentProgramLoadUnsafe(c, &fconf))
static void ui_vp(CellGcmContextData *c) { cellGcmSetVertexProgramUnsafeInline(c, (CGprogram)vp, &vp_blob[64]); }

static void check(const char *name, emit_fn s, emit_fn u)
{
    uint32_t want[RING];
    const unsigned adv = emit(s);
    memcpy(want, ring, sizeof want);
    const unsigned au = emit(u);
    const int good = adv > 0 && au == adv && !memcmp(ring, want, sizeof want);
    printf("%s %s Unsafe = checked (%u words)\n", good ? "ok  " : "FAIL", name, adv);
    failures += !good;
}
int main(void)
{
    blobs();
    check("SetVertexProgram", vp_s, vp_u);
    check("SetFragmentProgram", fp_s, fp_u);
    check("SetVertexProgramParameter", vpp_s, vpp_u);
    check("SetFragmentProgramParameter", fpp_s, fpp_u);
    check("SetFragmentProgramOffset", fpo_s, fpo_u);
    check("SetFragmentProgramParameterPointer", fpptr_s, fpptr_u);
    check("SetVertexProgram UnsafeInline", vp_s, ui_vp);
    load_confs();
    check("SetVertexProgramLoadSlot", vls_s, vls_u);
    check("SetVertexProgramLoad", vl_s, vl_u);
    check("SetFragmentProgramLoadLocation", fll_s, fll_u);
    check("SetFragmentProgramLoad", fl_s, fl_u);
    if (failures) { printf("gcm-cg-unsafe: FAIL (%d)\n", failures); return 1; }
    printf("gcm-cg-unsafe: PASS\n");
    return 0;
}
