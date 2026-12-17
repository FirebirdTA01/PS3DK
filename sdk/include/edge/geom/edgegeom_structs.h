/* edge/geom/edgegeom_structs.h - data that the PPU prepares for a geometry job
   on an SPU (libedgegeom).  The same layout on both processors and on a host.  */
#ifndef PS3DK_EDGEGEOM_STRUCTS_H
#define PS3DK_EDGEGEOM_STRUCTS_H

#include <edge/edge_stdint.h>
#include <edge/edge_stdbool.h>
#include <edge/edge_version.h>
#include <edge/geom/edgegeom_attributes.h>

#if !defined(__cplusplus)
# include <stdbool.h>
#endif

#ifdef _MSC_VER                                 /* for tools */
# define EDGE_GEOM_ALIGNED_(n) __declspec(align(n))
#else
# define EDGE_GEOM_ALIGNED_(n) __attribute__((__aligned__(n)))
#endif

/* edgeGeomCullTriangles: all but NONE also drop triangles outside the view and
   those that cover no sample.  */
#define EDGE_GEOM_CULL_NONE                            0
#define EDGE_GEOM_CULL_FRUSTUM                         1
#define EDGE_GEOM_CULL_BACKFACES_AND_FRUSTUM           2
#define EDGE_GEOM_CULL_FRONTFACES_AND_FRUSTUM          3

/* Low half of indexesFlavorAndSkinningFlavor.  SINGLE_BONE: one byte for each
   vertex, the matrix; else four pairs of matrix and weight (255 is 1.0).  */
#define EDGE_GEOM_SKIN_NONE                            0
#define EDGE_GEOM_SKIN_NO_SCALING                      1
#define EDGE_GEOM_SKIN_UNIFORM_SCALING                 2
#define EDGE_GEOM_SKIN_NON_UNIFORM_SCALING             3
#define EDGE_GEOM_SKIN_SINGLE_BONE_NO_SCALING          4
#define EDGE_GEOM_SKIN_SINGLE_BONE_UNIFORM_SCALING     5
#define EDGE_GEOM_SKIN_SINGLE_BONE_NON_UNIFORM_SCALING 6

/* High half of indexesFlavorAndSkinningFlavor: front faces clockwise or not.  */
#define EDGE_GEOM_INDEXES_U16_TRIANGLE_LIST_CW         0
#define EDGE_GEOM_INDEXES_U16_TRIANGLE_LIST_CCW        1
#define EDGE_GEOM_INDEXES_COMPRESSED_TRIANGLE_LIST_CW  2
#define EDGE_GEOM_INDEXES_COMPRESSED_TRIANGLE_LIST_CCW 3

/* skinningMatrixFormat.  3x4: the first three rows, translation in the last
   column.  4x4 column major is the transposed of 4x4 row major.  */
#define EDGE_GEOM_MATRIX_3x4_ROW_MAJOR                 0
#define EDGE_GEOM_MATRIX_4x4_ROW_MAJOR                 1
#define EDGE_GEOM_MATRIX_4x4_COLUMN_MAJOR              2

/* Vertex formats that need no description: position, normal, tangent, binormal
   in this order, as many as the name has.  255 is a custom format.  */
#define EDGE_GEOM_SPU_VERTEX_FORMAT_F32c3                                  0
#define EDGE_GEOM_SPU_VERTEX_FORMAT_F32c3_X11Y11Z10N_X11Y11Z10N            1
#define EDGE_GEOM_SPU_VERTEX_FORMAT_F32c3_X11Y11Z10N_I16Nc4                2
#define EDGE_GEOM_SPU_VERTEX_FORMAT_F32c3_X11Y11Z10N_X11Y11Z10N_X11Y11Z10N 3
#define EDGE_GEOM_SPU_VERTEX_FORMAT_FIXED_UNITVEC_UNITVEC                  4
#define EDGE_GEOM_SPU_VERTEX_FORMAT_FIXED_UNITVEC_UNITVEC_UNITVEC          5
#define EDGE_GEOM_SPU_VERTEX_FORMAT_EMPTY                                  6

