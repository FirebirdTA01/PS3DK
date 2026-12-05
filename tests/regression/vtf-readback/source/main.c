/* Standalone RSX vertex texture readback. No engine dependency.
 * The display/surface setup follows uniform-readback. The judge checks every
 * offscreen pixel against absolute CPU geometry, then against an explicit
 * height VP. No screenshot interpretation or successful-boot-only verdict.
 */
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <malloc.h>
#include <unistd.h>
#include <ppu-lv2.h>
#include <ppu-types.h>
#include <sys/process.h>
#include <sysutil/video.h>
#include <cell/gcm.h>
#include <rsx/rsx.h>
#include "judge.h"
#include "vtf_fetch_vpo.h"
#include "vtf_explicit_vpo.h"
#include "vtf_zero_vpo.h"
#include "vtf_solid_fpo.h"

SYS_PROCESS_PARAM(1001, 0x100000);
#define CB_SIZE 0x100000
#define HOST_SIZE (32 * 1024 * 1024)
#define GCM_LABEL_INDEX 255
#define VERTICES (VTF_COUNT * 6)

static u32 g_local_mem_heap;
static void *local_align(u32 alignment, u32 size)
{
    g_local_mem_heap = (g_local_mem_heap + alignment - 1u) & ~(alignment - 1u);
    void *p = (void *)(uintptr_t)g_local_mem_heap;
    g_local_mem_heap += (size + 1023u) & ~1023u;
    return p;
}
static void fatal(const char *why)
{
    printf("VTF_READBACK_FAIL %s\n", why);
    fflush(stdout);
    exit(1);
}
static void wait_rsx_idle(CellGcmContextData *ctx)
{
    /* A fresh token per wait (one past the label's current value), and an
     * ordered label read so the readback that follows a passed wait cannot
     * be satisfied before it.  Bounded: a timeout exits 1. */
    const volatile uint32_t *slot =
        (const volatile uint32_t *)cellGcmGetLabelAddress(GCM_LABEL_INDEX);
    uint32_t target = *slot + 1u;
    cellGcmSetWriteBackEndLabel(ctx, GCM_LABEL_INDEX, target);
    cellGcmFlush(ctx);
    for (unsigned n = 0; cellGcmReadLabelOrdered(slot) != target; ++n) {
        if (n == 100000) fatal("GPU label timeout");
        usleep(30);
    }
}
typedef struct {
	uint32_t *ptr;
	uint32_t  offset;
} display_buffer;

static u32 display_pitch;
static u32 display_w, display_h;
static u32 disp_depth_offset;

static int init_screen(void *host_addr, uint32_t size)
{
	videoState         state;
	videoConfiguration vcfg;
	videoResolution    res;

	if (cellGcmInit(CB_SIZE, size, host_addr) != 0)
		return 0;
	if (videoGetState(0, 0, &state) != 0 || state.state != 0)
		return 0;
	if (videoGetResolution(state.displayMode.resolution, &res) != 0)
		return 0;

	memset(&vcfg, 0, sizeof(vcfg));
	vcfg.resolution = state.displayMode.resolution;
	vcfg.format     = VIDEO_BUFFER_FORMAT_XRGB;
	vcfg.pitch      = res.width * sizeof(uint32_t);
	vcfg.aspect     = state.displayMode.aspect;

	wait_rsx_idle(CELL_GCM_CURRENT);
	if (videoConfigure(0, &vcfg, NULL, 0) != 0)
		return 0;
	if (videoGetState(0, 0, &state) != 0)
		return 0;

	cellGcmSetFlipMode(GCM_FLIP_VSYNC);

	CellGcmConfig cfg;
	cellGcmGetConfiguration(&cfg);
	g_local_mem_heap = (u32)(uintptr_t)cfg.localAddress;

	display_w     = res.width;
	display_h     = res.height;
	display_pitch = res.width * sizeof(uint32_t);

	void *dd = local_align(64, display_h * display_pitch);
	cellGcmAddressToOffset(dd, &disp_depth_offset);
	cellGcmResetFlipStatus();
	return 1;
}

static int make_buffer(display_buffer *b, int id)
{
	int pitch = (int)display_pitch;
	int size  = pitch * (int)display_h;
	b->ptr = (uint32_t *)local_align(64, (u32)size);
	if (!b->ptr) return 0;
	if (cellGcmAddressToOffset(b->ptr, &b->offset) != 0) return 0;
	if (cellGcmSetDisplayBuffer((uint8_t)id, b->offset, (u32)pitch,
	                            display_w, display_h) != 0) return 0;
	return 1;
}

