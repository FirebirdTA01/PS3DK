/* hello-edge-geomtool - a model cut into parts for the SPU with libedgegeomtool.
 *
 * The model is a ring with ripples, as a tool would read it from a file: floats, a
 * list of triangles, four matrices and weights for each vertex, and one blend shape.
 * The library puts equal vertexes together, cuts the model into parts that fit into
 * local store, brings their triangles into a good order and packs all data.  Then an
 * SPU unpacks, blends, skins and culls the parts with libedgegeom.  A real tool does
 * the first half on a computer: the library is the same there.
 *
 * The first part is a test.  Each pose is drawn three times into a picture of 320x240:
 * with vertexes that the PPU calculates from the floats, with the parts and the back
 * faces dropped by the RSX, and with the parts and culling by the SPU.  The last two
 * must be equal.  The first one can differ a little, as the packed normals are not
 * exact.  The SPU also checks that the sizes that the library calculated for its
 * buffers are enough.  Then the ring moves on the screen for some seconds.
 *
 * Expected: "hello-edge-geomtool: PASS", then a coloured ring with ripples that
 * bends and has a bulge that grows and shrinks, on a dark background. */
#include <algorithm>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>

#include <cell/gcm.h>
#include <cell/sysutil.h>
#include <Cg/cg.h>
#include <edge/libedgegeomtool/libedgegeomtool_wrap.h>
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

enum { HOST = 16 << 20, COMMANDS = 1 << 20, WIDTH = 320, HEIGHT = 240, POSES = 12, FRAMES = 480, LABEL = 80 };
enum { AROUND = 192, ACROSS = 80, VERTEXES = (AROUND + 1) * (ACROSS + 1), TRIANGLES = AROUND * ACROSS * 2, BONES = 3 };
enum { FLOATS = 6, OUTPUT = 1 << 20, BACKGROUND = 0x181820 };

struct Matrix { float m[16]; };     // rows

struct Vertex {                     // of the first picture
    float position[3];
    uint32_t normal;                // X11Y11Z10N
};

static float vertexes[VERTEXES][FLOATS], deltas[VERTEXES][3], weights[VERTEXES][4];
static int32_t matrix_of[VERTEXES][4];
static float bones[BONES][12] __attribute__((aligned(128)));
static EdgeGeomBlendShapeInfo shapes[64] __attribute__((aligned(128)));
static Part parts[64] __attribute__((aligned(128)));
static EdgeGeomSegment *segments;
static uint32_t segment_count;
static Job job;
static EdgeGeomOutputBufferInfo buffers;
static uint8_t *memory;             // the part of HOST after the commands
static Vertex *plain;               // in the memory that the RSX reads
static uint16_t *plain_indexes;
static volatile bool leave;

static uint32_t address(const volatile void *p) { return uint32_t(uintptr_t(p)); }
static uint32_t offset_of(const void *p)
{
    uint32_t offset;
    cellGcmAddressToOffset(p, &offset);
    return offset;
}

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
    const auto bits = [](float x, float scale) { return int(floorf(x * scale + 0.5f)); };
    return uint32_t(bits(n[2], 511) & 1023) << 22 | uint32_t(bits(n[1], 1023) & 2047) << 11 | uint32_t(bits(n[0], 1023) & 2047);
}

// ---- The model ----------------------------------------------------------------

static void surface(float a, float b, float *p)
{
    const float r = 0.5f + 0.05f * sinf(9.0f * a) * sinf(5.0f * b), wide = 1.4f + r * cosf(b);
    p[0] = wide * cosf(a);
    p[1] = wide * sinf(a);
    p[2] = r * sinf(b);
}