#define EDGE_GEOM_RSX_VERTEX_FORMAT_F32c3                                  0
#define EDGE_GEOM_RSX_VERTEX_FORMAT_F32c3_X11Y11Z10N_X11Y11Z10N            1
#define EDGE_GEOM_RSX_VERTEX_FORMAT_F32c3_X11Y11Z10N_I16Nc4                2
#define EDGE_GEOM_RSX_VERTEX_FORMAT_F32c3_X11Y11Z10N_X11Y11Z10N_X11Y11Z10N 3
#define EDGE_GEOM_RSX_VERTEX_FORMAT_EMPTY                                  4

/* Formats of one attribute.  1 to 7 are the CELL_GCM_VERTEX_ formats.  */
#define EDGE_GEOM_ATTRIBUTE_FORMAT_I16N                1
#define EDGE_GEOM_ATTRIBUTE_FORMAT_F32                 2
#define EDGE_GEOM_ATTRIBUTE_FORMAT_F16                 3
#define EDGE_GEOM_ATTRIBUTE_FORMAT_U8N                 4
#define EDGE_GEOM_ATTRIBUTE_FORMAT_I16                 5
#define EDGE_GEOM_ATTRIBUTE_FORMAT_X11Y11Z10N          6
#define EDGE_GEOM_ATTRIBUTE_FORMAT_U8                  7
/* Input of the SPU only.  FIXED_POINT: the components lie one after the other,
   the first in the highest bits, each with its own number of bits and without
   sign; an offset is added.  UNIT_VECTOR: 24 bits for a vector of length 1.  */
#define EDGE_GEOM_ATTRIBUTE_FORMAT_FIXED_POINT         8
#define EDGE_GEOM_ATTRIBUTE_FORMAT_UNIT_VECTOR         9

/* The result of edgeGeomValidateBufferOrder.  */
#define EDGE_GEOM_VALIDATE_WARNING_VIEWPORT_INFO       0x00000001
#define EDGE_GEOM_VALIDATE_WARNING_LOCAL_TO_WORLD      0x00000002
#define EDGE_GEOM_VALIDATE_WARNING_SPU_CONFIG_INFO     0x00000004
#define EDGE_GEOM_VALIDATE_WARNING_FIXED_OFFSETS       0x00000008
#define EDGE_GEOM_VALIDATE_WARNING_CUSTOM_INPUT_FORMAT 0x00000010
#define EDGE_GEOM_VALIDATE_WARNING_FAST_PATH           0x00000020
#define EDGE_GEOM_VALIDATE_WARNING_MASK                0x0000ffff
#define EDGE_GEOM_VALIDATE_ERROR_SKINNING_MATRICES     0x00010000
#define EDGE_GEOM_VALIDATE_ERROR_SKINNING_WEIGHTS      0x00020000
#define EDGE_GEOM_VALIDATE_ERROR_INDEXES               0x00040000
#define EDGE_GEOM_VALIDATE_ERROR_CUSTOM_OUTPUT_FORMAT  0x00080000
#define EDGE_GEOM_VALIDATE_ERROR_FAST_PATH             0x00100000
#define EDGE_GEOM_VALIDATE_ERROR_CUSTOM_INPUT_FORMAT   0x00200000
#define EDGE_GEOM_VALIDATE_ERROR_VERTEXES              0x00400000
#define EDGE_GEOM_VALIDATE_ERROR_MASK                  0xffff0000

/* High half of flagsAndUniformTableCount.  The extra table is needed by culling,
   skinning and blend shapes.  Do not set the first flag.  */
#define EDGE_GEOM_FLAG_STATIC_GEOMETRY_FAST_PATH       0x10
#define EDGE_GEOM_FLAG_INCLUDES_EXTRA_UNIFORM_TABLE    0x80

/* Added to an address that edgeGeomAllocateOutputSpace gets in place of an
   EdgeGeomOutputBufferInfo: the output goes to that address.  */
#define EDGE_GEOM_DIRECT_OUTPUT_TO_LOCAL_MEMORY        2
#define EDGE_GEOM_DIRECT_OUTPUT_TO_MAIN_MEMORY         3

