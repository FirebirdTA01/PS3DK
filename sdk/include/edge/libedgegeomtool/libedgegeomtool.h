/* edge/libedgegeomtool/libedgegeomtool.h - from the triangles of a model to the data
   that libedgegeom reads on an SPU.

   For tools on any computer, and for the PPU.  All buffers are written as the PS3
   reads them (big-endian), padded with zeros to a multiple of 16 bytes, and have to be
   freed with edgeGeomFree.  A wrong argument prints a message and stops the program.
   edge/libedgegeomtool/libedgegeomtool_wrap.h does all steps with one call.  */
#ifndef PS3DK_LIBEDGEGEOMTOOL_H
#define PS3DK_LIBEDGEGEOMTOOL_H

#include <stddef.h>
#include <string.h>

#include <edge/edge_version.h>
#include <edge/geom/edgegeom_structs.h>

#define LIBEDGEGEOMTOOL_VERSION EDGE_SDK_VERSION

namespace cell { namespace Gcm { struct CellGcmContext; } }

/* Memory.  Without functions of the program: malloc and free, on the PPU with an
   alignment of 128.  */
typedef void *(*EdgeGeomAllocFunc)(size_t allocSize, const char *filename, const uint32_t lineNumber);
typedef void (*EdgeGeomFreeFunc)(void *ptr, const char *filename, const uint32_t lineNumber);
void EdgeGeomSetAllocFunc(EdgeGeomAllocFunc func);
void EdgeGeomSetFreeFunc(EdgeGeomFreeFunc func);
void *edgeGeomAllocEx(size_t allocSize, const char *filename, const uint32_t lineNumber);
void edgeGeomFreeEx(void *ptr, const char *filename, const uint32_t lineNumber);
#define edgeGeomAlloc(allocSize) edgeGeomAllocEx((allocSize), __FILE__, __LINE__)
#define edgeGeomFree(ptr) edgeGeomFreeEx((ptr), __FILE__, __LINE__)

/* Matrices and weights of a vertex in the source data.  */
#define kEdgeGeomNumInputBonesPerVertex 4

/* ---- Formats ---- */

enum EdgeGeomSpuVertexAttributeType {
    kSpuAttr_I16N = EDGE_GEOM_ATTRIBUTE_FORMAT_I16N,
    kSpuAttr_F32,
    kSpuAttr_F16,
    kSpuAttr_U8N,
    kSpuAttr_I16,
    kSpuAttr_X11Y11Z10N,        /* three numbers, m_count is 1 */
    kSpuAttr_U8,
    kSpuAttr_FixedPoint,
    kSpuAttr_UnitVector         /* m_count is 3, or 4 with the sign of w */
};

enum EdgeGeomRsxVertexAttributeType {
    kRsxAttr_I16N = EDGE_GEOM_ATTRIBUTE_FORMAT_I16N,
    kRsxAttr_F32,
    kRsxAttr_F16,
    kRsxAttr_U8N,
    kRsxAttr_I16,
    kRsxAttr_X11Y11Z10N,        /* three numbers, m_count is 1 */
    kRsxAttr_U8
};

enum EdgeGeomIndexesFlavor {
    kIndexesU16TriangleListCW = EDGE_GEOM_INDEXES_U16_TRIANGLE_LIST_CW,
    kIndexesU16TriangleListCCW = EDGE_GEOM_INDEXES_U16_TRIANGLE_LIST_CCW,
    kIndexesCompressedTriangleListCW = EDGE_GEOM_INDEXES_COMPRESSED_TRIANGLE_LIST_CW,
    kIndexesCompressedTriangleListCCW = EDGE_GEOM_INDEXES_COMPRESSED_TRIANGLE_LIST_CCW
};

