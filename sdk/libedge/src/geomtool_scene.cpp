// libedgegeomtool: a whole model with one call.
#include <edge/libedgegeomtool/libedgegeomtool_wrap.h>

#include "geomtool.h"

#include <string.h>

using namespace ps3dk_geomtool;

void edgeGeomTriangulatePolygons(const int32_t *polygons, const int32_t *materials, uint32_t **out_triangles, int32_t **out_materials,
                                 uint32_t *out_count)
{
    std::vector<uint32_t> triangles;
    std::vector<int32_t> ids;
    for (uint32_t polygon = 0; *polygons != -1; ++polygon) {
        uint32_t n = 0;
        for (; polygons[n] != -1; ++n) CHECK(polygons[n] >= 0, "a polygon has a negative vertex");
        CHECK(n >= 3, "a polygon has less than three vertexes");
        for (uint32_t i = 2; i < n; ++i) {
            triangles.push_back((uint32_t)polygons[0]);
            triangles.push_back((uint32_t)polygons[i - 1]);
            triangles.push_back((uint32_t)polygons[i]);
            ids.push_back(materials[polygon]);
        }
        polygons += n + 1;
    }
    *out_count = (uint32_t)ids.size();
    *out_triangles = (uint32_t *)new_buffer(4 * (uint64_t)triangles.size());
    *out_materials = (int32_t *)new_buffer(4 * (uint64_t)ids.size());
    if (ids.empty()) return;
    memcpy(*out_triangles, triangles.data(), 4 * triangles.size());
    memcpy(*out_materials, ids.data(), 4 * ids.size());
}

uint32_t edgeGeomMergeIdenticalVertexes(EdgeGeomScene &s)
{
    check_triangles(s.m_numTriangles);
    // All that belongs to a vertex.
    struct Array { const void *data; size_t size; };
    std::vector<Array> arrays = { { s.m_vertexes, 4 * (size_t)s.m_numFloatsPerVertex } };
    for (uint32_t i = 0; i < s.m_numBlendShapes; ++i)
        arrays.push_back({ s.m_vertexDeltas + (size_t)i * s.m_numVertexes * s.m_numFloatsPerDelta, 4 * (size_t)s.m_numFloatsPerDelta });
    if (s.m_matrixIndexesPerVertex) arrays.push_back({ s.m_matrixIndexesPerVertex, 4 * kEdgeGeomNumInputBonesPerVertex });
    if (s.m_skinningWeightsPerVertex) arrays.push_back({ s.m_skinningWeightsPerVertex, 4 * kEdgeGeomNumInputBonesPerVertex });
    const auto compare = [&](uint32_t a, uint32_t b) {
        for (const Array &x : arrays) {
            const char *const data = (const char *)x.data;
            if (const int c = memcmp(data + a * x.size, data + b * x.size, x.size)) return c;
        }
        return 0;
    };

    std::vector<uint8_t> used(s.m_numVertexes);
    for (size_t i = 0; i < 3 * (size_t)s.m_numTriangles; ++i) {
        CHECK(s.m_triangles[i] < s.m_numVertexes, "a triangle uses a vertex that is not there");
        used[s.m_triangles[i]] = 1;
    }
    std::vector<uint32_t> order, first(s.m_numVertexes);
    for (uint32_t v = 0; v < s.m_numVertexes; ++v) if (used[v]) order.push_back(v);
    std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) {
        const int c = compare(a, b);
        return c ? c < 0 : a < b;
    });
    uint32_t removed = 0;
    for (size_t i = 0; i < order.size(); ++i) {
        const bool same = i && compare(order[i - 1], order[i]) == 0;
        first[order[i]] = same ? first[order[i - 1]] : order[i];
        removed += same;
    }
    for (size_t i = 0; i < 3 * (size_t)s.m_numTriangles; ++i) s.m_triangles[i] = first[s.m_triangles[i]];
    return removed;
}