typedef struct EDGE_GEOM_ALIGNED_(16) EdgeGeomSpuConfigInfo {
    uint8_t  flagsAndUniformTableCount;      /* flags | tables - 1 */
    uint8_t  commandBufferHoleSize;          /* in 16 bytes */
    uint8_t  inputVertexFormatId;
    uint8_t  secondaryInputVertexFormatId;
    uint8_t  outputVertexFormatId;
    uint8_t  vertexDeltaFormatId;            /* not used */
    uint8_t  indexesFlavorAndSkinningFlavor; /* indexes << 4 | skinning */
    uint8_t  skinningMatrixFormat;
    uint16_t numVertexes;
    uint16_t numIndexes;
    /* Where the RSX finds the indexes if they are used as they are: offset, with
       the location in bit 0.  0xffffffff: they come from the SPU.  */
    uint32_t indexesOffset;
} EdgeGeomSpuConfigInfo;

/* One part of a model with all that its job needs, as the tool library makes
   it.  The SPU functions do not read it.  Sizes are in bytes.  */
typedef struct EDGE_GEOM_ALIGNED_(16) EdgeGeomPpuConfigInfo {
    EdgeGeomSpuConfigInfo spuConfigInfo;
    voidptr32_t   indexes;
    uint16_t      indexesSizes[2];
    voidptr32_t   spuVertexes[2];
    uint16_t      spuVertexesSizes[6];
    voidptr32_t   rsxOnlyVertexes;
    uint32_t      rsxOnlyVertexesSize;
    uint16_t      skinMatricesByteOffsets[2];
    uint16_t      skinMatricesSizes[2];
    uint16_t      skinIndexesAndWeightsSizes[2];
    voidptr32_t   skinIndexesAndWeights;
    uint32_t      ioBufferSize;
    uint32_t      scratchSizeInQwords;
    uint32_t      numBlendShapes;
    uint16ptr32_t blendShapeSizes;
    uint32ptr32_t blendShapes;
    uint32_t      fixedOffsetsSize[2];
    voidptr32_t   fixedOffsets[2];
    voidptr32_t   spuInputStreamDescs[2];
    voidptr32_t   spuOutputStreamDesc;
    voidptr32_t   rsxOnlyStreamDesc;
    uint16_t      spuInputStreamDescSizes[2];
    uint16_t      spuOutputStreamDescSize;
    uint16_t      rsxOnlyStreamDescSize;
} EdgeGeomPpuConfigInfo;

/* The description of a vertex format: a head, then numAttributes attribute
   blocks, then one fixed block for each attribute in FIXED_POINT.  Its size is
   (numBlocks + 1) * 8 bytes.  */
typedef struct EdgeGeomAttributeBlock {
    uint8_t offset;                 /* in the vertex */
    uint8_t format;                 /* EDGE_GEOM_ATTRIBUTE_FORMAT_ */
    uint8_t componentCount;
    uint8_t edgeAttributeId;        /* EDGE_GEOM_ATTRIBUTE_ID_ */
    uint8_t size;
    uint8_t vertexProgramSlotIndex; /* output: attribute of the vertex program */
    uint8_t fixedBlockOffset;       /* bytes from the first block to the fixed block */
    uint8_t padding;
} EdgeGeomAttributeBlock;

typedef struct EdgeGeomAttributeFixedBlock {
    uint8_t integer0, mantissa0;
    uint8_t integer1, mantissa1;
    uint8_t integer2, mantissa2;
    uint8_t integer3, mantissa3;
} EdgeGeomAttributeFixedBlock;

typedef union EdgeGeomGenericBlock {
    EdgeGeomAttributeBlock attributeBlock;
    EdgeGeomAttributeFixedBlock fixedBlock;
} EdgeGeomGenericBlock;

typedef struct EDGE_GEOM_ALIGNED_(16) EdgeGeomVertexStreamDescription {
    uint8_t numAttributes;
    uint8_t stride;
    uint8_t numBlocks;
    uint8_t padding[5];
    EdgeGeomGenericBlock blocks[0];
} EdgeGeomVertexStreamDescription;