static std::vector<uint32_t> make_source()
{
    const float step_a = 2.0f * float(M_PI) / AROUND, step_b = 2.0f * float(M_PI) / ACROSS;
    for (int i = 0, v = 0; i <= AROUND; ++i)
        for (int k = 0; k <= ACROSS; ++k, ++v) {
            // The last row and column are the first ones again, with the same numbers.
            const float a = float(i % AROUND) * step_a, b = float(k % ACROSS) * step_b, e = 0.001f;
            float *const p = vertexes[v], *const n = p + 3, u[3], w[3];
            surface(a, b, p);
            surface(a + e, b, u);
            surface(a, b + e, w);
            for (int c = 0; c < 3; ++c) u[c] -= p[c], w[c] -= p[c];
            n[0] = u[1] * w[2] - u[2] * w[1];
            n[1] = u[2] * w[0] - u[0] * w[2];
            n[2] = u[0] * w[1] - u[1] * w[0];
            const float l = 1.0f / sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
            for (int c = 0; c < 3; ++c) n[c] *= l;

            const float from = fabsf(a - float(M_PI)) / 0.6f, bulge = from < 1.0f ? 0.35f * (1.0f + cosf(from * float(M_PI))) : 0.0f;
            for (int c = 0; c < 3; ++c) deltas[v][c] = bulge * n[c];

            // Between the left, the middle and the right bone.
            const float x = fminf(fmaxf(p[0] + 1.0f, 0.0f), 1.9999f);
            const int low = int(x);
            matrix_of[v][0] = low;
            matrix_of[v][1] = low + 1;
            matrix_of[v][2] = matrix_of[v][3] = -1;
            weights[v][0] = 1.0f - (x - float(low));
            weights[v][1] = x - float(low);
        }
    std::vector<uint32_t> triangles;
    for (uint32_t i = 0; i < AROUND; ++i)
        for (uint32_t k = 0; k < ACROSS; ++k) {
            const uint32_t a = i * (ACROSS + 1) + k, b = a + ACROSS + 1;
            const uint32_t two[6] = { a, b, a + 1, a + 1, b, b + 1 };       // front faces: counter-clockwise
            triangles.insert(triangles.end(), two, two + 6);
        }
    return triangles;
}