static void set_rt_surface(CellGcmContextData *ctx,
                           u32 color_off, u32 depth_off, u32 pitch,
                           u16 w, u16 h)
{
	CellGcmSurface sf;
	memset(&sf, 0, sizeof(sf));
	sf.colorFormat      = GCM_SURFACE_A8R8G8B8;
	sf.colorTarget      = GCM_SURFACE_TARGET_0;
	sf.colorLocation[0] = GCM_LOCATION_RSX;
	sf.colorOffset[0]   = color_off;
	sf.colorPitch[0]    = pitch;
	sf.colorLocation[1] = GCM_LOCATION_RSX;
	sf.colorLocation[2] = GCM_LOCATION_RSX;
	sf.colorLocation[3] = GCM_LOCATION_RSX;
	sf.colorPitch[1]    = 64;
	sf.colorPitch[2]    = 64;
	sf.colorPitch[3]    = 64;
	sf.depthFormat      = GCM_SURFACE_ZETA_Z24S8;
	sf.depthLocation    = GCM_LOCATION_RSX;
	sf.depthOffset      = depth_off;
	sf.depthPitch       = pitch;
	sf.type             = GCM_SURFACE_TYPE_LINEAR;
	sf.antiAlias        = GCM_SURFACE_CENTER_1;
	sf.width            = w;
	sf.height           = h;
	sf.x                = 0;
	sf.y                = 0;
	cellGcmSetSurface(ctx, &sf);
}

static void set_draw_env(CellGcmContextData *ctx, u16 w, u16 h)
{
	cellGcmSetColorMask(ctx,
		GCM_COLOR_MASK_R | GCM_COLOR_MASK_G | GCM_COLOR_MASK_B | GCM_COLOR_MASK_A);
	cellGcmSetColorMaskMrt(ctx, 0);

	float min = 0.0f, max = 1.0f;
	float scale[4]  = { w * 0.5f, h * -0.5f, (max - min) * 0.5f, 0.0f };
	float offset[4] = { w * 0.5f, h *  0.5f, (max + min) * 0.5f, 0.0f };
	cellGcmSetViewport(ctx, 0, 0, w, h, min, max, scale, offset);
	rsxSetScissor(ctx, 0, 0, w, h);

	cellGcmSetDepthTestEnable(ctx, GCM_FALSE);
	cellGcmSetShadeModel(ctx, GCM_SHADE_MODEL_SMOOTH);
	cellGcmSetCullFaceEnable(ctx, GCM_FALSE);
	cellGcmSetBlendEnable(ctx, GCM_FALSE);
}


typedef struct { float pos[2], uv[2], height; } vertex_t;
static vertex_t *vertices;
static vertex_t *vertex_frames[2];
static u32 vertex_frame_offsets[2];
static u32 vertex_offset, rt_offset, readback_offset;
/* DMA storage is externally modified. Judge a CPU-owned snapshot only after
 * the completion label and a compiler/CPU memory barrier. */
static volatile u32 *readback_dma;
static u32 readback[VTF_W * VTF_H];
static unsigned char *texture_data;
static u32 texture_offset;
static CGprogram fetch_vp, explicit_vp, zero_vp;

static void check_cpu_judge(void)
{
    static u32 test[VTF_W * VTF_H];
    for (int draw = 0; draw < 2; ++draw) {
        for (int y = 0; y < VTF_H; ++y)
            for (int x = 0; x < VTF_W; ++x)
                test[y * VTF_W + x] = vtf_expected_pixel(x, y, draw, 0);
        if (vtf_judge(test, draw) != 0) fatal("CPU judge exact image");
        test[0] ^= 1u;
        if (vtf_judge(test, draw) != 1) fatal("CPU judge one-pixel mutation");
        for (int y = 0; y < VTF_H; ++y)
            for (int x = 0; x < VTF_W; ++x)
                test[y * VTF_W + x] = vtf_expected_pixel(x, y, draw, 1);
        if (vtf_judge(test, draw) == 0) fatal("CPU judge zero geometry");
    }
    printf("VTF_CPU_JUDGE_OK\n");
}

