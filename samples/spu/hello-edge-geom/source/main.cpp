/* hello-edge-geom - a model that bends, skinned and culled on an SPU (libedgegeom).
 *
 * For each frame the SPU fetches the vertexes of a capsule, moves them with three
 * bones, drops the triangles that cannot be seen and puts the rest into main
 * memory.  It also writes the commands that draw them: the RSX waits at a hole in
 * the command buffer until they are there.
 *
 * The first part is a test.  Each pose is drawn twice into a picture of 320x240:
 * all triangles with the back faces dropped by the RSX, and those that the SPU
 * left with no culling by the RSX.  The first time the SPU reads and writes the
 * vertexes by a description of their format, the second time with functions of
 * the program.  The pictures must be equal, and the vertexes must be what the PPU
 * calculates.  Then the capsule bends on the screen for some
 * seconds.
 *
 * Expected: "hello-edge-geom: PASS", then a coloured capsule that turns and bends
 * on a dark background. */
#include <algorithm>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <cell/gcm.h>
#include <cell/sysutil.h>
#include <Cg/cg.h>
#include <sys/process.h>
#include <sys/spu_image.h>
#include <sys/spu_initialize.h>
#include <sys/spu_thread.h>
#include <sys/spu_thread_group.h>
#include <sys/sys_time.h>
#include <sys/timer.h>
#include <sysutil/video.h>

#include "../../../gcm/common/gcm_host_buffer.h"
#include "job.h"
#include "light_f_fpo.h"
#include "light_v_vpo.h"
#include "spu_geom_bin.h"

SYS_PROCESS_PARAM(1001, 0x10000);

enum { HOST = 8 << 20, COMMANDS = 1 << 20, WIDTH = 320, HEIGHT = 240, POSES = 12, FRAMES = 480, LABEL = 80 };
enum { OUTPUT = (INDEXES * 2 + VERTEXES * 16 + 255) & ~127 };

struct Matrix { float m[16]; };     // rows

static Vertex vertexes[VERTEXES] __attribute__((aligned(128)));
static uint16_t indexes[INDEXES] __attribute__((aligned(128)));
static uint8_t influences[VERTEXES][8] __attribute__((aligned(128)));
static Job job;
static EdgeGeomOutputBufferInfo buffers;
static uint8_t *memory;             // the part of HOST after the commands
static volatile bool leave;

static uint32_t address(const volatile void *p) { return uint32_t(uintptr_t(p)); }

static Matrix operator*(const Matrix &a, const Matrix &b)
{
    Matrix r;
    for (int i = 0; i < 16; ++i) {
        r.m[i] = 0.0f;
        for (int k = 0; k < 4; ++k)
            r.m[i] += a.m[i / 4 * 4 + k] * b.m[k * 4 + i % 4];
    }
    return r;
}

static Matrix turn_x(float a) { return { { 1, 0, 0, 0,  0, cosf(a), -sinf(a), 0,  0, sinf(a), cosf(a), 0,  0, 0, 0, 1 } }; }
static Matrix turn_y(float a) { return { { cosf(a), 0, sinf(a), 0,  0, 1, 0, 0,  -sinf(a), 0, cosf(a), 0,  0, 0, 0, 1 } }; }
static Matrix turn_z(float a) { return { { cosf(a), -sinf(a), 0, 0,  sinf(a), cosf(a), 0, 0,  0, 0, 1, 0,  0, 0, 0, 1 } }; }
static Matrix move(float x, float y, float z) { return { { 1, 0, 0, x,  0, 1, 0, y,  0, 0, 1, z,  0, 0, 0, 1 } }; }
static Matrix perspective(float aspect)
{
    const float f = 1.8f, n = 0.5f, e = 50.0f;
    return { { f / aspect, 0, 0, 0,  0, f, 0, 0,  0, 0, (e + n) / (n - e), 2 * e * n / (n - e),  0, 0, -1, 0 } };
}

static uint32_t pack_normal(const float *n)
{
    const auto part = [](float x, float scale) { return int(floorf(x * scale + 0.5f)); };
    return uint32_t(part(n[2], 511) & 1023) << 22 | uint32_t(part(n[1], 1023) & 2047) << 11 | uint32_t(part(n[0], 1023) & 2047);
}