namespace {

bool has_bones(const EdgeGeomScene &s, uint32_t vertex)
{
    for (uint32_t i = 0; i < 4; ++i) {
        const size_t at = 4 * (size_t)vertex + i;
        if (s.m_matrixIndexesPerVertex[at] >= 0 && (!s.m_skinningWeightsPerVertex || s.m_skinningWeightsPerVertex[at] > 0)) return true;
    }
    return false;
}

uint16_t position_of(const EdgeGeomScene &s)
{
    for (uint32_t i = 0; i < s.m_numVertexAttributes; ++i)
        if (s.m_vertexAttributeIds[i] == EDGE_GEOM_ATTRIBUTE_ID_POSITION) return s.m_vertexAttributeIndexes[i];
    CHECK(false, "the scene has no positions");
    return 0;
}

// An attribute comes from one stream, and all that goes out or is moved comes in.
void check_formats(const EdgeGeomSegmentFormat &f, bool shapes)
{
    const auto streams_with = [&](EdgeGeomAttributeId id) {
        uint32_t n = 0;
        for (const EdgeGeomSpuVertexFormat *const in : f.m_spuInputVertexFormats)
            for (uint32_t i = 0; in && i < in->m_numAttributes; ++i) n += in->m_attributeDefinition[i].m_attributeId == id;
        return n;
    };
    for (const EdgeGeomSpuVertexFormat *const in : f.m_spuInputVertexFormats)
        for (uint32_t i = 0; in && i < in->m_numAttributes; ++i)
            CHECK(streams_with(in->m_attributeDefinition[i].m_attributeId) == 1, "an attribute comes in twice");
    for (uint32_t i = 0; i < f.m_spuOutputVertexFormat->m_numAttributes; ++i)
        CHECK(streams_with(f.m_spuOutputVertexFormat->m_attributeDefinition[i].m_attributeId), "an output attribute is in no input stream");
    for (uint32_t i = 0; shapes && i < f.m_spuInputVertexDeltaFormat->m_numAttributes; ++i)
        CHECK(streams_with(f.m_spuInputVertexDeltaFormat->m_attributeDefinition[i].m_attributeId), "a blended attribute is in no input stream");
}

// Triangles of one material, all skinned or none.
struct Batch {
    int32_t material;
    bool skinned;
    std::vector<uint32_t> triangles;
};

std::vector<Batch> batches_of(const EdgeGeomScene &s, bool skinning)
{
    std::vector<uint32_t> order;
    std::vector<uint8_t> skinned(s.m_numTriangles);
    for (uint32_t i = 0; i < s.m_numTriangles; ++i) {
        const uint32_t *const t = s.m_triangles + 3 * (size_t)i;
        uint32_t n = 0;
        for (uint32_t k = 0; k < 3; ++k) {
            CHECK(t[k] < s.m_numVertexes, "a triangle uses a vertex that is not there");
            if (skinning) n += has_bones(s, t[k]);
        }
        if (t[0] == t[1] || t[1] == t[2] || t[2] == t[0]) continue;
        CHECK(n == 0 || n == 3, "a triangle has vertexes with and without weights");
        skinned[i] = n != 0;
        order.push_back(i);
    }
    std::stable_sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) {
        const int32_t x = s.m_materialIdPerTriangle[a], y = s.m_materialIdPerTriangle[b];
        return x != y ? x < y : skinned[a] < skinned[b];
    });
    std::vector<Batch> batches;
    for (const uint32_t i : order) {
        const int32_t material = s.m_materialIdPerTriangle[i];
        const bool bones = skinned[i] != 0;
        if (batches.empty() || batches.back().material != material || batches.back().skinned != bones) batches.push_back({ material, bones, {} });
        const uint32_t *const t = s.m_triangles + 3 * (size_t)i;
        batches.back().triangles.insert(batches.back().triangles.end(), t, t + 3);
    }
    return batches;
}

} // namespace