static void assert_parameter(CGprogram program, const char *name,
                             unsigned type, unsigned resource)
{
    CGparameter p = cellGcmCgGetNamedParameter(program, name);
    if (!p) fatal("missing reflected parameter");
    unsigned got_type = cellGcmCgGetParameterType(program, p);
    unsigned got_resource = cellGcmCgGetParameterResource(program, p);
    int referenced = cellGcmCgGetParameterReferenced(program, p);
    int index = cellGcmCgGetParameterResourceIndex(program, p);
    const char *semantic = cellGcmCgGetParameterSemantic(program, p);
    printf("VTF_REFLECT %s type=%u resource=%u index=%d referenced=%d semantic=%s\n",
           name, got_type, got_resource, index, referenced, semantic ? semantic : "");
    if (got_type != type || got_resource != resource)
        fatal("sampler/attribute reflection mismatch");
    if (!referenced || (type == CG_SAMPLER2D && index != -1))
        fatal("referenced/sampler index reflection mismatch");
}

static void fill_inputs(int draw)
{
    static const int corner[6][2] = {{-2,-2},{2,-2},{-2,2}, {-2,2},{2,-2},{2,2}};
    for (int i = 0; i < VTF_COUNT; ++i) {
        float height = (float)vtf_displacement(i, draw) / 64.0f;
        for (int j = 0; j < 6; ++j) {
            vertex_t *v = &vertices[i * 6 + j];
            v->pos[0] = (float)(20 + (i % 4) * 28 + corner[j][0]) / 64.0f - 1.0f;
            v->pos[1] = 1.0f - (float)(20 + (i / 4) * 28 + corner[j][1]) / 64.0f;
            /* Interior off-center coordinates plus whole repeat periods.
             * A linear blend or clamp instead of repeat changes the result. */
            v->uv[0] = ((float)(i % 4) + 0.375f) / 4.0f + ((i & 1) ? 1.0f : 0.0f);
            v->uv[1] = ((float)(i / 4) + 0.375f) / 4.0f - ((i & 2) ? 1.0f : 0.0f);
            v->height = height;
        }
    }
}

static void fill_texture(int draw, int rgba8)
{
    memset(texture_data, 0, 4 * 64);
    for (int i = 0; i < VTF_COUNT; ++i) {
        unsigned char *row = texture_data + (i / 4) * 64;
        float height = (float)vtf_displacement(i, draw) / 64.0f;
        if (rgba8) {
            /* Native big-endian A8R8G8B8 words, the existing fragment format.
             * This row records behaviour; its quantized height is not a claim
             * that the vertex unit supports this format. */
            ((u32 *)row)[i % 4] = 0xffc00080u | ((u32)(height * 255.0f + 0.5f) << 8);
        } else {
            float *texel = (float *)row + (i % 4) * 4;
            texel[0] = 0.75f; texel[1] = height; texel[2] = 0.5f; texel[3] = 1.0f;
        }
    }
    __asm__ volatile("sync" ::: "memory");
}

static void bind_texture(CellGcmContextData *ctx, int rgba8)
{
    gcmTexture tex;
    memset(&tex, 0, sizeof(tex));
    /* Vertex loading does not add the 0x80 format bit as rsxLoadTexture does.
     * Use the full Cell format byte, not PSL1GHT's low-five-bit format code. */
    tex.format = (rgba8 ? CELL_GCM_TEXTURE_A8R8G8B8 : CELL_GCM_TEXTURE_W32_Z32_Y32_X32_FLOAT)
                 | GCM_TEXTURE_FORMAT_LIN | GCM_TEXTURE_FORMAT_NRM;
    tex.mipmap = 1; tex.dimension = GCM_TEXTURE_DIMS_2D;
    tex.width = 4; tex.height = 4; tex.depth = 1;
    tex.location = GCM_LOCATION_RSX; tex.pitch = 64; tex.offset = texture_offset;
    rsxInvalidateTextureCache(ctx, GCM_INVALIDATE_VERTEX_TEXTURE);
    rsxLoadVertexTexture(ctx, 0, &tex);
    rsxVertexTextureControl(ctx, 0, GCM_TRUE, 0, 0);
    /* PSL1GHT's vertex filter command exposes LOD bias only; there is no
     * min/mag filter selector here. Point behaviour is measured by the
     * off-center coordinates rather than claimed from an unused setting. */
    rsxVertexTextureFilter(ctx, 0, 0);
    rsxVertexTextureWrapMode(ctx, 0, GCM_TEXTURE_REPEAT, GCM_TEXTURE_REPEAT);
}