static void make_model()
{
    for (int r = 0, v = 0; r <= RINGS; ++r)
        for (int s = 0; s <= SEGMENTS; ++s, ++v) {
            const float a = float(r) / RINGS * float(M_PI), b = float(s) / SEGMENTS * 2.0f * float(M_PI);
            const float n[3] = { sinf(a) * cosf(b), cosf(a), sinf(a) * sinf(b) };
            const float y = n[1] * 0.5f + (r < RINGS / 3 ? 1.5f : r > RINGS * 2 / 3 ? -1.5f : 1.5f - 3.0f * float(r - RINGS / 3) / (RINGS / 3));
            vertexes[v] = { { n[0] * 0.5f, y, n[2] * 0.5f }, pack_normal(n) };
            // Between the lower, the middle and the upper bone.
            const float at = y < -1.5f ? 0.0f : y > 1.5f ? 2.0f : (y + 1.5f) / 1.5f;
            const int low = at < 1.0f ? 0 : 1, weight = int(255.0f * (at - float(low)) + 0.5f);
            influences[v][0] = uint8_t(255 - weight);
            influences[v][1] = uint8_t(low);
            influences[v][2] = uint8_t(weight);
            influences[v][3] = uint8_t(low + 1);
        }
    uint16_t *i = indexes;
    for (int r = 0; r < RINGS; ++r)
        for (int s = 0; s < SEGMENTS; ++s) {
            const uint16_t a = uint16_t(r * (SEGMENTS + 1) + s), b = uint16_t(a + SEGMENTS + 1);
            const uint16_t two[6] = { a, uint16_t(a + 1), b, b, uint16_t(a + 1), uint16_t(b + 1) };     // front faces: counter-clockwise
            memcpy(i, two, sizeof two);
            i += 6;
        }
}

static void make_job()
{
    job.config.flagsAndUniformTableCount = EDGE_GEOM_FLAG_INCLUDES_EXTRA_UNIFORM_TABLE | 2;
    job.config.commandBufferHoleSize = HOLE / 16;
    job.config.inputVertexFormatId = job.config.outputVertexFormatId = 255;
    job.config.secondaryInputVertexFormatId = EDGE_GEOM_SPU_VERTEX_FORMAT_EMPTY;
    job.config.indexesFlavorAndSkinningFlavor = EDGE_GEOM_INDEXES_U16_TRIANGLE_LIST_CCW << 4 | EDGE_GEOM_SKIN_NO_SCALING;
    job.config.skinningMatrixFormat = EDGE_GEOM_MATRIX_3x4_ROW_MAJOR;
    job.config.numVertexes = VERTEXES;
    job.config.numIndexes = INDEXES;
    job.config.indexesOffset = 0xffffffff;

    EdgeGeomVertexStreamDescription &head = job.format.head;
    EdgeGeomGenericBlock *const block = head.blocks;
    head.numAttributes = head.numBlocks = 2;
    head.stride = sizeof(Vertex);
    block[0].attributeBlock = { 0, EDGE_GEOM_ATTRIBUTE_FORMAT_F32, 3, EDGE_GEOM_ATTRIBUTE_ID_POSITION, 12, 0, 0, 0 };
    block[1].attributeBlock = { 12, EDGE_GEOM_ATTRIBUTE_FORMAT_X11Y11Z10N, 1, EDGE_GEOM_ATTRIBUTE_ID_NORMAL, 4, 2, 0, 0 };

    job.vertexes = address(vertexes);
    job.indexes = address(indexes);
    job.influences = address(influences);
    job.output = address(&buffers);
}

// ---- SPU ----------------------------------------------------------------------

static sys_spu_image_t image;
static sys_spu_thread_group_t group;

static int make_group()
{
    int rc = sys_spu_initialize(6, 0);
    if (rc != CELL_OK && rc != int(EBUSY))
        return rc;
    rc = sys_spu_image_import(&image, spu_geom_bin, SYS_SPU_IMAGE_PROTECT);
    if (rc != CELL_OK)
        return rc;
    sys_spu_thread_t thread;
    sys_spu_thread_group_attribute_t ga = {};
    ga.nsize = 5;
    ga.name = "geom";
    sys_spu_thread_attribute_t ta = { .name = "geom", .nsize = 5, .option = SPU_THREAD_ATTR_NONE };
    sys_spu_thread_argument_t arg = { uint64_t(uintptr_t(&job)), 0, 0, 0 };
    rc = sys_spu_thread_group_create(&group, 1, 100, &ga);
    return rc == CELL_OK ? sys_spu_thread_initialize(&thread, group, 0, &image, &ta, &arg) : rc;
}