void edgeGeomPartitionSceneIntoSegments(const EdgeGeomScene &s, const EdgeGeomSegmentFormat &f, EdgeGeomSegment **out, uint32_t *out_count,
                                        EdgeGeomCustomPartitionDataSizeFunc data_size, EdgeGeomCustomCommandBufferHoleSizeFunc hole_size)
{
    const EdgeGeomSpuVertexFormat *const first = f.m_spuInputVertexFormats[0], *const second = f.m_spuInputVertexFormats[1];
    const EdgeGeomSpuVertexFormat *const deltas = f.m_spuInputVertexDeltaFormat;
    const EdgeGeomRsxVertexFormat *const output = f.m_spuOutputVertexFormat, *const direct = f.m_rsxOnlyVertexFormat;
    const bool shapes = s.m_numBlendShapes && deltas;
    check_triangles(s.m_numTriangles);
    CHECK(first && output, "the first input format and the output format are needed");
    CHECK(f.m_skinType == kSkinNone || s.m_matrixIndexesPerVertex, "skinning without matrices");
    CHECK(f.m_skinType == kSkinNone || is_single(f.m_skinType) || s.m_skinningWeightsPerVertex, "skinning without weights");
    check_formats(f, shapes);

    const uint16_t position = position_of(s);
    const uint8_t second_id = second ? edgeGeomGetSpuVertexFormatId(*second) : (uint8_t)EDGE_GEOM_SPU_VERTEX_FORMAT_EMPTY;
    const uint8_t delta_id = shapes ? edgeGeomGetSpuVertexFormatId(*deltas) : (uint8_t)EDGE_GEOM_SPU_VERTEX_FORMAT_EMPTY;
    EdgeGeomPartitionerInput in = {};
    in.m_numInputAttributes = first->m_numAttributes + (second ? second->m_numAttributes : 0);
    in.m_numOutputAttributes = output->m_numAttributes + (direct ? direct->m_numAttributes : 0);
    in.m_inputVertexStride[0] = first->m_vertexStride;
    in.m_inputVertexStride[1] = second ? second->m_vertexStride : 0;
    in.m_outputVertexStride = output->m_vertexStride;
    in.m_indexListFlavor = f.m_indexesType;
    in.m_skinningMatrixFormat = f.m_skinMatrixFormat;
    EdgeGeomKCacheOptimizerHillclimberUserData climber = { 20, f.m_indexesType, in.m_numOutputAttributes, in.m_numOutputAttributes };
    in.m_cacheOptimizerCallback = edgeGeomKCacheOptimizerHillclimber;
    in.m_cacheOptimizerUserData = &climber;
    in.m_customDataSizeCallback = data_size;
    in.m_customCommandBufferHoleSizeCallback = hole_size;
    in.m_deltaStreamVertexStride = shapes ? deltas->m_vertexStride : 0;

    std::vector<EdgeGeomSegment> segments;
    for (Batch &b : batches_of(s, f.m_skinType != kSkinNone)) {
        in.m_numTriangles = (uint32_t)(b.triangles.size() / 3);
        in.m_triangleList = b.triangles.data();
        in.m_skinningFlavor = b.skinned ? f.m_skinType : kSkinNone;
        in.m_skinningMatrixIndexesPerVertex = b.skinned ? s.m_matrixIndexesPerVertex : nullptr;
        edgeGeomComputeTriangleCentroids(s.m_vertexes, s.m_numFloatsPerVertex, position, in.m_triangleList, in.m_numTriangles,
                                         &in.m_triangleCentroids);
        in.m_blendedVertexIndexes = nullptr;
        if (shapes) edgeGeomGetBlendedVertexes(s.m_vertexDeltas, s.m_numVertexes, s.m_numFloatsPerDelta, *deltas, s.m_blendedAttributeIndexes,
                                               s.m_blendedAttributeIds, s.m_numBlendedAttributes, s.m_numBlendShapes, in.m_triangleList,
                                               in.m_numTriangles, &in.m_blendedVertexIndexes, &in.m_numBlendedVertexes);
        EdgeGeomPartitionerOutput parts;
        partition(in, shapes ? s.m_numBlendShapes : 0, &parts);
        edgeGeomFree(in.m_triangleCentroids);
        edgeGeomFree(in.m_blendedVertexIndexes);

        const uint32_t *t = parts.m_triangleListOut, *originals = parts.m_originalVertexIndexesPerPartition;
        for (uint32_t p = 0; p < parts.m_numPartitions; ++p) {
            const uint32_t count = parts.m_numTrianglesPerPartition[p], vertexes = parts.m_numUniqueVertexesPerPartition[p];
            EdgeGeomSegment g = {};
            g.m_materialId = (uint32_t)b.material;
            g.m_ioBufferSize = parts.m_ioBufferSizePerPartition[p];
            g.m_scratchSize = edgeGeomGetScratchBufferSizeInQwords(in.m_numInputAttributes, vertexes);
            edgeGeomMakeSpuConfigInfo(vertexes, count, in.m_numInputAttributes, 0, f.m_indexesType, in.m_skinningFlavor, f.m_skinMatrixFormat,
                                      edgeGeomGetSpuVertexFormatId(*first), second_id, edgeGeomGetRsxVertexFormatId(*output), delta_id,
                                      edgeGeomGetCommandBufferHoleSize(in.m_numOutputAttributes, 3 * count, hole_size), &g.m_spuConfigInfo);
            edgeGeomMakeIndexBuffer(t, count, f.m_indexesType, &g.m_indexes, g.m_indexesSizes);
            for (uint32_t k = 0; k < 2; ++k) {
                const EdgeGeomSpuVertexFormat *const format = f.m_spuInputVertexFormats[k];
                if (!format) continue;
                edgeGeomMakeSpuVertexBuffer(s.m_vertexes, s.m_numFloatsPerVertex, s.m_vertexAttributeIndexes, s.m_vertexAttributeIds,
                                            s.m_numVertexAttributes, originals, vertexes, *format, &g.m_spuVertexes[k],
                                            &g.m_spuVertexesSizes[3 * k], &g.m_fixedOffsetPtrs[k], &g.m_fixedOffsetsSize[k]);
                edgeGeomMakeSpuStreamDescription(*format, &g.m_spuInputStreamDescriptions[k], &g.m_spuInputStreamDescriptionSizes[k]);
            }
            edgeGeomMakeRsxStreamDescription(*output, &g.m_spuOutputStreamDescription, &g.m_spuOutputStreamDescriptionSize);
            if (direct) {
                edgeGeomMakeRsxVertexBuffer(s.m_vertexes, s.m_numFloatsPerVertex, s.m_vertexAttributeIndexes, s.m_vertexAttributeIds,
                                            s.m_numVertexAttributes, originals, vertexes, *direct, true, &g.m_rsxOnlyVertexes,
                                            &g.m_rsxOnlyVertexesSize);
                edgeGeomMakeRsxStreamDescription(*direct, &g.m_rsxOnlyStreamDescription, &g.m_rsxOnlyStreamDescriptionSize);
            }
            if (b.skinned)
                edgeGeomMakeSkinningBuffer(s.m_matrixIndexesPerVertex, s.m_skinningWeightsPerVertex, in.m_skinningFlavor, f.m_skinMatrixFormat,
                                           originals, vertexes, &g.m_skinIndexesAndWeights, g.m_skinIndexesAndWeightsSizes,
                                           g.m_skinMatricesByteOffsets, g.m_skinMatricesSizes);
            if (shapes) {
                g.m_numBlendShapes = s.m_numBlendShapes;
                g.m_blendShapeSizes = (uint16_t *)new_buffer(2 * (uint64_t)s.m_numBlendShapes);
                g.m_blendShapes = (uint8_t **)new_buffer(sizeof(uint8_t *) * (uint64_t)s.m_numBlendShapes);
            }
            for (uint32_t i = 0; i < g.m_numBlendShapes; ++i) {
                const float *const shape = s.m_vertexDeltas + (size_t)i * s.m_numVertexes * s.m_numFloatsPerDelta;
                if (edgeGeomBlendShapeAffectsSegment(shape, s.m_numFloatsPerDelta, *deltas, s.m_blendedAttributeIndexes,
                                                     s.m_blendedAttributeIds, s.m_numBlendedAttributes, originals, vertexes))
                    edgeGeomMakeBlendShapeBuffer(shape, s.m_numFloatsPerDelta, *deltas, s.m_blendedAttributeIndexes, s.m_blendedAttributeIds,
                                                 s.m_numBlendedAttributes, originals, vertexes, &g.m_blendShapes[i], &g.m_blendShapeSizes[i]);
            }
            segments.push_back(g);
            t += 3 * count;
            originals += vertexes;
        }
        edgeGeomFree(parts.m_numTrianglesPerPartition);
        edgeGeomFree(parts.m_triangleListOut);
        edgeGeomFree(parts.m_originalVertexIndexesPerPartition);
        edgeGeomFree(parts.m_numUniqueVertexesPerPartition);
        edgeGeomFree(parts.m_ioBufferSizePerPartition);
    }
    *out_count = (uint32_t)segments.size();
    *out = (EdgeGeomSegment *)new_buffer(segments.size() * (uint64_t)sizeof(EdgeGeomSegment));
    std::copy(segments.begin(), segments.end(), *out);
}

void edgeGeomFreeSegmentData(EdgeGeomSegment &g)
{
    for (uint32_t i = 0; i < g.m_numBlendShapes; ++i) edgeGeomFree(g.m_blendShapes[i]);
    for (uint32_t k = 0; k < 2; ++k) {
        edgeGeomFree(g.m_spuVertexes[k]);
        edgeGeomFree(g.m_fixedOffsetPtrs[k]);
        edgeGeomFree(g.m_spuInputStreamDescriptions[k]);
    }
    edgeGeomFree(g.m_spuConfigInfo);
    edgeGeomFree(g.m_indexes);
    edgeGeomFree(g.m_rsxOnlyVertexes);
    edgeGeomFree(g.m_spuOutputStreamDescription);
    edgeGeomFree(g.m_rsxOnlyStreamDescription);
    edgeGeomFree(g.m_skinIndexesAndWeights);
    edgeGeomFree(g.m_blendShapeSizes);
    edgeGeomFree(g.m_blendShapes);
    g = EdgeGeomSegment();
}