enum EdgeGeomSkinningFlavor {
    kSkinNone = EDGE_GEOM_SKIN_NONE,
    kSkinNoScaling = EDGE_GEOM_SKIN_NO_SCALING,
    kSkinUniformScaling = EDGE_GEOM_SKIN_UNIFORM_SCALING,
    kSkinNonUniformScaling = EDGE_GEOM_SKIN_NON_UNIFORM_SCALING,
    kSkinSingleBoneNoScaling = EDGE_GEOM_SKIN_SINGLE_BONE_NO_SCALING,
    kSkinSingleBoneUniformScaling = EDGE_GEOM_SKIN_SINGLE_BONE_UNIFORM_SCALING,
    kSkinSingleBoneNonUniformScaling = EDGE_GEOM_SKIN_SINGLE_BONE_NON_UNIFORM_SCALING
};

enum EdgeGeomMatrixFormat {
    kMatrix3x4RowMajor = EDGE_GEOM_MATRIX_3x4_ROW_MAJOR,        /* the smallest */
    kMatrix4x4RowMajor = EDGE_GEOM_MATRIX_4x4_ROW_MAJOR,
    kMatrix4x4ColumnMajor = EDGE_GEOM_MATRIX_4x4_COLUMN_MAJOR
};

enum EdgeGeomCullingFlavor {
    kCullNone = EDGE_GEOM_CULL_NONE,
    kCullFrustum = EDGE_GEOM_CULL_FRUSTUM,
    kCullBackFacesAndFrustum = EDGE_GEOM_CULL_BACKFACES_AND_FRUSTUM,
    kCullFrontFacesAndFrustum = EDGE_GEOM_CULL_FRONTFACES_AND_FRUSTUM
};

/* Bit depths are for FixedPoint only, one pair for each component.  A component has
   32 bits at most, and all together are whole bytes.  */
struct EdgeGeomSpuVertexAttributeDefinition {
    EdgeGeomSpuVertexAttributeType m_type;
    uint32_t            m_count;                /* components, 1 to 4 */
    EdgeGeomAttributeId m_attributeId;
    uint32_t            m_byteOffset;           /* in the vertex */
    uint32_t            m_fixedPointBitDepthInteger[4];
    uint32_t            m_fixedPointBitDepthFractional[4];
};

struct EdgeGeomSpuVertexFormat {
    uint32_t m_numAttributes;
    uint32_t m_vertexStride;
    EdgeGeomSpuVertexAttributeDefinition m_attributeDefinition[16];

    bool operator==(const EdgeGeomSpuVertexFormat &rhs) const
    {
        return m_numAttributes == rhs.m_numAttributes && m_vertexStride == rhs.m_vertexStride &&
               !memcmp(m_attributeDefinition, rhs.m_attributeDefinition, m_numAttributes * sizeof m_attributeDefinition[0]);
    }
};

struct EdgeGeomRsxVertexAttributeDefinition {
    EdgeGeomRsxVertexAttributeType m_type;
    uint32_t            m_count;
    EdgeGeomAttributeId m_attributeId;
    uint32_t            m_byteOffset;
};

struct EdgeGeomRsxVertexFormat {
    uint32_t m_numAttributes;
    uint32_t m_vertexStride;
    EdgeGeomRsxVertexAttributeDefinition m_attributeDefinition[16];

    bool operator==(const EdgeGeomRsxVertexFormat &rhs) const
    {
        return m_numAttributes == rhs.m_numAttributes && m_vertexStride == rhs.m_vertexStride &&
               !memcmp(m_attributeDefinition, rhs.m_attributeDefinition, m_numAttributes * sizeof m_attributeDefinition[0]);
    }
};

/* False if attributes overlap, leave the vertex, have the same id, or a count or bit
   depth that their type does not allow.  A stride is 255 at most.  */
bool edgeGeomSpuVertexFormatIsValid(const EdgeGeomSpuVertexFormat &vertexFormat);
bool edgeGeomRsxVertexFormatIsValid(const EdgeGeomRsxVertexFormat &vertexFormat);

/* The formats of edgegeom_structs.h that have a number.  Without outFormat the result
   is new memory.  NULL: there is no such number.  */