// ---- RSX ----------------------------------------------------------------------

static CGprogram vertex_program, fragment_program;
static void *vertex_code;
static uint32_t fragment_offset;
static CGparameter view_projection;

static void load_shaders()
{
    vertex_program = CGprogram(light_v_vpo);
    fragment_program = CGprogram(light_f_fpo);
    cellGcmCgInitProgram(vertex_program);
    cellGcmCgInitProgram(fragment_program);
    uint32_t size;
    void *code;
    cellGcmCgGetUCode(vertex_program, &vertex_code, &size);
    view_projection = cellGcmCgGetNamedParameter(vertex_program, "view_projection");
    cellGcmCgGetUCode(fragment_program, &code, &size);
    CellGcmConfig config;
    cellGcmGetConfiguration(&config);
    memcpy(config.localAddress, code, size);
    cellGcmAddressToOffset(config.localAddress, &fragment_offset);
}

struct Target {
    uint32_t color, depth, pitch;
    uint16_t width, height;
};

static void set_target(CellGcmContextData *ctx, const Target &t)
{
    CellGcmSurface s = {};
    s.type = CELL_GCM_SURFACE_PITCH;
    s.antialias = CELL_GCM_SURFACE_CENTER_1;
    s.colorFormat = CELL_GCM_SURFACE_X8R8G8B8_O8R8G8B8;
    s.colorTarget = CELL_GCM_SURFACE_TARGET_0;
    s.colorLocation[0] = CELL_GCM_LOCATION_LOCAL;
    s.colorOffset[0] = t.color;
    s.colorPitch[0] = t.pitch;
    s.colorPitch[1] = s.colorPitch[2] = s.colorPitch[3] = 64;
    s.depthFormat = CELL_GCM_SURFACE_Z24S8;
    s.depthLocation = CELL_GCM_LOCATION_LOCAL;
    s.depthOffset = t.depth;
    s.depthPitch = t.pitch;
    s.width = t.width;
    s.height = t.height;
    cellGcmSetSurface(ctx, &s);

    EdgeGeomViewportInfo &v = job.viewport;
    const float w = t.width * 0.5f, h = t.height * 0.5f;
    const float scale[4] = { w, -h, 0.5f, 0 }, offset[4] = { w, h, 0.5f, 0 };
    v.scissorArea[0] = v.scissorArea[1] = 0;
    v.scissorArea[2] = t.width;
    v.scissorArea[3] = t.height;
    v.depthRange[0] = 0;
    v.depthRange[1] = 1;
    memcpy(v.viewportScales, scale, sizeof scale);
    memcpy(v.viewportOffsets, offset, sizeof offset);
    v.sampleFlavor = CELL_GCM_SURFACE_CENTER_1;
    cellGcmSetViewport(ctx, 0, 0, t.width, t.height, 0.0f, 1.0f, scale, offset);
    cellGcmSetScissor(ctx, 0, 0, t.width, t.height);
    cellGcmSetColorMask(ctx, CELL_GCM_COLOR_MASK_R | CELL_GCM_COLOR_MASK_G | CELL_GCM_COLOR_MASK_B | CELL_GCM_COLOR_MASK_A);
    cellGcmSetDepthTestEnable(ctx, CELL_GCM_TRUE);
    cellGcmSetDepthMask(ctx, CELL_GCM_TRUE);
    cellGcmSetDepthFunc(ctx, CELL_GCM_LESS);
    cellGcmSetClearColor(ctx, 0xff181820);
    cellGcmSetClearDepthStencil(ctx, 0xffffff00);
    cellGcmSetClearSurface(ctx, CELL_GCM_CLEAR_Z | CELL_GCM_CLEAR_S | CELL_GCM_CLEAR_R | CELL_GCM_CLEAR_G | CELL_GCM_CLEAR_B | CELL_GCM_CLEAR_A);
}

