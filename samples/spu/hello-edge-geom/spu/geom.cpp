// One model: fetch, unpack, skin, drop the triangles that cannot be seen, pack,
// output, and write the commands that draw it into the command buffer.
#include <spu_intrinsics.h>
#include <spu_mfcio.h>
#include <sys/spu_thread.h>

#include <edge/geom/edgegeom.h>
#include <edge/geom/edgegeom_compress.h>
#include <edge/geom/edgegeom_decompress.h>

#include "../source/job.h"

static Job job;
static uint8_t io[64 * 1024] __attribute__((aligned(128)));
static uint8_t scratch[3 * ((VERTEXES + 7) & ~7) * 16] __attribute__((aligned(128)));

static const uint32_t TAG = 3;

static void wait()
{
    mfc_write_tag_mask(1u << TAG);
    mfc_read_tag_status_all();
}

static uint32_t place(uint32_t &end, uint32_t ea, uint32_t size)
{
    const uint32_t at = end;
    size = (size + 15) & ~15u;
    mfc_get(io + at, ea, size, TAG, 0, 0);
    end += size;
    return at;
}

static uint32_t ticks(uint32_t &since)
{
    const uint32_t now = spu_readch(SPU_RdDec), t = since - now;
    since = now;
    return t;
}

// What the description in the job says, as functions.
static uint32_t unpack(EdgeGeomSpuContext *ctx, const void *vertexes, uint32_t count, const void *offsets, uint32_t)
{
    EDGE_GEOM_DECOMPRESS_INIT_GLOBAL_COMMON(ctx, vertexes, count, offsets);
    EDGE_GEOM_DECOMPRESS_INIT_GLOBAL(sizeof(Vertex));
    EDGE_GEOM_DECOMPRESS_INIT_F32(EDGE_GEOM_ATTRIBUTE_ID_POSITION, 0, 3);
    EDGE_GEOM_DECOMPRESS_INIT_X11Y11Z10N(EDGE_GEOM_ATTRIBUTE_ID_NORMAL, 12, 3);
    EDGE_GEOM_DECOMPRESS_LOAD_COMMON();
    do {
        EDGE_GEOM_DECOMPRESS_LOOP_START();
        EDGE_GEOM_DECOMPRESS_LOOP_F32(EDGE_GEOM_ATTRIBUTE_ID_POSITION);
        EDGE_GEOM_DECOMPRESS_LOOP_X11Y11Z10N(EDGE_GEOM_ATTRIBUTE_ID_NORMAL);
        EDGE_GEOM_DECOMPRESS_LOOP_END();
    } while (!EDGE_GEOM_DECOMPRESS_LOOP_DONE());
    EDGE_GEOM_DECOMPRESS_FINALIZE_F32(EDGE_GEOM_ATTRIBUTE_ID_POSITION);
    EDGE_GEOM_DECOMPRESS_FINALIZE_X11Y11Z10N(EDGE_GEOM_ATTRIBUTE_ID_NORMAL);
    return 0;
}

static uint32_t pack(EdgeGeomSpuContext *ctx, uint32_t count, void *out, uint32_t)
{
    EDGE_GEOM_COMPRESS_INIT_GLOBAL_COMMON(ctx, count, out);
    EDGE_GEOM_COMPRESS_INIT_GLOBAL(sizeof(Vertex));
    EDGE_GEOM_COMPRESS_INIT_F32(EDGE_GEOM_ATTRIBUTE_ID_POSITION, 0, 12);
    EDGE_GEOM_COMPRESS_INIT_X11Y11Z10N(EDGE_GEOM_ATTRIBUTE_ID_NORMAL, 12, 4);
    do {
        EDGE_GEOM_COMPRESS_LOOP_START();
        EDGE_GEOM_COMPRESS_LOOP_F32(EDGE_GEOM_ATTRIBUTE_ID_POSITION);
        EDGE_GEOM_COMPRESS_LOOP_X11Y11Z10N(EDGE_GEOM_ATTRIBUTE_ID_NORMAL);
        EDGE_GEOM_COMPRESS_LOOP_END();
    } while (!EDGE_GEOM_COMPRESS_LOOP_DONE());
    return 0;
}