EdgeGeomSpuVertexFormat *edgeGeomGetSpuVertexFormat(uint32_t formatId, EdgeGeomSpuVertexFormat *outFormat = NULL);
EdgeGeomRsxVertexFormat *edgeGeomGetRsxVertexFormat(uint32_t formatId, EdgeGeomRsxVertexFormat *outFormat = NULL);
/* 255: the format has no number.  */
uint8_t edgeGeomGetSpuVertexFormatId(const EdgeGeomSpuVertexFormat &vertexFormat);
uint8_t edgeGeomGetRsxVertexFormatId(const EdgeGeomRsxVertexFormat &vertexFormat);

/* In bytes.  */
uint32_t edgeGeomGetSpuVertexAttributeSize(const EdgeGeomSpuVertexAttributeDefinition &attr);
uint32_t edgeGeomGetRsxVertexAttributeSize(const EdgeGeomRsxVertexAttributeDefinition &attr);

/* The input of the vertex program for an attribute, 0 to 15.  Position 0, normal 2,
   color 3, instanced color 4, UV0 to UV3 8 to 11, tangent 14, binormal 15.  Set the
   others before a description for the RSX is made.  255: not set.  The formats with a
   number always use the values above.  */
uint8_t edgeGeomGetAttributeSlotIndex(EdgeGeomAttributeId attrId);
void edgeGeomSetAttributeSlotIndex(EdgeGeomAttributeId attrId, uint8_t slotIndex);

/* ---- The order of triangles ---- */

typedef void (*EdgeGeomVertexCacheOptimizerFunc)(const uint32_t *triangles, uint32_t numTriangles, void *userData,
                                                 uint32_t *outTriangles);

/* The costs of a vertex that is not in the cache of finished vertexes, and of one that
   is not among the last ones used.  k1, k2, k3 weigh the misses around a vertex, the
   triangles around it, and how old it will be.  */
struct EdgeGeomKCacheOptimizerUserData {
    float m_fifoMissCost;       /* 4 */
    float m_lruMissCost;        /* 1 */
    float m_k1;                 /* 1 */
    float m_k2;                 /* 0.25 */
    float m_k3;                 /* 0.8 */
};
/* The triangles stay, their order changes.  A triangle can start with another of its
   corners, with the same winding.  userData: the structure above, or NULL for its usual
   values.  The result is never worse than the order of the input.  */
void edgeGeomKCacheOptimizer(const uint32_t *inTriangles, uint32_t numTriangles, void *userData, uint32_t *outTriangles);

/* Tries other values of k1 to k3 and keeps the best result.  More than 100 iterations
   gain little.  */
struct EdgeGeomKCacheOptimizerHillclimberUserData {
    uint32_t m_numIterations;
    EdgeGeomIndexesFlavor m_indexesType;
    uint32_t m_numRsxInputAttributes;
    uint32_t m_numRsxOutputAttributes;
};
void edgeGeomKCacheOptimizerHillclimber(const uint32_t *inTriangles, const uint32_t numTriangles, void *userData,
                                        uint32_t *outTriangles);

/* ---- Parts of a model ---- */

struct EdgeGeomPartitionElementCounts {
    uint32_t m_numTriangles;
    uint32_t m_numVertexes;
    uint32_t m_numMatrices;
    uint32_t m_numBlendedVertexes;
};

/* The bytes of local store that a part needs for data of the program.  Called for each
   triangle.  */
typedef uint32_t (*EdgeGeomCustomPartitionDataSizeFunc)(const EdgeGeomPartitionElementCounts &partitionContents);
/* Writes the commands that a job of the program adds, to a context in other memory.  */
typedef void (*EdgeGeomCustomCommandBufferHoleSizeFunc)(cell::Gcm::CellGcmContext *fakeContext);