// Leaves room for the commands of the SPU.  At its start and at each multiple of
// 128 bytes is a jump to itself, so that the RSX does not go on too early.
static volatile uint32_t *make_hole(CellGcmContextData *ctx)
{
    cellGcmReserveMethodSize(ctx, HOLE / 4 + 4);
    while (address(ctx->current) & 15)
        *ctx->current++ = 0;
    uint32_t *const hole = ctx->current;
    uint32_t offset;
    cellGcmAddressToOffset(hole, &offset);
    for (uint32_t i = 0; i < HOLE / 4; ++i)
        hole[i] = i == 0 || !(address(hole + i) & 127) ? 0x20000000 | (offset + i * 4) : 0;
    ctx->current += HOLE / 4;
    job.hole = address(hole);
    return hole;
}

// The whole frame: the SPU works while the RSX already clears the target.
static bool draw(CellGcmContextData *ctx, const Matrix &camera, uint32_t culling, bool rsx_culling)
{
    memcpy(job.viewport.viewProjectionMatrix, camera.m, sizeof camera.m);
    const Matrix world = turn_y(0.0f);
    memcpy(job.world.matrixData, world.m, sizeof job.world.matrixData);
    job.culling = culling;
    job.failed = 1;

    cellGcmSetVertexProgram(ctx, vertex_program, vertex_code);
    cellGcmSetVertexProgramParameter(ctx, view_projection, camera.m);
    cellGcmSetFragmentProgram(ctx, fragment_program, fragment_offset);
    cellGcmSetFrontFace(ctx, CELL_GCM_CCW);
    cellGcmSetCullFace(ctx, CELL_GCM_BACK);
    cellGcmSetCullFaceEnable(ctx, rsx_culling ? CELL_GCM_TRUE : CELL_GCM_FALSE);
    volatile uint32_t *const hole = make_hole(ctx);
    __asm__ volatile("sync");

    int rc = sys_spu_thread_group_start(group), cause, status;
    cellGcmFlush(ctx);
    if (rc == CELL_OK)
        rc = sys_spu_thread_group_join(group, &cause, &status);
    if (rc == CELL_OK && !job.failed)
        return true;
    for (uint32_t i = HOLE / 4; i-- > 0;)       // or the RSX would wait for ever
        hole[i] = 0;
    printf("  SPU: %#x\n", rc);
    return false;
}

static Matrix set_bones(float t)
{
    // Each bone turns around its lower end, and the next one goes with it.
    Matrix m = turn_z(0.5f * sinf(t)) * turn_x(0.4f * cosf(1.3f * t));
    for (int b = 0; b < BONES; ++b) {
        const float y = 1.5f * float(b - 1);
        if (b)
            m = m * (move(0, y, 0) * turn_z(0.7f * sinf(t + float(b))) * turn_x(0.5f * cosf(t)) * move(0, -y, 0));
        memcpy(job.bones[b], m.m, sizeof job.bones[b]);
    }
    return move(0, 0, -6) * turn_y(0.9f * t) * turn_x(0.3f);
}

// ---- The test -------------------------------------------------------------------

static float worst_position, worst_normal;

static bool check_vertexes()
{
    const Vertex *const out = reinterpret_cast<const Vertex *>(uintptr_t(job.vertexes_out));
    const auto part = [](uint32_t bits, int shift, int size) {
        return float(int32_t(bits << (32 - shift - size)) >> (32 - size)) / float((1 << (size - 1)) - 1);
    };
    for (int v = 0; v < VERTEXES; ++v) {
        float p[3] = {}, n[3] = {};
        const uint32_t packed = vertexes[v].normal;
        const float normal[3] = { part(packed, 0, 11), part(packed, 11, 11), part(packed, 22, 10) };
        for (int k = 0; k < 4; k += 2) {
            const float weight = influences[v][k] / 255.0f;
            const float *const b = job.bones[influences[v][k + 1]];
            for (int r = 0; r < 3; ++r) {
                const float *const row = b + 4 * r, *const x = vertexes[v].position;
                p[r] += weight * (row[0] * x[0] + row[1] * x[1] + row[2] * x[2] + row[3]);
                n[r] += weight * (row[0] * normal[0] + row[1] * normal[1] + row[2] * normal[2]);
            }
        }
        const uint32_t bits = out[v].normal;
        const float seen[3] = { part(bits, 0, 11), part(bits, 11, 11), part(bits, 22, 10) };
        for (int r = 0; r < 3; ++r) {
            worst_position = fmaxf(worst_position, fabsf(p[r] - out[v].position[r]));
            worst_normal = fmaxf(worst_normal, fabsf(n[r] - seen[r]));
        }
    }
    return worst_position < 1e-5f && worst_normal < 0.003f;
}

