// libedgegeom: the state of a job and the steps that work on its data.  The work
// itself is in geom_core.h, the output in geom_output.cpp.
#include "geom_context.h"

#include <string.h>

using namespace ps3dk_geom;

namespace {

inline uint32_t vertex_count(const EdgeGeomSpuContext *ctx) { return ctx->spuConfigInfo.numVertexes; }

inline uint32_t table_count(const EdgeGeomSpuContext *ctx) { return (ctx->spuConfigInfo.flagsAndUniformTableCount & 15) + 1; }

inline uint32_t triangle_kind(const EdgeGeomSpuContext *ctx) { return ctx->spuConfigInfo.indexesFlavorAndSkinningFlavor >> 4; }

inline void free_from(EdgeGeomSpuContext *ctx, const void *p) { ctx->freePtr = (uint8_t *)p; }

inline void free_after_indexes(EdgeGeomSpuContext *ctx)
{
    free_from(ctx, ctx->indexes + round_up(2u * ctx->numIndexes, 16));
}

// The table of an attribute; it gets one if there is one left.
vf *table_for(EdgeGeomSpuContext *ctx, uint32_t id)
{
    qword *table = edgeGeomGetUniformTableByAttribute(ctx, (EdgeGeomAttributeId)id);
    if (!table) {
        const int32_t k = edgeGeomAssignUniformTable(ctx, (EdgeGeomAttributeId)id);
        table = k < 0 ? nullptr : ctx->uniformTables[k];
    }
    return (vf *)table;
}

// The field of the context that also points to the table of ID.
qword **named_table(EdgeGeomSpuContext *ctx, uint32_t id)
{
    switch (id) {
    case EDGE_GEOM_ATTRIBUTE_ID_POSITION: return &ctx->positionTable;
    case EDGE_GEOM_ATTRIBUTE_ID_NORMAL:   return &ctx->normalTable;
    case EDGE_GEOM_ATTRIBUTE_ID_TANGENT:  return &ctx->tangentTable;
    case EDGE_GEOM_ATTRIBUTE_ID_BINORMAL: return &ctx->binormalTable;
    default:                              return nullptr;
    }
}

inline void unpack_one(vf *table, const EdgeGeomVertexStreamDescription *format, const Attribute &a, const void *vertexes, uint32_t n)
{
    unpack(table, (const uint8_t *)vertexes + a.block->offset, format->stride, n, a.block->format, a.block->componentCount,
           a.fixed, a.offsets);
}

void decompress(EdgeGeomSpuContext *ctx, const void *vertexes, const void *fixed_offsets, uint32_t id,
                EdgeGeomDecompressVertexStreamCallback callback, const EdgeGeomVertexStreamDescription *custom)
{
    const uint32_t n = vertex_count(ctx);
    if (!vertexes) return;
    if (const EdgeGeomVertexStreamDescription *const format = spu_format(id)) ps3dkEdgeGeomUnpack(ctx, format, vertexes, n, fixed_offsets);
    else if (callback) callback(ctx, vertexes, n, fixed_offsets, id);
    else if (custom) ps3dkEdgeGeomUnpack(ctx, custom, vertexes, n, fixed_offsets);
}

// From the positions to clip space.
void whole_matrix(const EdgeGeomSpuContext *ctx, vf matrix[4])
{
    multiply(matrix, (const vf *)ctx->viewportInfo.viewProjectionMatrix, (const vf *)ctx->localToWorldMatrix.matrixData);
}

// A blend shape in memory.  At 32 follow the parts of these sizes: the
// description of the format, the offsets of fixed point numbers, the vertexes,
// and the runs of vertexes that they are for.
struct Shape {
    uint32_t format, offsets, vertexes, runs;
    uint32_t count;
    uint32_t pad[3];
};

void blend(EdgeGeomSpuContext *ctx, const Shape *shape, float alpha)
{
    const uint8_t *const body = (const uint8_t *)(shape + 1);
    const uint8_t *const offsets = body + shape->format, *const vertexes = offsets + shape->offsets;
    const uint16_t *const runs = (const uint16_t *)(vertexes + shape->vertexes);
    if (ctx->customFormatInfo.decompressBlendCallback) {
        ctx->customFormatInfo.decompressBlendCallback(ctx, vertexes, shape->count, offsets, ctx->spuConfigInfo.vertexDeltaFormatId, alpha);
        return;
    }
    const EdgeGeomVertexStreamDescription *const format = shape->format ? (const EdgeGeomVertexStreamDescription *)body
                                                                        : ctx->customFormatInfo.blendStreamDesc;
    if (!format) return;
    vf *const deltas = (vf *)edgeGeomGetTransformUniformTable(ctx);
    attributes(format, offsets, [=](const Attribute &a) {
        vf *const table = (vf *)edgeGeomGetUniformTableByAttribute(ctx, (EdgeGeomAttributeId)a.block->edgeAttributeId);
        if (!table) return;
        unpack_one(deltas, format, a, vertexes, shape->count);
        const vf scale = { alpha, alpha, alpha, a.block->componentCount > 3 ? alpha : 0 };
        const vf *from = deltas;
        for (uint32_t r = 0; r < shape->runs / 2; ++r) {
            const uint32_t start = runs[r] >> 5, length = (runs[r] & 31) + 1;
            if (from + length > deltas + shape->count) break;       // zeros behind the last run
            for (uint32_t i = 0; i < length; ++i) table[start + i] += from[i] * scale;
            from += length;
        }
    });
}

} // namespace