struct EdgeGeomPartitionerInput {
    uint32_t  m_numTriangles;
    uint32_t *m_triangleList;                   /* three vertexes for each */
    uint32_t  m_numInputAttributes;             /* of both streams */
    uint32_t  m_numOutputAttributes;
    uint32_t  m_inputVertexStride[2];
    uint32_t  m_outputVertexStride;
    EdgeGeomSkinningFlavor m_skinningFlavor;
    EdgeGeomIndexesFlavor  m_indexListFlavor;
    EdgeGeomMatrixFormat   m_skinningMatrixFormat;
    /* The rest can be 0.  */
    EdgeGeomVertexCacheOptimizerFunc m_cacheOptimizerCallback;
    void     *m_cacheOptimizerUserData;
    EdgeGeomCustomPartitionDataSizeFunc m_customDataSizeCallback;
    float    *m_triangleCentroids;              /* x, y, z of each triangle: more compact parts */
    int32_t  *m_skinningMatrixIndexesPerVertex; /* four for each vertex, -1: not used */
    uint32_t  m_deltaStreamVertexStride;
    uint32_t *m_blendedVertexIndexes;           /* these get parts of their own */
    uint32_t  m_numBlendedVertexes;
    EdgeGeomCustomCommandBufferHoleSizeFunc m_customCommandBufferHoleSizeCallback;
};

/* For all parts one after the other.  Free each array.  */
struct EdgeGeomPartitionerOutput {
    uint32_t  m_numPartitions;
    uint32_t *m_numTrianglesPerPartition;
    uint32_t *m_triangleListOut;                /* numbers of the vertexes in the part */
    uint32_t *m_originalVertexIndexesPerPartition;
    uint32_t *m_numUniqueVertexesPerPartition;
    uint32_t *m_ioBufferSizePerPartition;
};

/* A part needs at most EDGE_GEOM_TOOL_LOCAL_STORE bytes for the I/O and scratch buffers
   and the data of the program, and has at most 2048 vertexes.  */
#define EDGE_GEOM_TOOL_LOCAL_STORE (128 * 1024)
#define EDGE_GEOM_TOOL_MAX_VERTEXES 2048
/* With m_deltaStreamVertexStride the I/O buffer has room for a list of this many blend
   shapes.  For more, call edgeGeomProcessBlendShapes in the job more than once.  The call
   for a whole scene counts all shapes of the scene.  */
#define EDGE_GEOM_TOOL_SHAPES 64
void edgeGeomPartitioner(const EdgeGeomPartitionerInput &dataIn, EdgeGeomPartitionerOutput *dataOut);

void edgeGeomComputeTriangleCentroids(const float *vertexes, uint32_t numFloatsPerVertex, uint16_t positionAttributeIndex,
                                      const uint32_t *triangles, uint32_t numTriangles, float **outTriangleCentroids);

/* The vertexes of the triangles that any blend shape moves, in ascending order.  */
void edgeGeomGetBlendedVertexes(const float *vertexDeltas, uint32_t numVertexes, uint32_t numFloatsPerDelta,
                                const EdgeGeomSpuVertexFormat &deltaFormat, const uint16_t *blendedAttributeIndexes,
                                const EdgeGeomAttributeId *blendedAttributeIds, uint8_t numBlendedAttributes,
                                uint32_t numBlendShapes, const uint32_t *triangles, uint32_t numTriangles,
                                uint32_t **outBlendedVertexIndexes, uint32_t *outNumBlendedVertexes);
bool edgeGeomBlendShapeAffectsSegment(const float *shapeDeltas, uint32_t numFloatsPerDelta,
                                      const EdgeGeomSpuVertexFormat &deltaFormat, const uint16_t *blendedAttributeIndexes,
                                      const EdgeGeomAttributeId *blendedAttributeIds, uint8_t numBlendedAttributes,
                                      const uint32_t *originalVertexIndexes, uint32_t numUniqueVertexes);

/* In bytes, a multiple of 16.  Enough if no triangle is dropped.  */
uint32_t edgeGeomGetCommandBufferHoleSize(uint32_t numOutputAttributes, uint32_t numIndexes,
                                          EdgeGeomCustomCommandBufferHoleSizeFunc customHoleSizeCallback = 0);
/* In 16 bytes, with the extra table.  */
uint32_t edgeGeomGetScratchBufferSizeInQwords(uint32_t numInputAttributes, uint32_t numUniqueVertexes);

/* ---- Buffers ----

   Sizes are in bytes.  Those in an array are for transfers of 16 KB at most, the rest
   are 0.  A source vertex is numFloatsPerSourceVertex floats; attribute i starts at
   float sourceAttributeIndexes[i].  originalVertexIndexes has the source vertex of each
   vertex of the part.  */