static void capture(CellGcmContextData *ctx)
{
    for (int i = 0; i < VTF_W * VTF_H; ++i) readback_dma[i] = 0xdeadbeefu;
    __asm__ volatile("sync" ::: "memory");
    cellGcmSetTransferImage(ctx, CELL_GCM_TRANSFER_LOCAL_TO_MAIN,
                           readback_offset, VTF_W * 4, 0, 0,
                           rt_offset, VTF_W * 4, 0, 0, VTF_W, VTF_H, 4);
    wait_rsx_idle(ctx);
    __asm__ volatile("sync" ::: "memory");
    for (int i = 0; i < VTF_W * VTF_H; ++i) readback[i] = readback_dma[i];
}

static void report_capture(const char *name, int draw, unsigned bad)
{
    u32 digest = 2166136261u;
    for (int i = 0; i < VTF_W * VTF_H; ++i) {
        digest ^= readback[i]; digest *= 16777619u;
    }
    printf("VTF_CAPTURE %s draw=%d bad_pixels=%u fnv32=%08x\n", name, draw, bad, digest);
    if (bad && strcmp(name, "forced_zero") != 0) {
        unsigned shown = 0;
        for (int y = 0; y < VTF_H && shown < 4; ++y)
            for (int x = 0; x < VTF_W && shown < 4; ++x) {
                u32 expected = vtf_expected_pixel(x, y, draw, 0);
                if (readback[y * VTF_W + x] != expected) {
                    printf("VTF_PIXEL %s draw=%d x=%d y=%d got=%08x expected=%08x\n",
                           name, draw, x, y, readback[y * VTF_W + x], expected);
                    ++shown;
                }
            }
    }
    for (int i = 0; i < VTF_COUNT; ++i) {
        int cx = 20 + (i % 4) * 28, cy = 20 + (i / 4) * 28;
        int first = VTF_H, last = -1, count = 0;
        for (int y = cy - 19; y < cy + 3; ++y)
            for (int x = cx - 2; x < cx + 2; ++x)
                if (readback[y * VTF_W + x] == VTF_MARK) {
                    if (y < first) first = y;
                    if (y > last) last = y;
                    ++count;
                }
        printf("VTF_HEIGHT %s draw=%d vertex=%d expected=%d observed=%d pixels=%d span=%d\n",
               name, draw, i, vtf_displacement(i, draw),
               count ? cy - 2 - first : -999, count, count ? last - first + 1 : 0);
    }
    fflush(stdout);
}

static void bind_checked_vp(CellGcmContextData *ctx, CGprogram program)
{
    const CgBinaryProgram *p = (const CgBinaryProgram *)program;
    if (p->program > p->totalSize || p->totalSize - p->program < sizeof(CgBinaryVertexProgram))
        fatal("VP header bounds");
    const CgBinaryVertexProgram *vp = (const CgBinaryVertexProgram *)((const u8 *)p + p->program);
    if (!vp->instructionCount || vp->instructionCount > 512u ||
        vp->instructionSlot > 512u - vp->instructionCount ||
        p->ucodeSize != vp->instructionCount * 16u ||
        p->ucode > p->totalSize || p->ucodeSize > p->totalSize - p->ucode)
        fatal("VP instruction bounds");
    void *code = NULL; u32 size = 0;
    cellGcmCgGetUCode(program, &code, &size);
    if (!code || size != p->ucodeSize) fatal("VP ucode bounds");
    cellGcmCgUploadInternalConsts(ctx, program);
    cellGcmSetVertexProgram(ctx, program, code);
}