static bool make_parts(std::vector<uint32_t> triangles)
{
    std::vector<int32_t> materials(TRIANGLES);
    for (int i = 0; i < TRIANGLES; ++i) materials[size_t(i)] = i / (TRIANGLES / 3);
    uint16_t starts[] = { 0, 3 }, delta_starts[] = { 0 };
    EdgeGeomAttributeId ids[] = { EDGE_GEOM_ATTRIBUTE_ID_POSITION, EDGE_GEOM_ATTRIBUTE_ID_NORMAL };
    EdgeGeomScene scene = {};
    scene.m_numTriangles = TRIANGLES;
    scene.m_triangles = triangles.data();
    scene.m_materialIdPerTriangle = materials.data();
    scene.m_numVertexes = VERTEXES;
    scene.m_numFloatsPerVertex = FLOATS;
    scene.m_vertexes = vertexes[0];
    scene.m_numVertexAttributes = 2;
    scene.m_vertexAttributeIndexes = starts;
    scene.m_vertexAttributeIds = ids;
    scene.m_numBlendShapes = 1;
    scene.m_numFloatsPerDelta = 3;
    scene.m_vertexDeltas = deltas[0];
    scene.m_numBlendedAttributes = 1;
    scene.m_blendedAttributeIndexes = delta_starts;
    scene.m_blendedAttributeIds = ids;
    scene.m_matrixIndexesPerVertex = matrix_of[0];
    scene.m_skinningWeightsPerVertex = weights[0];

    EdgeGeomSpuVertexFormat input = {}, delta = {};
    input.m_numAttributes = 2;
    input.m_vertexStride = 15;
    input.m_attributeDefinition[0] = { kSpuAttr_F32, 3, ids[0], 0, {}, {} };
    input.m_attributeDefinition[1] = { kSpuAttr_UnitVector, 3, ids[1], 12, {}, {} };
    delta.m_numAttributes = 1;
    delta.m_vertexStride = 6;
    delta.m_attributeDefinition[0] = { kSpuAttr_F16, 3, ids[0], 0, {}, {} };
    EdgeGeomRsxVertexFormat output = {};
    output.m_numAttributes = 2;
    output.m_vertexStride = sizeof(Vertex);
    output.m_attributeDefinition[0] = { kRsxAttr_F32, 3, ids[0], 0 };
    output.m_attributeDefinition[1] = { kRsxAttr_X11Y11Z10N, 1, ids[1], 12 };
    EdgeGeomSegmentFormat format = {};
    format.m_spuInputVertexFormats[0] = &input;
    format.m_spuInputVertexDeltaFormat = &delta;
    format.m_spuOutputVertexFormat = &output;
    format.m_skinType = kSkinNoScaling;
    format.m_indexesType = kIndexesCompressedTriangleListCCW;
    format.m_skinMatrixFormat = kMatrix3x4RowMajor;

    const uint64_t start = sys_time_get_system_time();
    const uint32_t removed = edgeGeomMergeIdenticalVertexes(scene);
    edgeGeomPartitionSceneIntoSegments(scene, format, &segments, &segment_count);
    const double seconds = double(sys_time_get_system_time() - start) / 1e6;
    if (segment_count > sizeof parts / sizeof parts[0]) return false;

    uint32_t bytes = 0, all_vertexes = 0;
    for (uint32_t i = 0; i < segment_count; ++i) {
        const EdgeGeomSegment &g = segments[i];
        Part &p = parts[i];
        p.config = { address(g.m_spuConfigInfo), 16 };
        p.output_format = { address(g.m_spuOutputStreamDescription), g.m_spuOutputStreamDescriptionSize };
        p.input_format = { address(g.m_spuInputStreamDescriptions[0]), g.m_spuInputStreamDescriptionSizes[0] };
        p.indexes = { address(g.m_indexes), uint32_t(g.m_indexesSizes[0] + g.m_indexesSizes[1]) };
        p.vertexes = { address(g.m_spuVertexes[0]), uint32_t(g.m_spuVertexesSizes[0] + g.m_spuVertexesSizes[1] + g.m_spuVertexesSizes[2]) };
        p.weights = { address(g.m_skinIndexesAndWeights), uint32_t(g.m_skinIndexesAndWeightsSizes[0] + g.m_skinIndexesAndWeightsSizes[1]) };
        for (int k = 0; k < 2; ++k) p.matrices[k] = { address(bones) + g.m_skinMatricesByteOffsets[k], g.m_skinMatricesSizes[k] };
        p.io_size = g.m_ioBufferSize;
        p.scratch_size = 16 * g.m_scratchSize;
        if (g.m_blendShapes[0]) {
            shapes[i].dmaTag = uint64_t(g.m_blendShapeSizes[0]) << 32 | address(g.m_blendShapes[0]);
            p.shapes = address(&shapes[i]);
            p.shape_count = 1;
        }
        all_vertexes += reinterpret_cast<const EdgeGeomSpuConfigInfo *>(g.m_spuConfigInfo)->numVertexes;
        bytes += p.indexes.size + p.vertexes.size + p.weights.size + g.m_blendShapeSizes[0];
    }
    const uint32_t floats = TRIANGLES * 6 + (VERTEXES - removed) * (FLOATS * 4 + 12 + 32);
    printf("  %d triangles: %u of %d vertexes were there twice, %u parts with %u vertexes, %u KB instead of %u KB, in %.1f seconds\n", TRIANGLES,
           unsigned(removed), VERTEXES, unsigned(segment_count), unsigned(all_vertexes), unsigned(bytes / 1024), unsigned(floats / 1024), seconds);
    return true;
}

// The same as the SPU, from the source.
static void calculate_plain(float alpha)
{
    for (int v = 0; v < VERTEXES; ++v) {
        float p[3] = {}, n[3] = {}, x[3];
        for (int c = 0; c < 3; ++c) x[c] = vertexes[v][c] + alpha * deltas[v][c];
        for (int k = 0; k < 2; ++k) {
            const float w = weights[v][k], *const b = bones[matrix_of[v][k]], *const from = vertexes[v] + 3;
            for (int r = 0; r < 3; ++r) {
                const float *const row = b + 4 * r;
                p[r] += w * (row[0] * x[0] + row[1] * x[1] + row[2] * x[2] + row[3]);
                n[r] += w * (row[0] * from[0] + row[1] * from[1] + row[2] * from[2]);
            }
        }
        plain[v] = { { p[0], p[1], p[2] }, pack_normal(n) };
    }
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
    fragment_offset = offset_of(config.localAddress);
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
    cellGcmSetClearColor(ctx, 0xff000000 | BACKGROUND);
    cellGcmSetClearDepthStencil(ctx, 0xffffff00);
    cellGcmSetClearSurface(ctx, CELL_GCM_CLEAR_Z | CELL_GCM_CLEAR_S | CELL_GCM_CLEAR_R | CELL_GCM_CLEAR_G | CELL_GCM_CLEAR_B | CELL_GCM_CLEAR_A);
}

