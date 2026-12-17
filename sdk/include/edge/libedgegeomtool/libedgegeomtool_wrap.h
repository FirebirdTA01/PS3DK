/* edge/libedgegeomtool/libedgegeomtool_wrap.h - a whole model to the parts that the
   jobs of libedgegeom work on.  */
#ifndef PS3DK_LIBEDGEGEOMTOOL_WRAP_H
#define PS3DK_LIBEDGEGEOMTOOL_WRAP_H

#include <edge/libedgegeomtool/libedgegeomtool.h>

struct EdgeGeomSegmentFormat {
    EdgeGeomSpuVertexFormat *m_spuInputVertexFormats[2];    /* the second one can be NULL */
    EdgeGeomSpuVertexFormat *m_spuInputVertexDeltaFormat;   /* NULL: no blend shapes */
    EdgeGeomRsxVertexFormat *m_spuOutputVertexFormat;
    EdgeGeomRsxVertexFormat *m_rsxOnlyVertexFormat;         /* not through the SPU; can be NULL */
    EdgeGeomSkinningFlavor m_skinType;
    EdgeGeomIndexesFlavor  m_indexesType;
    EdgeGeomMatrixFormat   m_skinMatrixFormat;
};

struct EdgeGeomScene {
    uint32_t  m_numTriangles;
    uint32_t *m_triangles;                      /* three vertexes for each */
    int32_t  *m_materialIdPerTriangle;

    uint32_t  m_numVertexes;
    uint32_t  m_numFloatsPerVertex;
    float    *m_vertexes;
    uint8_t   m_numVertexAttributes;
    uint16_t *m_vertexAttributeIndexes;         /* the first float of each attribute */
    EdgeGeomAttributeId *m_vertexAttributeIds;

    /* All vertexes for the first shape, then all for the second, and so on.  */
    uint32_t  m_numBlendShapes;
    uint32_t  m_numFloatsPerDelta;
    float    *m_vertexDeltas;
    uint8_t   m_numBlendedAttributes;
    uint16_t *m_blendedAttributeIndexes;
    EdgeGeomAttributeId *m_blendedAttributeIds;

    /* Four for each vertex.  Not used: -1 and 0.  */
    int32_t  *m_matrixIndexesPerVertex;
    float    *m_skinningWeightsPerVertex;
};

/* One part.  Buffers are as the PS3 reads them, the other members are numbers of this
   computer.  Buffers that the part does not need are NULL with a size of 0.  */
struct EdgeGeomSegment {
    uint32_t  m_materialId;
    uint8_t  *m_spuConfigInfo;
    uint8_t  *m_indexes;
    uint16_t  m_indexesSizes[2];
    uint8_t  *m_spuVertexes[2];
    uint16_t  m_spuVertexesSizes[6];            /* three for each stream */
    uint32_t  m_fixedOffsetsSize[2];            /* in bytes */
    uint32_t *m_fixedOffsetPtrs[2];
    uint8_t  *m_rsxOnlyVertexes;
    uint32_t  m_rsxOnlyVertexesSize;
    uint8_t  *m_spuInputStreamDescriptions[2];
    uint16_t  m_spuInputStreamDescriptionSizes[2];
    uint8_t  *m_spuOutputStreamDescription;
    uint16_t  m_spuOutputStreamDescriptionSize;
    uint8_t  *m_rsxOnlyStreamDescription;
    uint16_t  m_rsxOnlyStreamDescriptionSize;
    uint16_t  m_skinMatricesByteOffsets[2];
    uint16_t  m_skinMatricesSizes[2];
    uint8_t  *m_skinIndexesAndWeights;
    uint16_t  m_skinIndexesAndWeightsSizes[2];
    uint32_t  m_ioBufferSize;
    uint32_t  m_scratchSize;                    /* in 16 bytes */
    uint32_t  m_numBlendShapes;                 /* as many as the scene has */
    uint16_t *m_blendShapeSizes;                /* 0: the shape moves no vertex of this part */
    uint8_t **m_blendShapes;
};

/* Polygons are fans of triangles.  -1 ends each polygon, one more -1 the list.  */
void edgeGeomTriangulatePolygons(const int32_t *polygons, const int32_t *materialIdPerPolygon, uint32_t **outTriangles,
                                 int32_t **outMaterialIdPerTriangle, uint32_t *outNumTriangles);

/* Changes the triangles to use the first of all vertexes that are the same, also in their
   weights and blend shapes.  Returns how many are not used any more for this reason.  */
uint32_t edgeGeomMergeIdenticalVertexes(EdgeGeomScene &edgeScene);

/* A part has one material, and all or none of its triangles are skinned.  Triangles with
   two equal corners are left out.  Call edgeGeomFreeSegmentData for each part, then
   edgeGeomFree for the array.  */
void edgeGeomPartitionSceneIntoSegments(const EdgeGeomScene &edgeScene, const EdgeGeomSegmentFormat &edgeFormat,
                                        EdgeGeomSegment **outSegments, uint32_t *outNumSegments,
                                        EdgeGeomCustomPartitionDataSizeFunc partitionDataSizeFunc = NULL,
                                        EdgeGeomCustomCommandBufferHoleSizeFunc commandBufferHoleSizeFunc = NULL);
void edgeGeomFreeSegmentData(EdgeGeomSegment &segment);

#endif