static unsigned draw_case(CellGcmContextData *ctx, CGprogram vp,
                          const char *name, int draw, int rgba8, u32 *saved, int skip_bind)
{
    wait_rsx_idle(ctx);
    vertices = vertex_frames[draw];
    vertex_offset = vertex_frame_offsets[draw];
    fill_inputs(draw); fill_texture(draw, rgba8); bind_texture(ctx, rgba8);
    printf("VTF_INPUT %s draw=%d height0=%f height15=%f\n", name, draw,
           (double)vertices[0].height, (double)vertices[15 * 6].height);
    /* A refused desired bind must leave zero geometry, never the passing
     * explicit-height twin. The skipped-bind row witnesses this baseline. */
    bind_checked_vp(ctx, zero_vp);
    if (!skip_bind) bind_checked_vp(ctx, vp);
    cellGcmSetVertexDataArray(ctx, 0, 0, sizeof(vertex_t), 2, CELL_GCM_VERTEX_F,
                             CELL_GCM_LOCATION_LOCAL, vertex_offset + offsetof(vertex_t, pos));
    cellGcmSetVertexDataArray(ctx, 8, 0, sizeof(vertex_t), 2, CELL_GCM_VERTEX_F,
                             CELL_GCM_LOCATION_LOCAL, vertex_offset + offsetof(vertex_t, uv));
    cellGcmSetVertexDataArray(ctx, 9, 0, sizeof(vertex_t), 1, CELL_GCM_VERTEX_F,
                             CELL_GCM_LOCATION_LOCAL, vertex_offset + offsetof(vertex_t, height));
    for (int attempt = 0; attempt < 10; ++attempt) {
        cellGcmSetClearColor(ctx, VTF_CLEAR);
        cellGcmSetClearSurface(ctx, GCM_CLEAR_R | GCM_CLEAR_G | GCM_CLEAR_B | GCM_CLEAR_A);
        wait_rsx_idle(ctx); capture(ctx);
        for (int i = 0; i < VTF_W * VTF_H; ++i)
            if (readback[i] != VTF_CLEAR) fatal("GPU clear/readback control");
        rsxDrawVertexArray(ctx, GCM_TYPE_TRIANGLES, 0, VERTICES);
        wait_rsx_idle(ctx); capture(ctx);
        unsigned changed = 0;
        for (int i = 0; i < VTF_W * VTF_H; ++i) {
            if (readback[i] != VTF_CLEAR) { changed = 1; break; }
        }
        if (changed) break;
        usleep(200000); /* bounded asynchronous shader warm-up */
    }
    unsigned bad = vtf_judge(readback, draw);
    report_capture(name, draw, bad);
    if (saved) memcpy(saved, readback, VTF_W * VTF_H * sizeof(u32));
    return bad;
}