static bool test(CellGcmContextData *ctx, uint32_t local)
{
    uint32_t *const picture = reinterpret_cast<uint32_t *>(memory);
    uint8_t *const output = memory + 2 * WIDTH * HEIGHT * 4;
    const Target target = { local, local + WIDTH * HEIGHT * 4, WIDTH * 4, WIDTH, HEIGHT };
    memset(&buffers, 0, sizeof buffers);
    EdgeGeomSharedBufferInfo &shared = buffers.sharedInfo;
    shared.startEa = address(output);
    shared.endEa = shared.startEa + 2 * OUTPUT;
    shared.locationId = CELL_GCM_LOCATION_MAIN;
    cellGcmAddressToOffset(output, &shared.startOffset);

    uint32_t different = 0, covered = 0, left = 0, sum[TICKS] = {};
    bool ok = true;
    // Pose -1 is not counted, and comes again until both passes show something:
    // RPCS3 leaves out draws while it compiles their shaders.
    int rounds = 0;
    for (int pose = -1; pose < POSES && ok; ++pose) {
        const Matrix camera = perspective(4.0f / 3.0f) * set_bones(0.7f * float(pose));
        shared.currentEa = shared.startEa;
        for (int pass = 0; pass < 2 && ok; ++pass) {
            uint32_t copy;
            cellGcmAddressToOffset(picture + pass * WIDTH * HEIGHT, &copy);
            set_target(ctx, target);
            job.own_functions = pass;
            ok = draw(ctx, camera, pass ? EDGE_GEOM_CULL_BACKFACES_AND_FRUSTUM : EDGE_GEOM_CULL_NONE, !pass) && check_vertexes();
            cellGcmSetTransferImage(ctx, CELL_GCM_TRANSFER_LOCAL_TO_MAIN, copy, WIDTH * 4, 0, 0, local, WIDTH * 4, 0, 0, WIDTH, HEIGHT, 4);
        }
        cellGcmFinish(ctx, uint32_t(pose) + 2);      // also waits for the copies
        if (pose < 0) {
            const auto seen = [](const uint32_t *from) {
                return std::any_of(from, from + WIDTH * HEIGHT, [](uint32_t c) { return (c & 0xffffff) != 0x181820; });
            };
            if (++rounds < 200 && !(seen(picture) && seen(picture + WIDTH * HEIGHT)))
                --pose;
            continue;
        }
        left += job.indexes_left / 3;
        for (int i = 0; i < TICKS; ++i)
            sum[i] += job.ticks[i];
        for (int i = 0; i < WIDTH * HEIGHT; ++i) {
            const uint32_t a = picture[i] & 0xffffff, b = picture[i + WIDTH * HEIGHT] & 0xffffff;
            different += a != b;
            covered += a != 0x181820;
        }
    }
    ok = ok && different == 0 && covered > POSES * 3000 && covered < POSES * WIDTH * HEIGHT / 2 && left < POSES * INDEXES / 3 * 2 / 3;
    const double cycles = 3.2e9 / double(sys_time_get_timebase_frequency()) / POSES;
    printf("  %d poses: %u of %u pixels differ, %u of %u triangles left, errors %.1e and %.1e\n", POSES, unsigned(different),
           unsigned(covered), unsigned(left), unsigned(POSES * INDEXES / 3), double(worst_position), double(worst_normal));
    if (rounds > 1)
        printf("  the first %d rounds had no picture (shaders of an emulator)\n", rounds - 1);
    printf("  cycles per vertex: unpack %.1f, skin %.1f, pack %.1f; per triangle: cull %.1f; whole job: %.0f microseconds\n",
           sum[UNPACK] * cycles / VERTEXES, sum[SKIN] * cycles / VERTEXES, sum[PACK] * cycles / VERTEXES,
           sum[CULL] * cycles / (INDEXES / 3), sum[ALL] * cycles / 3200);
    return ok;
}

// ---- The screen -----------------------------------------------------------------