/* One EdgeGeomSpuConfigInfo.  It asks for the extra table.  segmentFlags is 0.  */
void edgeGeomMakeSpuConfigInfo(uint32_t numUniqueVertexes, uint32_t numTriangles, uint32_t numInputAttributes,
                               uint8_t segmentFlags, EdgeGeomIndexesFlavor indexListType, EdgeGeomSkinningFlavor skinType,
                               EdgeGeomMatrixFormat skinMatrixFormat, uint8_t inputVertexFormatId,
                               uint8_t secondaryInputVertexFormatId, uint8_t outputVertexFormatId, uint8_t vertexDeltaFormatId,
                               uint32_t commandBufferHoleSize, uint8_t **outSpuConfigInfo);

/* Compressed: triangles can start with another corner.  */
void edgeGeomMakeIndexBuffer(const uint32_t *triangles, uint32_t numTriangles, EdgeGeomIndexesFlavor indexListType,
                             uint8_t **outIndexBuffer, uint16_t outIndexDmaSizes[2]);

/* Fixed point numbers are stored as the difference to the smallest one of the part:
   four int32_t for each such attribute, NULL if there is none.  */
void edgeGeomMakeSpuVertexBuffer(const float *sourceVertexes, uint32_t numFloatsPerSourceVertex,
                                 const uint16_t *sourceAttributeIndexes, const EdgeGeomAttributeId *sourceAttributeIds,
                                 uint8_t numSourceAttributes, const uint32_t *originalVertexIndexes, uint32_t numUniqueVertexes,
                                 const EdgeGeomSpuVertexFormat &vertexFormat, uint8_t **outVertexBuffer,
                                 uint16_t outVertexDmaSizes[3], uint32_t **outFixedPointOffsets, uint32_t *outFixedOffsetsSize);
void edgeGeomMakeRsxVertexBuffer(const float *sourceVertexes, uint32_t numFloatsPerSourceVertex,
                                 const uint16_t *sourceAttributeIndexes, const EdgeGeomAttributeId *sourceAttributeIds,
                                 uint8_t numSourceAttributes, const uint32_t *originalVertexIndexes, uint32_t numUniqueVertexes,
                                 const EdgeGeomRsxVertexFormat &vertexFormat, bool writeBigEndian, uint8_t **outVertexBuffer,
                                 uint32_t *outVertexBufferSize);

/* The weights of a vertex are made to add up to 1.  The job needs two ranges of the
   matrices, one behind the other; the second one can be empty.  */
void edgeGeomMakeSkinningBuffer(const int32_t *matrixIndexes, const float *skinningWeights, EdgeGeomSkinningFlavor skinType,
                                EdgeGeomMatrixFormat skinMatrixFormat, const uint32_t *originalVertexIndexes,
                                uint32_t numUniqueVertexes, uint8_t **outSkinIndexesAndWeights,
                                uint16_t outSkinIndexesAndWeightsDmaSizes[2], uint16_t outSkinMatricesByteOffsets[2],
                                uint16_t outSkinMatricesSizes[2]);

/* Only the vertexes that the shape moves, with the description of their format.  */
void edgeGeomMakeBlendShapeBuffer(const float *shapeDeltas, uint32_t numFloatsPerDelta, const EdgeGeomSpuVertexFormat &deltaFormat,
                                  const uint16_t *blendedAttributeIndexes, const EdgeGeomAttributeId *blendedAttributeIds,
                                  uint8_t numBlendedAttributes, const uint32_t *originalVertexIndexes,
                                  uint32_t numUniqueVertexes, uint8_t **outShapeBuffer, uint16_t *outShapeBufferSize);

/* An EdgeGeomVertexStreamDescription.  */
void edgeGeomMakeSpuStreamDescription(const EdgeGeomSpuVertexFormat &vertexFormat, uint8_t **outStreamDescription,
                                      uint16_t *outStreamDescriptionSize);
void edgeGeomMakeRsxStreamDescription(const EdgeGeomRsxVertexFormat &vertexFormat, uint8_t **outStreamDescription,
                                      uint16_t *outStreamDescriptionSize);

#endif