extern "C" {

void edgeGeomInitialize(EdgeGeomSpuContext *ctx, const EdgeGeomSpuConfigInfo *config, void *scratch, uint32_t scratch_size,
                        void *io, uint32_t io_size, uint32_t tag, const EdgeGeomViewportInfo *viewport,
                        const EdgeGeomLocalToWorldMatrix *world, const EdgeGeomCustomVertexFormatInfo *formats,
                        const EdgeGeomCustomTransformVertexesForCullCallbackInfo *transform_info, uint32_t control)
{
    memset(ctx, 0, sizeof *ctx);
    ctx->spuConfigInfo = *config;
    ctx->hasViewport = viewport != nullptr;
    if (viewport) ctx->viewportInfo = *viewport;
    if (world) ctx->localToWorldMatrix = *world;
    else for (uint32_t i = 0; i < 3; ++i) ctx->localToWorldMatrix.matrixData[5 * i] = 1;
    if (formats) ctx->customFormatInfo = *formats;
    if (transform_info) ctx->transformForCullCallbackInfo = *transform_info;
    ctx->inputDmaTag = ctx->outputDmaTag = tag;
    ctx->gcmControlEa = control;
    ctx->scratchBufferBase = (uint32_t)scratch;
    ctx->scratchBufferEnd = (uint32_t)scratch + scratch_size;
    ctx->ioBufferBase = (uint32_t)io;
    ctx->ioBufferEnd = (uint32_t)io + io_size;
    ctx->freePtr = (uint8_t *)ctx->ioBufferEnd;
    ctx->numIndexes = config->numIndexes;

    const uint32_t rows = round_up(config->numVertexes, 8);
    EDGE_ASSERT(table_count(ctx) * rows * 16 <= scratch_size);
    for (uint32_t i = 0; i < table_count(ctx); ++i) ctx->uniformTables[i] = (qword *)scratch + i * rows;
}

void edgeGeomFinalize(EdgeGeomSpuContext *ctx)
{
    mfc_write_tag_mask(1u << ctx->inputDmaTag | 1u << ctx->outputDmaTag);
    mfc_read_tag_status_all();
}

// Memory is freed from the end to the start: what is needed later lies lower.
uint32_t edgeGeomValidateBufferOrder(const void *output_desc, const void *indexes, const void *matrices, const void *weights,
                                     const void *vertexes_a, const void *vertexes_b, const void *viewport, const void *world,
                                     const void *config, const void *fixed_a, const void *fixed_b, const void *input_a,
                                     const void *input_b)
{
    const void *const order[] = { output_desc, indexes, matrices, weights, vertexes_a, vertexes_b };
    const uint32_t error[] = { EDGE_GEOM_VALIDATE_ERROR_CUSTOM_OUTPUT_FORMAT, EDGE_GEOM_VALIDATE_ERROR_INDEXES,
                               EDGE_GEOM_VALIDATE_ERROR_SKINNING_MATRICES, EDGE_GEOM_VALIDATE_ERROR_SKINNING_WEIGHTS,
                               EDGE_GEOM_VALIDATE_ERROR_VERTEXES, EDGE_GEOM_VALIDATE_ERROR_VERTEXES };
    uint32_t result = 0, first = ~0u;
    for (uint32_t i = 6; i-- > 0;) {
        if (!order[i]) continue;
        if ((uint32_t)order[i] > first) result |= error[i];
        else first = (uint32_t)order[i];
    }
    // These are read before any memory is freed.  Below the vertexes they only
    // take memory until the end of the job.
    const struct { const void *p; uint32_t code; } early[] = {
        { viewport, EDGE_GEOM_VALIDATE_WARNING_VIEWPORT_INFO }, { world, EDGE_GEOM_VALIDATE_WARNING_LOCAL_TO_WORLD },
        { config, EDGE_GEOM_VALIDATE_WARNING_SPU_CONFIG_INFO }, { fixed_a, EDGE_GEOM_VALIDATE_WARNING_FIXED_OFFSETS },
        { fixed_b, EDGE_GEOM_VALIDATE_WARNING_FIXED_OFFSETS }, { input_a, EDGE_GEOM_VALIDATE_WARNING_CUSTOM_INPUT_FORMAT },
        { input_b, EDGE_GEOM_VALIDATE_WARNING_CUSTOM_INPUT_FORMAT },
    };
    for (const auto &e : early)
        if (e.p && (uint32_t)e.p < (uint32_t)vertexes_a) result |= e.code;
    return result;
}

EdgeGeomSpuConfigInfo *edgeGeomGetSpuConfigInfo(EdgeGeomSpuContext *ctx) { return &ctx->spuConfigInfo; }
EdgeGeomViewportInfo *edgeGeomGetViewportInfo(EdgeGeomSpuContext *ctx) { return &ctx->viewportInfo; }
EdgeGeomLocalToWorldMatrix *edgeGeomGetLocalToWorldMatrix(EdgeGeomSpuContext *ctx) { return &ctx->localToWorldMatrix; }

qword *edgeGeomGetUniformTable(EdgeGeomSpuContext *ctx, uint32_t index)
{
    return index < table_count(ctx) ? ctx->uniformTables[index] : nullptr;
}

qword *edgeGeomGetUniformTableByAttribute(EdgeGeomSpuContext *ctx, EdgeGeomAttributeId id)
{
    for (uint32_t i = 0; id != EDGE_GEOM_ATTRIBUTE_ID_UNKNOWN && i < table_count(ctx); ++i)
        if (ctx->uniformTableAttributeIds[i] == id) return ctx->uniformTables[i];
    return nullptr;
}

qword **edgeGeomGetUniformTables(EdgeGeomSpuContext *ctx) { return ctx->uniformTables; }
uint32_t edgeGeomGetUniformTableCount(EdgeGeomSpuContext *ctx) { return table_count(ctx); }

int32_t edgeGeomAssignUniformTable(EdgeGeomSpuContext *ctx, EdgeGeomAttributeId id)
{
    // The extra table is for culling and blend shapes.
    const bool extra = ctx->spuConfigInfo.flagsAndUniformTableCount & EDGE_GEOM_FLAG_INCLUDES_EXTRA_UNIFORM_TABLE;
    for (uint32_t i = 0; i < table_count(ctx) - extra; ++i) {
        if (ctx->uniformTableAttributeIds[i] != EDGE_GEOM_ATTRIBUTE_ID_UNKNOWN) continue;
        ctx->uniformTableAttributeIds[i] = (uint8_t)id;
        if (qword **const named = named_table(ctx, id)) *named = ctx->uniformTables[i];
        return (int32_t)i;
    }
    return -1;
}

int32_t edgeGeomUnassignUniformTable(EdgeGeomSpuContext *ctx, EdgeGeomAttributeId id)
{
    for (uint32_t i = 0; id != EDGE_GEOM_ATTRIBUTE_ID_UNKNOWN && i < table_count(ctx); ++i) {
        if (ctx->uniformTableAttributeIds[i] != id) continue;
        ctx->uniformTableAttributeIds[i] = EDGE_GEOM_ATTRIBUTE_ID_UNKNOWN;
        if (qword **const named = named_table(ctx, id)) *named = nullptr;
        return (int32_t)i;
    }
    return -1;
}

qword *edgeGeomGetPositionUniformTable(EdgeGeomSpuContext *ctx) { return ctx->positionTable; }
void edgeGeomSetPositionUniformTable(EdgeGeomSpuContext *ctx, qword *table) { ctx->positionTable = table; }
qword *edgeGeomGetNormalUniformTable(EdgeGeomSpuContext *ctx) { return ctx->normalTable; }
void edgeGeomSetNormalUniformTable(EdgeGeomSpuContext *ctx, qword *table) { ctx->normalTable = table; }
qword *edgeGeomGetTangentUniformTable(EdgeGeomSpuContext *ctx) { return ctx->tangentTable; }
void edgeGeomSetTangentUniformTable(EdgeGeomSpuContext *ctx, qword *table) { ctx->tangentTable = table; }
qword *edgeGeomGetBinormalUniformTable(EdgeGeomSpuContext *ctx) { return ctx->binormalTable; }
void edgeGeomSetBinormalUniformTable(EdgeGeomSpuContext *ctx, qword *table) { ctx->binormalTable = table; }
qword *edgeGeomGetTransformUniformTable(EdgeGeomSpuContext *ctx) { return ctx->uniformTables[table_count(ctx) - 1]; }

uint16_t *edgeGeomGetIndexTable(EdgeGeomSpuContext *ctx) { return (uint16_t *)ctx->indexes; }
uint16_t edgeGeomGetIndexCount(const EdgeGeomSpuContext *ctx) { return ctx->numIndexes; }
void edgeGeomSetIndexCount(EdgeGeomSpuContext *ctx, uint16_t count) { ctx->numIndexes = count; }
uint16_t edgeGeomGetVertexCount(const EdgeGeomSpuContext *ctx) { return ctx->spuConfigInfo.numVertexes; }
void edgeGeomSetVertexCount(EdgeGeomSpuContext *ctx, uint16_t count) { ctx->spuConfigInfo.numVertexes = count; }
void *edgeGeomGetFreePtr(EdgeGeomSpuContext *ctx) { return ctx->freePtr; }
void edgeGeomSetFreePtr(EdgeGeomSpuContext *ctx, const void *ptr) { free_from(ctx, ptr); }

void ps3dkEdgeGeomUnpack(EdgeGeomSpuContext *ctx, const EdgeGeomVertexStreamDescription *format, const void *vertexes,
                         uint32_t n, const void *fixed_offsets)
{
    attributes(format, fixed_offsets, [=](const Attribute &a) {
        if (vf *const table = table_for(ctx, a.block->edgeAttributeId)) unpack_one(table, format, a, vertexes, n);
    });
}

void ps3dkEdgeGeomPack(EdgeGeomSpuContext *ctx, const EdgeGeomVertexStreamDescription *format, void *vertexes, uint32_t n)
{
    attributes(format, nullptr, [=](const Attribute &a) {
        const uint32_t id = a.block->edgeAttributeId;
        qword *const *const named = named_table(ctx, id);
        const vf *const table = (const vf *)(named ? *named : edgeGeomGetUniformTableByAttribute(ctx, (EdgeGeomAttributeId)id));
        if (table) pack((uint8_t *)vertexes + a.block->offset, format->stride, n, a.block->format, a.block->componentCount, table);
    });
}

void edgeGeomDecompressVertexes(EdgeGeomSpuContext *ctx, const void *vertexes_a, const void *fixed_a, const void *vertexes_b,
                                const void *fixed_b)
{
    const EdgeGeomCustomVertexFormatInfo &custom = ctx->customFormatInfo;
    decompress(ctx, vertexes_a, fixed_a, ctx->spuConfigInfo.inputVertexFormatId, custom.decompressInputCallbackA, custom.inputStreamDescA);
    decompress(ctx, vertexes_b, fixed_b, ctx->spuConfigInfo.secondaryInputVertexFormatId, custom.decompressInputCallbackB,
               custom.inputStreamDescB);
    if (vertexes_a) free_from(ctx, vertexes_a);
    else if (vertexes_b) free_from(ctx, vertexes_b);
}

void edgeGeomProcessBlendShapes(EdgeGeomSpuContext *ctx, uint32_t count, uint32_t infos_ea)
{
    if (count == 0) return;
    const uint32_t tag = ctx->inputDmaTag;
    uint8_t *const base = round_up(ctx->freePtr, 16), *const end = (uint8_t *)ctx->ioBufferEnd;
    EdgeGeomBlendShapeInfo *const infos = (EdgeGeomBlendShapeInfo *)base;
    uint8_t *const room = base + count * sizeof *infos;
    get(infos, infos_ea, count * sizeof *infos, tag);
    wait(tag);

    const auto size_of = [=](uint32_t i) { return round_up((uint32_t)(infos[i].dmaTag >> 32), 16); };
    for (uint32_t first = 0; first < count;) {
        // As many as fit are fetched together.
        uint8_t *p = room;
        uint32_t last = first;
        for (; last < count; ++last) {
            if (infos[last].alpha == 0) continue;
            if (p + size_of(last) > end) break;
            get(p, (uint32_t)infos[last].dmaTag, size_of(last), tag);
            p += size_of(last);
        }
        EDGE_ASSERT(last > first);
        if (last == first) return;      // greater than the I/O buffer
        wait(tag);
        for (p = room; first < last; ++first) {
            if (infos[first].alpha == 0) continue;
            blend(ctx, (const Shape *)p, infos[first].alpha);
            p += size_of(first);
        }
    }
}

void edgeGeomNormalizeUniformTable(qword *table, int32_t count)
{
    if (count > 0) normalize((vf *)table, (uint32_t)count);
}

void edgeGeomSkinVertexes(EdgeGeomSpuContext *ctx, void *matrices, uint32_t count, void *influences)
{
    const uint32_t flavor = ctx->spuConfigInfo.indexesFlavorAndSkinningFlavor & 15;
    if (flavor != EDGE_GEOM_SKIN_NONE && flavor <= EDGE_GEOM_SKIN_SINGLE_BONE_NON_UNIFORM_SCALING) {
        prepare_matrices((vf *)matrices, count, ctx->spuConfigInfo.skinningMatrixFormat);
        skin({ (vf *)ctx->positionTable, (vf *)ctx->normalTable, (vf *)ctx->tangentTable, (vf *)ctx->binormalTable },
             vertex_count(ctx), (const vf *)matrices, (const uint8_t *)influences,
             flavor >= EDGE_GEOM_SKIN_SINGLE_BONE_NO_SCALING, (Scaling)((flavor - 1) % 3));
    }
    if (matrices) free_from(ctx, matrices);
}

void edgeGeomDecompressIndexes(EdgeGeomSpuContext *ctx, const void *indexes)
{
    ctx->indexes = (uint8_t *)indexes;
    if (!indexes) return;
    if (triangle_kind(ctx) >= EDGE_GEOM_INDEXES_COMPRESSED_TRIANGLE_LIST_CW)
        decode_indexes(ctx->indexes, ctx->numIndexes, (uint8_t *)ctx->ioBufferEnd);
    free_after_indexes(ctx);
}

void edgeGeomTransformVertexes(uint32_t count, void *in, void *out, void *matrix)
{
    transform((vf *)out, (const vf *)in, count, (const vf *)matrix);
}

uint32_t edgeGeomCullOccludedTriangles(EdgeGeomSpuContext *ctx, uint32_t count, uint32_t ea, int32_t bias,
                                       EdgeGeomCullingResults *results)
{
    if (count == 0 || !ctx->positionTable || !ctx->hasViewport) return ctx->numIndexes;
    if (count > 8) count = 8;
    vf corners[8][4], matrix[4];
    get(corners, ea, count * sizeof corners[0], ctx->inputDmaTag);
    whole_matrix(ctx, matrix);
    wait(ctx->inputDmaTag);
    vf *const hidden = (vf *)edgeGeomGetTransformUniformTable(ctx);
    hide(hidden, (const vf *)ctx->positionTable, vertex_count(ctx), matrix, (const vf *)ctx->viewportInfo.viewProjectionMatrix,
         corners, count);
    ctx->numIndexes = (uint16_t)cull_hidden(ctx->indexes, ctx->numIndexes, hidden, bias, results);
    free_after_indexes(ctx);
    return ctx->numIndexes;
}

uint32_t edgeGeomCullTriangles(EdgeGeomSpuContext *ctx, uint32_t flavor, int32_t bias, EdgeGeomCullingResults *results)
{
    if (flavor == EDGE_GEOM_CULL_NONE) {
        if (!indexes_from_spu(ctx) && ctx->indexes) free_from(ctx, ctx->indexes);
        return ctx->numIndexes;
    }
    vf *const table = (vf *)edgeGeomGetTransformUniformTable(ctx);
    if (ctx->transformForCullCallbackInfo.transformCallback) {
        ctx->transformForCullCallbackInfo.transformCallback(ctx, ctx->transformForCullCallbackInfo.transformCallbackUserData);
    } else {
        const EdgeGeomViewportInfo &v = ctx->viewportInfo;
        const float x = v.scissorArea[0], y = v.scissorArea[1];
        Screen screen;
        screen.scale = *(const vf *)v.viewportScales;
        screen.offset = *(const vf *)v.viewportOffsets;
        screen.low = (vf){ x, y, v.depthRange[0], 0 };
        screen.high = (vf){ x + v.scissorArea[2], y + v.scissorArea[3], v.depthRange[1], 1 };
        screen.samples = v.sampleFlavor == CELL_GCM_SURFACE_CENTER_1 ? 1 : v.sampleFlavor == CELL_GCM_SURFACE_SQUARE_ROTATED_4 ? 4 : 2;
        vf matrix[4];
        whole_matrix(ctx, matrix);
        project(table, (const vf *)ctx->positionTable, vertex_count(ctx), matrix, screen);
    }
    // Odd kinds have counter-clockwise front faces.
    const int front = triangle_kind(ctx) & 1 ? -1 : 1;
    const int drop = flavor == EDGE_GEOM_CULL_FRUSTUM ? 0 : flavor == EDGE_GEOM_CULL_BACKFACES_AND_FRUSTUM ? -front : front;
    ctx->numIndexes = (uint16_t)cull(ctx->indexes, ctx->numIndexes, table, bias, drop, results);
    free_after_indexes(ctx);
    return ctx->numIndexes;
}

} // extern "C"