static void on_event(uint64_t status, uint64_t, void *)
{
    if (status == CELL_SYSUTIL_REQUEST_EXITGAME)
        leave = true;
}

static bool show(CellGcmContextData *ctx, uint32_t local)
{
    videoState state;
    videoResolution size;
    videoConfiguration video = {};
    if (videoGetState(0, 0, &state) != 0 || videoGetResolution(state.displayMode.resolution, &size) != 0)
        return false;
    const uint32_t pitch = cellGcmGetTiledPitchSize(size.width * 4), bytes = (pitch * size.height + 0xffff) & ~0xffffu;
    video.resolution = state.displayMode.resolution;
    video.format = VIDEO_BUFFER_FORMAT_XRGB;
    video.pitch = pitch;
    if (videoConfigure(0, &video, nullptr, 0) != 0)
        return false;
    cellGcmSetFlipMode(CELL_GCM_DISPLAY_VSYNC);
    for (uint8_t i = 0; i < 2; ++i)
        cellGcmSetDisplayBuffer(i, local + i * bytes, pitch, size.width, size.height);

    // The output goes into a ring; the RSX writes to a label how far it is.
    uint8_t *const ring = memory;
    memset(&buffers, 0, sizeof buffers);
    EdgeGeomRingBufferInfo &info = buffers.ringInfo[0];
    info.startEa = info.currentEa = address(ring);
    info.endEa = info.startEa + 3 * OUTPUT;
    info.locationId = CELL_GCM_LOCATION_MAIN;
    cellGcmAddressToOffset(ring, &info.startOffset);
    volatile uint32_t *const label = cellGcmGetLabelAddress(LABEL);
    info.rsxLabelEa = address(label);
    *label = info.endEa;

    cellGcmResetFlipStatus();
    cellGcmSetFlip(ctx, 1);
    cellGcmFlush(ctx);
    bool ok = true;
    for (int frame = 0; frame < FRAMES && ok && !leave; ++frame) {
        cellSysutilCheckCallback();
        cellGcmSetWaitFlip(ctx);
        const uint8_t buffer = frame & 1;
        const Target target = { local + buffer * bytes, local + 2 * bytes, pitch, uint16_t(size.width), uint16_t(size.height) };
        set_target(ctx, target);
        const Matrix camera = perspective(float(size.width) / float(size.height)) * set_bones(float(frame) / 60.0f);
        ok = draw(ctx, camera, EDGE_GEOM_CULL_BACKFACES_AND_FRUSTUM, false);
        while (cellGcmGetFlipStatus() != 0)
            sys_timer_usleep(200);
        cellGcmResetFlipStatus();
        cellGcmSetFlip(ctx, buffer);
        cellGcmFlush(ctx);
    }
    cellGcmFinish(ctx, 1000);
    return ok;
}

int main()
{
    printf("hello-edge-geom: skinning and culling on an SPU\n");
    sys_addr_t host;
    if (gcm_host_buffer_alloc(HOST, &host) != CELL_OK || cellGcmInit(COMMANDS, HOST, reinterpret_cast<void *>(uintptr_t(host))) != 0) {
        printf("hello-edge-geom: FAIL (no RSX)\n");
        return 1;
    }
    CellGcmContextData *const ctx = gCellGcmCurrentContext;
    memory = reinterpret_cast<uint8_t *>(uintptr_t(host)) + 2 * COMMANDS;
    cellSysutilRegisterCallback(0, on_event, nullptr);
    load_shaders();
    make_model();
    make_job();
    const int rc = make_group();
    if (rc != CELL_OK) {
        printf("  SPU thread group: %#x\nhello-edge-geom: FAIL\n", rc);
        return 1;
    }

    CellGcmConfig config;
    cellGcmGetConfiguration(&config);
    uint32_t local;
    cellGcmAddressToOffset(static_cast<uint8_t *>(config.localAddress) + 0x100000, &local);
    const bool ok = test(ctx, local);
    printf("hello-edge-geom: %s\n", ok ? "PASS" : "FAIL");
    const bool shown = ok && show(ctx, local);
    sys_spu_thread_group_destroy(group);
    sys_spu_image_close(&image);
    printf("hello-edge-geom: %s\n", shown ? "done" : "the picture was not shown");
    return shown ? 0 : 1;
}
