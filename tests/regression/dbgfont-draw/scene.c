/* Bind all arrays once. Compare a triangle drawn before and after text
 * and compare that same text with a short recording. Run with RPCS3's
 * Write Color Buffers enabled. No display, pad or network required. */
#include <cell/dbgfont.h>
#include <rsx/rsx.h>
#include <stdio.h>
#include <string.h>
#include <sys/process.h>
#include "../../../samples/gcm/common/gcm_host_buffer.h"
#ifdef DBGFONT_LP64
#include "app64_vpo.h"
#include "paint64_fpo.h"
#define app_vpo app64_vpo
#define paint_fpo paint64_fpo
#else
#include "app_vpo.h"
#include "paint_fpo.h"
#endif

SYS_PROCESS_PARAM(1001, 0x100000);

enum { WIDTH = 1280, HEIGHT = 720, PITCH = WIDTH * 4, PIXELS = WIDTH * HEIGHT };
static CGprogram vp, fp;
static void *vp_code;
static uint32_t fp_offset;

static int setup_triangle(CellGcmContextData *ctx)
{
    vp = (CGprogram)app_vpo;
    fp = (CGprogram)paint_fpo;
    cellGcmCgInitProgram(vp);
    cellGcmCgInitProgram(fp);
    CGparameter shade = cellGcmCgGetNamedParameter(vp, "shade");
    if (!shade || cellGcmCgGetParameterResource(vp, shade) != CG_ATTR1) return -1;
    uint32_t bytes;
    void *code;
    cellGcmCgGetUCode(vp, &vp_code, &bytes);
    cellGcmCgGetUCode(fp, &code, &bytes);
    void *fragment = rsxMemalign(128, bytes);
    if (!fragment || cellGcmAddressToOffset(fragment, &fp_offset)) return -1;
    memcpy(fragment, code, bytes);

    const float triangle[][8] = {
        {-.75f, .25f, 0, 1, .25f, .75f, .125f, 1},
        { .75f, .25f, 0, 1, .25f, .75f, .125f, 1},
        {    0, .90f, 0, 1, .25f, .75f, .125f, 1}
    };
    uint32_t offset;
    void *data = rsxMemalign(128, sizeof(triangle));
    if (!data || cellGcmAddressToOffset(data, &offset)) return -1;
    memcpy(data, triangle, sizeof(triangle));
    for (unsigned i = 0; i < 16; ++i)
        cellGcmSetVertexDataArray(ctx, i, 0, sizeof(triangle[0]), 4, CELL_GCM_VERTEX_F,
                                  CELL_GCM_LOCATION_LOCAL, offset + (i ? 16 : 0));
    return 0;
}

static void draw_scene(CellGcmContextData *ctx, uint32_t color, uint32_t depth)
{
    CellGcmSurface sf = {0};
    sf.colorFormat = GCM_SURFACE_X8R8G8B8;
    sf.colorTarget = GCM_SURFACE_TARGET_0;
    sf.colorOffset[0] = color;
    sf.colorPitch[0] = PITCH;
    for (int i = 1; i < 4; ++i) sf.colorPitch[i] = 64;
    sf.depthFormat = GCM_SURFACE_ZETA_Z16;
    sf.depthOffset = depth;
    sf.depthPitch = PITCH;
    sf.type = GCM_SURFACE_TYPE_LINEAR;
    sf.antiAlias = GCM_SURFACE_CENTER_1;
    sf.width = WIDTH;
    sf.height = HEIGHT;
    cellGcmSetSurface(ctx, &sf);
    float scale[] = {WIDTH / 2, -HEIGHT / 2, .5f, 0};
    float offset[] = {WIDTH / 2, HEIGHT / 2, .5f, 0};
    cellGcmSetViewport(ctx, 0, 0, WIDTH, HEIGHT, 0, 1, scale, offset);
    cellGcmSetScissor(ctx, 0, 0, WIDTH, HEIGHT);
    cellGcmSetClearColor(ctx, 0xff101822);
    cellGcmSetClearSurface(ctx, GCM_CLEAR_R | GCM_CLEAR_G | GCM_CLEAR_B | GCM_CLEAR_A);
    cellGcmSetBlendEnable(ctx, 0);
    cellGcmSetDepthTestEnable(ctx, 0);
    cellGcmSetVertexProgram(ctx, vp, vp_code);
    cellGcmSetFragmentProgram(ctx, fp, fp_offset);
    cellGcmSetInvalidateVertexCache(ctx);
    cellGcmSetDrawArrays(ctx, GCM_TYPE_TRIANGLES, 0, 3);
}