static uint32_t stride(EdgeGeomSpuContext *, uint32_t) { return sizeof(Vertex); }

static uint32_t set_arrays(EdgeGeomSpuContext *, uint32_t, CellGcmContextData *gcm, uint32_t location, uint32_t offset)
{
    cellGcmSetVertexDataArray(gcm, 0, 0, sizeof(Vertex), 3, CELL_GCM_VERTEX_F, location, offset);
    cellGcmSetVertexDataArray(gcm, 2, 0, sizeof(Vertex), 1, CELL_GCM_VERTEX_CMP, location, offset + 12);
    return 0;
}

static bool run(uint32_t spu)
{
    // What is needed last comes first: memory is freed from the end.
    uint32_t end = 0;
    const uint32_t indexes = place(end, job.indexes, INDEXES * 2);
    const uint32_t bones = end;
    __builtin_memcpy(io + bones, job.bones, sizeof job.bones);
    end += sizeof job.bones;
    const uint32_t influences = place(end, job.influences, VERTEXES * 8);
    const uint32_t vertexes = place(end, job.vertexes, sizeof(Vertex) * VERTEXES);
    wait();

    EdgeGeomCustomVertexFormatInfo formats = {};
    if (job.own_functions) {
        formats.decompressInputCallbackA = unpack;
        formats.compressOutputCallback = pack;
        formats.outputStrideCallback = stride;
        formats.setVertexDataArraysCallback = set_arrays;
    } else {
        formats.inputStreamDescA = formats.outputStreamDesc = &job.format.head;
    }
    EdgeGeomSpuContext ctx;
    uint32_t start = spu_readch(SPU_RdDec), t = start;
    edgeGeomInitialize(&ctx, &job.config, scratch, sizeof scratch, io, sizeof io, TAG, &job.viewport, &job.world, &formats);
    edgeGeomDecompressVertexes(&ctx, io + vertexes, nullptr);
    job.ticks[UNPACK] = ticks(t);
    edgeGeomSkinVertexes(&ctx, io + bones, BONES, io + influences);
    job.ticks[SKIN] = ticks(t);
    edgeGeomDecompressIndexes(&ctx, io + indexes);
    job.results = {};
    const uint32_t left = edgeGeomCullTriangles(&ctx, job.culling, 0, &job.results);
    job.ticks[CULL] = ticks(t);

    EdgeGeomAllocationInfo memory;
    EdgeGeomLocation index_place, vertex_place;
    if (!edgeGeomAllocateOutputSpace(&ctx, job.output, edgeGeomCalculateDefaultOutputSize(&ctx, left), &memory, spu)) return false;
    edgeGeomOutputIndexes(&ctx, left, &memory, &index_place);
    ticks(t);
    edgeGeomCompressVertexes(&ctx);
    job.ticks[PACK] = ticks(t);
    edgeGeomOutputVertexes(&ctx, &memory, &vertex_place);

    CellGcmContextData gcm;
    edgeGeomBeginCommandBufferHole(&ctx, &gcm, job.hole, &memory, 1);
    edgeGeomSetVertexDataArrays(&ctx, &gcm, &vertex_place);
    if (left)
        cellGcmSetDrawIndexArray(&gcm, CELL_GCM_PRIMITIVE_TRIANGLES, left, CELL_GCM_DRAW_INDEX_ARRAY_TYPE_16, index_place.location,
                                 index_place.offset);
    edgeGeomEndCommandBufferHole(&ctx, &gcm, job.hole, &memory, 1);
    edgeGeomFinalize(&ctx);
    job.ticks[ALL] = start - spu_readch(SPU_RdDec);
    job.vertexes_out = vertex_place.ea;
    job.indexes_out = index_place.ea;
    job.indexes_left = left;
    return true;
}

int main(uint64_t job_ea, uint64_t, uint64_t, uint64_t)
{
    spu_writech(SPU_WrDec, 0xffffffff);
    mfc_get(&job, job_ea, sizeof job, TAG, 0, 0);
    wait();
    job.failed = !run(0);
    mfc_put(&job, job_ea, sizeof job, TAG, 0, 0);
    wait();
    sys_spu_thread_exit(0);
    return 0;
}