static void set_state(CellGcmContextData *ctx, const Matrix &camera, bool rsx_culling)
{
    cellGcmSetVertexProgram(ctx, vertex_program, vertex_code);
    cellGcmSetVertexProgramParameter(ctx, view_projection, camera.m);
    cellGcmSetFragmentProgram(ctx, fragment_program, fragment_offset);
    cellGcmSetFrontFace(ctx, CELL_GCM_CCW);
    cellGcmSetCullFace(ctx, CELL_GCM_BACK);
    cellGcmSetCullFaceEnable(ctx, rsx_culling ? CELL_GCM_TRUE : CELL_GCM_FALSE);
}

static void draw_plain(CellGcmContextData *ctx, const Matrix &camera)
{
    set_state(ctx, camera, true);
    cellGcmSetInvalidateVertexCache(ctx);
    cellGcmSetVertexDataArray(ctx, 0, 0, sizeof(Vertex), 3, CELL_GCM_VERTEX_F, CELL_GCM_LOCATION_MAIN, offset_of(plain));
    cellGcmSetVertexDataArray(ctx, 2, 0, sizeof(Vertex), 1, CELL_GCM_VERTEX_CMP, CELL_GCM_LOCATION_MAIN, offset_of(plain) + 12);
    cellGcmSetDrawIndexArray(ctx, CELL_GCM_PRIMITIVE_TRIANGLES, TRIANGLES * 3, CELL_GCM_DRAW_INDEX_ARRAY_TYPE_16, CELL_GCM_LOCATION_MAIN,
                             offset_of(plain_indexes));
}

// Leaves room for the commands of the SPU.  At its start and at each multiple of 128
// bytes is a jump to itself, so that the RSX does not go on too early.
static uint32_t words_of(uint32_t part)
{
    return reinterpret_cast<const EdgeGeomSpuConfigInfo *>(segments[part].m_spuConfigInfo)->commandBufferHoleSize * 4u;
}

static void make_hole(CellGcmContextData *ctx, uint32_t part)
{
    const uint32_t words = words_of(part);
    while (address(ctx->current) & 15)
        *ctx->current++ = 0;
    uint32_t *const hole = ctx->current;
    const uint32_t offset = offset_of(hole);
    for (uint32_t i = 0; i < words; ++i)
        hole[i] = i == 0 || !(address(hole + i) & 127) ? 0x20000000 | (offset + i * 4) : 0;
    ctx->current += words;
    parts[part].hole = address(hole);
}

static bool draw_parts(CellGcmContextData *ctx, const Matrix &camera, float alpha, uint32_t culling, bool rsx_culling)
{
    memcpy(job.viewport.viewProjectionMatrix, camera.m, sizeof camera.m);
    const Matrix world = move(0, 0, 0);
    memcpy(job.world.matrixData, world.m, sizeof job.world.matrixData);
    for (EdgeGeomBlendShapeInfo &s : shapes) s.alpha = alpha;
    job.parts = address(parts);
    job.part_count = segment_count;
    job.output = address(&buffers);
    job.culling = culling;
    job.failed = 1;
    job.triangles_left = 0;

    // Room for all of them at once.  If the command buffer started again between two
    // holes, the PPU would wait for the RSX, and that for an SPU that does not run yet.
    uint32_t words = 1024;
    for (uint32_t i = 0; i < segment_count; ++i) words += words_of(i) + 4;
    cellGcmReserveMethodSize(ctx, words);
    set_state(ctx, camera, rsx_culling);
    for (uint32_t i = 0; i < segment_count; ++i) make_hole(ctx, i);
    __asm__ volatile("sync");

    int rc = sys_spu_thread_group_start(group), cause, status;
    cellGcmFlush(ctx);
    if (rc == CELL_OK)
        rc = sys_spu_thread_group_join(group, &cause, &status);
    if (rc == CELL_OK && !job.failed)
        return true;
    for (uint32_t i = segment_count; i-- > 0;)      // or the RSX would wait for ever
        for (uint32_t k = words_of(i); k-- > 0;)
            reinterpret_cast<volatile uint32_t *>(uintptr_t(parts[i].hole))[k] = 0;
    printf("  SPU: %#x\n", rc);
    return false;
}