static int draw_text(CellGcmContextData *ctx, int recorded)
{
    uint32_t buf[80];
    CellGcmContextData rec = *ctx;
    rec.begin = rec.current = buf;
    rec.end = buf + 80;
    rec.callback = NULL;
    if (recorded) gCellGcmCurrentContext = &rec;
    int n = cellDbgFontPuts(.2f, .625f, 3.f, 0xff193c5a, "RGB-1.Aq");
    int rc = cellDbgFontDrawGcm();
    gCellGcmCurrentContext = ctx;
    if (rc || n != 8) return -1;
    if (recorded) {
        unsigned words = rec.current - buf;
        if (!words || words > 80) return -1;
        uint32_t *p = ps3tc_gcm_reserve(ctx, words);
        if (!p) return -1;
        memcpy(p, buf, words * sizeof(*p));
    }
    return 0;
}

int main(void)
{
    sys_addr_t host = 0;
    if (gcm_host_buffer_alloc(32u << 20, &host) ||
        cellGcmInit(1u << 20, 32u << 20, (void *)(uintptr_t)host)) return 2;
    CellGcmContextData *ctx = CELL_GCM_CURRENT;
    uint32_t color[2], depth;
    void *targets = rsxMemalign(128, 3 * PIXELS * 4);
    if (!targets || cellGcmAddressToOffset(targets, &color[0])) return 3;
    color[1] = color[0] + PIXELS * 4;
    depth = color[1] + PIXELS * 4;
    CellDbgFontConfigGcm cfg = {0};
    cfg.localBufSize = 390048;
    cfg.localBufAddr = (sys_addr_t)(uintptr_t)rsxMemalign(128, cfg.localBufSize);
    cfg.option = CELL_DBGFONT_VERTEX_LOCAL | CELL_DBGFONT_TEXTURE_LOCAL;
    if (cellDbgFontInitGcm(&cfg) || setup_triangle(ctx)) return 4;

    /* Restore program and surface state only. Attribute 1 supplies the
     * triangle colour and must still be bound after the immediate draw. */
    for (unsigned i = 0; i < 2; ++i) {
        draw_scene(ctx, color[i], depth);
        cellGcmFinish(ctx, 100 + 2*i);
        if (draw_text(ctx, i)) return 5;
        cellGcmFinish(ctx, 101 + 2*i);
    }

    volatile uint32_t *image[2];
    for (unsigned i = 0; i < 2; ++i) {
        void *dst = (void *)((uintptr_t)host + ((4u + 12*i) << 20));
        memset(dst, i ? 0x55 : 0x33, PIXELS * 4);
        image[i] = dst;
        uint32_t io;
        if (cellGcmAddressToOffset(dst, &io)) return 6;
        __asm__ volatile("sync" ::: "memory");
        cellGcmSetTransferImage(ctx, CELL_GCM_TRANSFER_LOCAL_TO_MAIN, io, PITCH, 0, 0,
                                color[i], PITCH, 0, 0, WIDTH, HEIGHT, 4);
        cellGcmFinish(ctx, 110 + i);
    }
    __asm__ volatile("sync" ::: "memory");
    unsigned scene = 0, scene_bad = 0, ink = 0, ref = 0, text_bad = 0;
    for (unsigned i = 0; i < PIXELS; ++i) {
        uint32_t a = image[0][i] & 0xffffff, b = image[1][i] & 0xffffff;
        if (i < PIXELS / 2) {
            scene += a == 0x40bf20;
            scene_bad += a != b;
        } else {
            ink += a == 0x193c5a;
            ref += b == 0x193c5a;
            text_bad += a != b;
        }
    }
    int pass = scene > 500 && ink > 50 && ref > 50 && !scene_bad && !text_bad;
    printf("ATTR_SCENE %s scene=%u bad_scene=%u ink=%u ref=%u bad_text=%u\n",
           pass ? "PASS" : "FAIL", scene, scene_bad, ink, ref, text_bad);
    cellDbgFontExitGcm();
    return !pass;
}