typedef struct EDGE_GEOM_ALIGNED_(16) EdgeGeomBlendShapeInfo {
    uint64_t dmaTag;                /* size << 32 | address */
    float    alpha;
    uint32_t padding;
} EdgeGeomBlendShapeInfo;

/* The values of cellGcmSetScissor, cellGcmSetViewport and cellGcmSetSurface that
   the RSX draws with.  The matrix has its rows one after the other.  */
typedef struct EDGE_GEOM_ALIGNED_(16) EdgeGeomViewportInfo {
    uint16_t scissorArea[4];
    float    depthRange[2];
    float    viewProjectionMatrix[16];
    float    viewportScales[4];
    float    viewportOffsets[4];
    uint8_t  sampleFlavor;          /* the antialias value of the surface */
    uint8_t  pad[15];
} EdgeGeomViewportInfo;

/* Three rows of four.  */
typedef struct EDGE_GEOM_ALIGNED_(16) EdgeGeomLocalToWorldMatrix {
    float matrixData[12];
} EdgeGeomLocalToWorldMatrix;

/* Output memory for all SPUs of a frame.  Reset currentEa for each frame.  */
typedef struct EDGE_GEOM_ALIGNED_(128) EdgeGeomSharedBufferInfo {
    uint32_t startEa, startOffset;  /* the same place for the PPU and the RSX */
    uint32_t endEa;
    uint32_t currentEa;             /* the next free byte */
    uint32_t locationId;            /* CELL_GCM_LOCATION_ */
    uint32_t failedAllocSize;       /* bytes that did not fit */
    uint32_t pad1[2];
    uint32_t pad2[24];
} EdgeGeomSharedBufferInfo;

/* Output memory for one SPU, used again after the RSX has drawn: the RSX writes
   how far it is to the label.  Set the label to endEa and cachedFree to 0.  */
typedef struct EDGE_GEOM_ALIGNED_(128) EdgeGeomRingBufferInfo {
    uint32_t startEa, startOffset;
    uint32_t endEa;
    uint32_t currentEa;
    uint32_t locationId;
    uint32_t rsxLabelEa;
    uint32_t cachedFree;
    uint32_t pad[25];
} EdgeGeomRingBufferInfo;

/* A buffer with startEa == endEa is not there.  With both, the shared one takes
   what does not fit into the ring.  */
typedef struct EDGE_GEOM_ALIGNED_(128) EdgeGeomOutputBufferInfo {
    EdgeGeomSharedBufferInfo sharedInfo;
    EdgeGeomRingBufferInfo   ringInfo[6];   /* one for each SPU */
} EdgeGeomOutputBufferInfo;

/* What edgeGeomAllocateOutputSpace gave.  */
typedef struct EDGE_GEOM_ALIGNED_(16) EdgeGeomAllocationInfo {
    uint32_t ea, offset;            /* the next free byte, for PPU and RSX */
    uint32_t location;
    uint32_t endEa;                 /* ring buffer only, as the next two */
    uint32_t rsxLabelEa;
    bool     wrapped;
    bool     isVertexData;          /* vertexes or indexes were put here */
    uint8_t  pad[10];
} EdgeGeomAllocationInfo;

typedef struct EDGE_GEOM_ALIGNED_(16) EdgeGeomLocation {
    uint32_t ea, offset;
    uint32_t location;
    uint32_t pad;
} EdgeGeomLocation;

/* Counts of edgeGeomCullTriangles and edgeGeomCullOccludedTriangles, which add
   to them.  A triangle can fail more than one test.  */
typedef struct EDGE_GEOM_ALIGNED_(16) EdgeGeomCullingResults {
    uint16_t numOccludedTriangles;
    uint16_t numOutsideFrustumTriangles;
    uint16_t numNoPixelTriangles;
    uint16_t numBackFacingTriangles;
    uint16_t totalNumCulledTriangles;
    uint16_t pad[3];
} EdgeGeomCullingResults;

#endif