int main(void)
{
#ifdef VTF_RGBA8_ONLY
    printf("VTF_BEGIN format=RGBA8 observation-only texture=4x4 local pitch=64 unit=0 lod=0 wrap=repeat\n");
#else
    printf("VTF_BEGIN format=RGBA32F texture=4x4 local pitch=64 unit=0 lod=0 wrap=repeat\n");
#endif
    fflush(stdout);
    check_cpu_judge();
    void *host = memalign(1024 * 1024, HOST_SIZE);
    if (!host || !init_screen(host, HOST_SIZE)) fatal("initialization");
    CellGcmContextData *ctx = CELL_GCM_CURRENT;
    display_buffer display[2];
    if (!make_buffer(&display[0], 0) || !make_buffer(&display[1], 1)) fatal("display buffer");
    if (cellGcmSetFlip(ctx, 1) == 0) { cellGcmFlush(ctx); cellGcmSetWaitFlip(ctx); }
    set_rt_surface(ctx, display[0].offset, disp_depth_offset, display_pitch, display_w, display_h);
    wait_rsx_idle(ctx);
    readback_dma = (volatile u32 *)((char *)host + HOST_SIZE - VTF_W * VTF_H * 4);
    if (cellGcmAddressToOffset((void *)readback_dma, &readback_offset)) fatal("readback offset");
    void *rt = local_align(64, VTF_W * VTF_H * 4);
    void *depth = local_align(64, VTF_W * VTF_H * 4);
    u32 depth_offset;
    if (cellGcmAddressToOffset(rt, &rt_offset) || cellGcmAddressToOffset(depth, &depth_offset))
        fatal("render target offset");
    set_rt_surface(ctx, rt_offset, depth_offset, VTF_W * 4, VTF_W, VTF_H);
    set_draw_env(ctx, VTF_W, VTF_H);
    /* Distinct vertex storage per draw keeps the explicit-height control
     * independent of in-place vertex upload caching. Texture storage stays
     * the SAME allocation for both draws, which is the update under test. */
    for (int frame = 0; frame < 2; ++frame) {
        vertex_frames[frame] = local_align(128, VERTICES * sizeof(vertex_t));
        if (cellGcmAddressToOffset(vertex_frames[frame], &vertex_frame_offsets[frame]))
            fatal("vertex offset");
    }
    texture_data = local_align(128, 4 * 64);
    if (cellGcmAddressToOffset(texture_data, &texture_offset))
        fatal("vertex/texture offset");
    fetch_vp = (CGprogram)vtf_fetch_vpo;
    explicit_vp = (CGprogram)vtf_explicit_vpo;
    zero_vp = (CGprogram)vtf_zero_vpo;
    cellGcmCgInitProgram(fetch_vp); cellGcmCgInitProgram(explicit_vp); cellGcmCgInitProgram(zero_vp);
    assert_parameter(fetch_vp, "heightMap", CG_SAMPLER2D, CG_TEXUNIT0);
    assert_parameter(fetch_vp, "in_position", CG_FLOAT2, CG_ATTR0);
    assert_parameter(fetch_vp, "in_uv", CG_FLOAT2, CG_ATTR8);
    assert_parameter(explicit_vp, "in_position", CG_FLOAT2, CG_ATTR0);
    assert_parameter(explicit_vp, "in_height", CG_FLOAT, CG_ATTR9);
    assert_parameter(zero_vp, "in_position", CG_FLOAT2, CG_ATTR0);
    CGprogram fp = (CGprogram)vtf_solid_fpo;
    cellGcmCgInitProgram(fp);
    void *fp_code = NULL; u32 fp_size = 0, fp_offset = 0;
    cellGcmCgGetUCode(fp, &fp_code, &fp_size);
    if (!fp_code || !fp_size) fatal("empty FP code");
    void *fp_local = local_align(64, fp_size);
    memcpy(fp_local, fp_code, fp_size);
    if (cellGcmAddressToOffset(fp_local, &fp_offset)) fatal("FP offset");
    cellGcmSetFragmentProgram(ctx, fp, fp_offset);
    __asm__ volatile("sync" ::: "memory");
#ifdef VTF_RGBA8_ONLY
    /* Separate process: an unsupported texture must not poison the positive
     * run. Exit zero means observation completed, never format approval. */
    printf("VTF_RGBA8_BEGIN\n"); fflush(stdout);
    unsigned bad = draw_case(ctx, fetch_vp, "rgba8", 0, 1, NULL, 0);
    printf("VTF_RGBA8_OBSERVED bad_pixels=%u (no support verdict)\n", bad);
#else
    static u32 twin[VTF_W * VTF_H], first[VTF_W * VTF_H];
    volatile unsigned failures = 0;
    for (int draw = 0; draw < 2; ++draw) {
        failures += draw_case(ctx, explicit_vp, "explicit", draw, 0, twin, 0) != 0;
        CGprogram positive = fetch_vp;
#ifdef VTF_FORCE_ZERO
        positive = zero_vp;
#endif
        failures += draw_case(ctx, positive, "rgba32f", draw, 0, NULL, 0) != 0;
        failures += memcmp(twin, readback, sizeof(twin)) != 0;
        if (!draw) memcpy(first, readback, sizeof(first));
        else if (memcmp(first, readback, sizeof(first)) == 0) {
            printf("VTF_STALE_DATA\n"); ++failures;
        }
    }
    unsigned skipped_bad = draw_case(ctx, fetch_vp, "skipped_bind", 0, 0, NULL, 1);
    for (int y = 0; y < VTF_H; ++y)
        for (int x = 0; x < VTF_W; ++x)
            if (readback[y * VTF_W + x] != vtf_expected_pixel(x, y, 0, 1))
                ++failures;
    if (!skipped_bad) ++failures;
    else printf("VTF_SKIPPED_BIND_REJECTED bad_pixels=%u\n", skipped_bad);
    unsigned zero_bad = draw_case(ctx, zero_vp, "forced_zero", 0, 0, NULL, 0);
    /* Require the control to render the zero geometry correctly, not merely
     * fail for an unrelated GPU/clear/no-draw problem. */
    for (int y = 0; y < VTF_H; ++y)
        for (int x = 0; x < VTF_W; ++x)
            if (readback[y * VTF_W + x] != vtf_expected_pixel(x, y, 0, 1))
                ++failures;
    if (!zero_bad) ++failures;
    else printf("VTF_ZERO_REJECTED bad_pixels=%u\n", zero_bad);
    printf("%s failures=%u\n", failures ? "VTF_READBACK_FAIL" : "VTF_READBACK_OK", failures);
    fflush(stdout);
    if (failures) return 1;
#endif
    wait_rsx_idle(ctx);
    fflush(stdout);
    return 0;
}