static Matrix set_bones(float t)
{
    // The left and the right bone bend away from the middle one.
    for (int b = 0; b < BONES; ++b) {
        const float side = float(b - 1);
        const Matrix m = turn_y(0.6f * side * sinf(t)) * turn_x(0.5f * side * cosf(0.7f * t));
        memcpy(bones[b], m.m, sizeof bones[b]);
    }
    return move(0, 0, -6) * turn_x(-0.8f) * turn_z(0.5f * t);
}

static float bulge(float t) { return 0.5f - 0.5f * cosf(1.7f * t); }

// ---- The test -------------------------------------------------------------------

static void set_output(uint8_t *at, uint32_t bytes)
{
    memset(&buffers, 0, sizeof buffers);
    EdgeGeomSharedBufferInfo &shared = buffers.sharedInfo;
    shared.startEa = address(at);
    shared.endEa = shared.startEa + bytes;
    shared.locationId = CELL_GCM_LOCATION_MAIN;
    shared.startOffset = offset_of(at);
}

static bool test(CellGcmContextData *ctx, uint32_t local)
{
    enum { PICTURES = 3, PIXELS = WIDTH * HEIGHT };
    uint32_t *const picture = reinterpret_cast<uint32_t *>(memory);
    const Target target = { local, local + PIXELS * 4, WIDTH * 4, WIDTH, HEIGHT };
    set_output(memory + PICTURES * PIXELS * 4, 2 * OUTPUT);

    uint32_t different = 0, other = 0, covered = 0, left = 0;
    bool ok = true;
    // Pose -1 is not counted, and comes again until all passes show something:
    // RPCS3 leaves out draws while it compiles their shaders.
    int rounds = 0;
    for (int pose = -1; pose < POSES && ok; ++pose) {
        const float t = 0.7f * float(pose), alpha = bulge(t);
        const Matrix camera = perspective(4.0f / 3.0f) * set_bones(t);
        calculate_plain(alpha);
        buffers.sharedInfo.currentEa = buffers.sharedInfo.startEa;
        if (pose == 0) memset(job.ticks, 0, sizeof job.ticks);
        for (int pass = 0; pass < PICTURES && ok; ++pass) {
            set_target(ctx, target);
            if (pass == 0) draw_plain(ctx, camera);
            else ok = draw_parts(ctx, camera, alpha, pass == 1 ? EDGE_GEOM_CULL_NONE : EDGE_GEOM_CULL_BACKFACES_AND_FRUSTUM, pass == 1);
            cellGcmSetTransferImage(ctx, CELL_GCM_TRANSFER_LOCAL_TO_MAIN, offset_of(picture + pass * PIXELS), WIDTH * 4, 0, 0, local, WIDTH * 4,
                                    0, 0, WIDTH, HEIGHT, 4);
        }
        cellGcmFinish(ctx, uint32_t(pose) + 2);      // also waits for the copies
        if (pose < 0) {
            bool all = true;
            for (int pass = 0; pass < PICTURES; ++pass)
                all &= std::any_of(picture + pass * PIXELS, picture + (pass + 1) * PIXELS, [](uint32_t c) { return (c & 0xffffff) != BACKGROUND; });
            if (++rounds < 200 && !all)
                --pose;
            continue;
        }
        left += job.triangles_left;
        for (int i = 0; i < PIXELS; ++i) {
            const uint32_t a = picture[i] & 0xffffff, b = picture[i + PIXELS] & 0xffffff, c = picture[i + 2 * PIXELS] & 0xffffff;
            different += b != c;
            covered += a != BACKGROUND;
            bool far = false;
            for (int shift = 0; shift < 24; shift += 8) far |= abs(int(a >> shift & 255) - int(b >> shift & 255)) > 8;
            other += far;
        }
    }
    // Of the pixels at the border some can be covered in one picture only.
    ok = ok && different == 0 && job.written_behind == 0 && other < covered / 200 && covered > POSES * 5000 && left < uint32_t(POSES * TRIANGLES * 2 / 3);
    printf("  %d poses: %u of %u pixels differ between the RSX and the SPU culling, %u from the source\n", POSES, unsigned(different),
           unsigned(covered), unsigned(other));
    printf("  %u of %u triangles left, %u parts wrote behind their memory, commands used %u%% of their room\n", unsigned(left),
           unsigned(POSES * TRIANGLES), unsigned(job.written_behind), unsigned(job.most_commands));
    if (rounds > 1)
        printf("  the first %d rounds had no picture (shaders of an emulator)\n", rounds - 1);
    // Two passes for each pose; only the second one drops triangles.
    const double micro = 1e6 / double(sys_time_get_timebase_frequency()) / (2 * POSES);
    const uint32_t *const s = job.ticks;
    printf("  microseconds for the model: unpack %.0f, blend %.0f, skin %.0f, indexes and culling %.0f, output %.0f, all %.0f\n", s[UNPACK] * micro,
           s[BLEND] * micro, s[SKIN] * micro, s[CULL] * micro, s[PACK] * micro, s[ALL] * micro);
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
    memset(&buffers, 0, sizeof buffers);
    EdgeGeomRingBufferInfo &info = buffers.ringInfo[0];
    info.startEa = info.currentEa = address(memory);
    info.endEa = info.startEa + 3 * OUTPUT;
    info.locationId = CELL_GCM_LOCATION_MAIN;
    info.startOffset = offset_of(memory);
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
        const float t = float(frame) / 60.0f;
        const Matrix camera = perspective(float(size.width) / float(size.height)) * set_bones(t);
        ok = draw_parts(ctx, camera, bulge(t), EDGE_GEOM_CULL_BACKFACES_AND_FRUSTUM, false);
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
    printf("hello-edge-geomtool: a model in parts for the SPU\n");
    const std::vector<uint32_t> triangles = make_source();
    if (!make_parts(triangles)) {
        printf("hello-edge-geomtool: FAIL (too many parts)\n");
        return 1;
    }
    sys_addr_t host;
    if (gcm_host_buffer_alloc(HOST, &host) != CELL_OK || cellGcmInit(COMMANDS, HOST, reinterpret_cast<void *>(uintptr_t(host))) != 0) {
        printf("hello-edge-geomtool: FAIL (no RSX)\n");
        return 1;
    }
    CellGcmContextData *const ctx = gCellGcmCurrentContext;
    plain = reinterpret_cast<Vertex *>(uintptr_t(host) + 2 * COMMANDS);
    plain_indexes = reinterpret_cast<uint16_t *>(uintptr_t(host) + 3 * COMMANDS);
    memory = reinterpret_cast<uint8_t *>(uintptr_t(host)) + 4 * COMMANDS;
    std::copy(triangles.begin(), triangles.end(), plain_indexes);
    cellSysutilRegisterCallback(0, on_event, nullptr);
    load_shaders();
    const int rc = make_group();
    if (rc != CELL_OK) {
        printf("  SPU thread group: %#x\nhello-edge-geomtool: FAIL\n", rc);
        return 1;
    }

    CellGcmConfig config;
    cellGcmGetConfiguration(&config);
    const uint32_t local = offset_of(static_cast<uint8_t *>(config.localAddress) + 0x100000);
    const bool ok = test(ctx, local);
    printf("hello-edge-geomtool: %s\n", ok ? "PASS" : "FAIL");
    const bool shown = ok && show(ctx, local);
    sys_spu_thread_group_destroy(group);
    sys_spu_image_close(&image);
    for (uint32_t i = 0; i < segment_count; ++i) edgeGeomFreeSegmentData(segments[i]);
    edgeGeomFree(segments);
    printf("hello-edge-geomtool: %s\n", shown ? "done" : "the picture was not shown");
    return shown ? 0 : 1;
}
