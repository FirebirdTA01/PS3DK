/* edge/geom/edgegeom.h - geometry on the SPU for the RSX (libedgegeom.a):
   unpack vertexes, blend shapes, skin, drop triangles that will not be seen,
   pack and output.

   The vertexes are worked on in uniform tables: one for each attribute, with a
   quadword of four floats for each vertex.  The tables are in the scratch
   buffer.  Input, indexes and output share the I/O buffer; the free pointer
   marks the end of what is in use.  Call the functions in the order of this
   file; those that are not needed can be left out.

   Guide: docs/edge-geometry.md.  */
#ifndef PS3DK_EDGEGEOM_H
#define PS3DK_EDGEGEOM_H

#include <stdint.h>
#include <stdbool.h>
#include <spu_intrinsics.h>
#include <cell/gcm_spu.h>
#include <edge/geom/edgegeom_structs.h>
#include <edge/edge_assert.h>
#include <edge/edge_dma.h>
#include <edge/edge_printf.h>

#ifdef __cplusplus
extern "C" {
# define EDGE_GEOM_OR_(value) = value
#else
# define EDGE_GEOM_OR_(value)
#endif

typedef struct EdgeGeomSpuContext EdgeGeomSpuContext;

/* Functions of the program for formats that have the number 255 and above all
   descriptions.  Their results are not used, except that of the stride.  */
typedef uint32_t (*EdgeGeomGetOutputVertexStrideCallback)(EdgeGeomSpuContext *ctx, uint32_t outputFormatId);
typedef uint32_t (*EdgeGeomDecompressVertexStreamCallback)(EdgeGeomSpuContext *ctx, const void *vertexes,
    uint32_t numVertexes, const void *fixedOffsets, uint32_t inputFormatId);
typedef uint32_t (*EdgeGeomBlendVertexStreamCallback)(EdgeGeomSpuContext *ctx, const void *vertexes,
    uint32_t numVertexes, const void *fixedOffsets, uint32_t deltaFormatId, float alpha);
typedef uint32_t (*EdgeGeomCompressVertexStreamCallback)(EdgeGeomSpuContext *ctx, uint32_t numVertexes,
    void *outVertexes, uint32_t outputFormatId);
typedef uint32_t (*EdgeGeomSetVertexDataArraysCallback)(EdgeGeomSpuContext *ctx, uint32_t outputFormatId,
    CellGcmContextData *gcmCtx, uint32_t outputLocation, uint32_t vertexOffset);
/* In place of the transformation to the screen before culling.  */
typedef void (*EdgeGeomTransformVertexesForCullCallback)(EdgeGeomSpuContext *ctx, void *userData);

/* Custom formats: a description or a function for each; a function goes first.  */
typedef struct EdgeGeomCustomVertexFormatInfo {
    EdgeGeomVertexStreamDescription       *inputStreamDescA;
    EdgeGeomVertexStreamDescription       *inputStreamDescB;
    EdgeGeomVertexStreamDescription       *outputStreamDesc;
    EdgeGeomVertexStreamDescription       *blendStreamDesc;
    EdgeGeomDecompressVertexStreamCallback decompressInputCallbackA;
    EdgeGeomDecompressVertexStreamCallback decompressInputCallbackB;
    EdgeGeomBlendVertexStreamCallback      decompressBlendCallback;
    EdgeGeomGetOutputVertexStrideCallback  outputStrideCallback;
    EdgeGeomCompressVertexStreamCallback   compressOutputCallback;
    EdgeGeomSetVertexDataArraysCallback    setVertexDataArraysCallback;
} EdgeGeomCustomVertexFormatInfo;

typedef struct EdgeGeomCustomTransformVertexesForCullCallbackInfo {
    EdgeGeomTransformVertexesForCullCallback transformCallback;
    void *transformCallbackUserData;
} EdgeGeomCustomTransformVertexesForCullCallbackInfo;

/* The state of one job.  Use the functions below; the fields can change.  */
struct EDGE_GEOM_ALIGNED_(16) EdgeGeomSpuContext {
    EdgeGeomSpuConfigInfo          spuConfigInfo;
    EdgeGeomLocalToWorldMatrix     localToWorldMatrix;
    EdgeGeomViewportInfo           viewportInfo;
    EdgeGeomCustomVertexFormatInfo customFormatInfo;
    EdgeGeomCustomTransformVertexesForCullCallbackInfo transformForCullCallbackInfo;
    qword   *uniformTables[16];
    uint8_t  uniformTableAttributeIds[16];
    qword   *positionTable, *normalTable, *tangentTable, *binormalTable;
    uint8_t *freePtr;
    uint8_t *indexes;               /* the index table */
    uint8_t *compressedVertexes;
    uint32_t inputDmaTag, outputDmaTag;
    uint32_t scratchBufferBase, scratchBufferEnd;
    uint32_t ioBufferBase, ioBufferEnd;
    uint32_t gcmControlEa;
    uint16_t numIndexes;
    uint16_t hasViewport;
};

/* The viewport and the matrix are for culling.  The free pointer is set to the
   end of the I/O buffer; edgeGeomSetFreePtr is for the end of the input.  */
void edgeGeomInitialize(EdgeGeomSpuContext *ctx, const EdgeGeomSpuConfigInfo *spuConfigInfo,
    void *scratchBuffer, uint32_t scratchBufferSize, void *ioBuffer, uint32_t ioBufferSize, uint32_t dmaTag,
    const EdgeGeomViewportInfo *inViewportInfo EDGE_GEOM_OR_(0),
    const EdgeGeomLocalToWorldMatrix *inLocalToWorldMatrix EDGE_GEOM_OR_(0),
    const EdgeGeomCustomVertexFormatInfo *customFormatInfo EDGE_GEOM_OR_(0),
    const EdgeGeomCustomTransformVertexesForCullCallbackInfo *customTransformInfo EDGE_GEOM_OR_(0),
    uint32_t gcmControlEa EDGE_GEOM_OR_(0));
/* Waits for the transfers of the job.  */
void edgeGeomFinalize(EdgeGeomSpuContext *ctx);

/* 0 if no input overwrites another one that is still needed.  */
uint32_t edgeGeomValidateBufferOrder(const void *pOutputStreamDesc, const void *pIndexes,
    const void *pSkinMatrices, const void *pSkinWeights, const void *pVertexesA, const void *pVertexesB,
    const void *pViewportInfo, const void *pLocalToWorld, const void *pSpuConfigInfo,
    const void *pFixedOffsetsA, const void *pFixedOffsetsB, const void *pInputStreamDescA,
    const void *pInputStreamDescB);

EdgeGeomSpuConfigInfo *edgeGeomGetSpuConfigInfo(EdgeGeomSpuContext *ctx);
EdgeGeomViewportInfo *edgeGeomGetViewportInfo(EdgeGeomSpuContext *ctx);
EdgeGeomLocalToWorldMatrix *edgeGeomGetLocalToWorldMatrix(EdgeGeomSpuContext *ctx);

/* Uniform tables by number, or by attribute (NULL if there is none).  Assign
   gives an attribute the first table that has none; Assign and Unassign return
   its number, or -1.  */
qword *edgeGeomGetUniformTable(EdgeGeomSpuContext *ctx, uint32_t index);
qword *edgeGeomGetUniformTableByAttribute(EdgeGeomSpuContext *ctx, EdgeGeomAttributeId attrId);
qword **edgeGeomGetUniformTables(EdgeGeomSpuContext *ctx);
uint32_t edgeGeomGetUniformTableCount(EdgeGeomSpuContext *ctx);
int32_t edgeGeomAssignUniformTable(EdgeGeomSpuContext *ctx, EdgeGeomAttributeId attrId);
int32_t edgeGeomUnassignUniformTable(EdgeGeomSpuContext *ctx, EdgeGeomAttributeId attrId);

/* The tables that skinning and culling use.  */
qword *edgeGeomGetPositionUniformTable(EdgeGeomSpuContext *ctx);
void edgeGeomSetPositionUniformTable(EdgeGeomSpuContext *ctx, qword *table);
qword *edgeGeomGetNormalUniformTable(EdgeGeomSpuContext *ctx);
void edgeGeomSetNormalUniformTable(EdgeGeomSpuContext *ctx, qword *table);
qword *edgeGeomGetTangentUniformTable(EdgeGeomSpuContext *ctx);
void edgeGeomSetTangentUniformTable(EdgeGeomSpuContext *ctx, qword *table);
qword *edgeGeomGetBinormalUniformTable(EdgeGeomSpuContext *ctx);
void edgeGeomSetBinormalUniformTable(EdgeGeomSpuContext *ctx, qword *table);
/* The last table.  After culling: x, y on the screen; z: bits 31 to 26 are set
   if the vertex is below the least z, x, y and above the greatest x, y, z;
   w: bit 31 is set if w > 0, bits 30 to 16 and 15 to 0 are x and y on the grid
   of samples.  */
qword *edgeGeomGetTransformUniformTable(EdgeGeomSpuContext *ctx);

uint16_t *edgeGeomGetIndexTable(EdgeGeomSpuContext *ctx);
uint16_t edgeGeomGetIndexCount(const EdgeGeomSpuContext *ctx);
void edgeGeomSetIndexCount(EdgeGeomSpuContext *ctx, uint16_t count);
uint16_t edgeGeomGetVertexCount(const EdgeGeomSpuContext *ctx);
void edgeGeomSetVertexCount(EdgeGeomSpuContext *ctx, uint16_t count);
void *edgeGeomGetFreePtr(EdgeGeomSpuContext *ctx);
void edgeGeomSetFreePtr(EdgeGeomSpuContext *ctx, const void *ptr);

/* Into the uniform tables; components that a format does not have are 0, 0, 0, 1.
   Frees the input.  fixedOffsets: four int32_t for each FIXED_POINT attribute,
   in units of the last bit of the number.  */
void edgeGeomDecompressVertexes(EdgeGeomSpuContext *ctx, const void *vertexesA, const void *fixedOffsetsA,
    const void *vertexesB EDGE_GEOM_OR_(0), const void *fixedOffsetsB EDGE_GEOM_OR_(0));
/* Adds shapes: numShapes EdgeGeomBlendShapeInfo in main memory.  */
void edgeGeomProcessBlendShapes(EdgeGeomSpuContext *ctx, uint32_t numShapes, uint32_t shapeInfosEa);
/* Length 1 for x, y, z; w stays.  */
void edgeGeomNormalizeUniformTable(qword *pUniform, int32_t vertexCount);
/* Changes the matrices.  Frees them and the weights.  */
void edgeGeomSkinVertexes(EdgeGeomSpuContext *ctx, void *matrices, uint32_t matrixCount, void *indexesAndWeights);
/* The free pointer must be at the end of the indexes; after it, at the end of
   the index table, which can be longer.  */
void edgeGeomDecompressIndexes(EdgeGeomSpuContext *ctx, const void *indexes);
/* OUT = MATRIX * IN with the rows of a 4x4 matrix; OUT can be IN.  */
void edgeGeomTransformVertexes(uint32_t numVertexes, void *inVertexes, void *outVertexes, void *matrix);

/* Both make the index table shorter and return the number of indexes left.
   indexBias is added to the indexes to find the vertex.  Occluders: up to
   eight, each four corners of four floats in main memory, in the view.  */
uint32_t edgeGeomCullOccludedTriangles(EdgeGeomSpuContext *ctx, uint32_t occludersCount, uint32_t occludersEa,
    int32_t indexBias EDGE_GEOM_OR_(0), EdgeGeomCullingResults *detailedResults EDGE_GEOM_OR_(0));
uint32_t edgeGeomCullTriangles(EdgeGeomSpuContext *ctx, uint32_t cullingFlavor,
    int32_t indexBias EDGE_GEOM_OR_(0), EdgeGeomCullingResults *detailedResults EDGE_GEOM_OR_(0));

/* Bytes for the indexes and vertexes of this job.  */
uint32_t edgeGeomCalculateDefaultOutputSize(EdgeGeomSpuContext *ctx, uint32_t numIndexes);
uint32_t edgeGeomGetOutputVertexStride(EdgeGeomSpuContext *ctx, uint32_t outputFormatId);
/* Waits for the RSX if only a ring buffer is there.  Use one allocation for a
   job: a second one can wait forever.  */
bool edgeGeomAllocateOutputSpace(EdgeGeomSpuContext *ctx, uint32_t outputBufferInfoEa, uint32_t allocSize,
    EdgeGeomAllocationInfo *outInfo, uint32_t spuId);
bool edgeGeomIsAllocatedFromRingBuffer(EdgeGeomAllocationInfo *info);
void edgeGeomOutputIndexes(EdgeGeomSpuContext *ctx, uint32_t numIndexes, EdgeGeomAllocationInfo *info,
    EdgeGeomLocation *outLoc);
void *edgeGeomCompressVertexes(EdgeGeomSpuContext *ctx);
void edgeGeomOutputVertexes(EdgeGeomSpuContext *ctx, EdgeGeomAllocationInfo *info, EdgeGeomLocation *outLoc);

/* The commands that draw the output go into a hole that the PPU left in the
   command buffer: 16 * commandBufferHoleSize bytes, aligned to 16, with a jump
   to itself at its start and at each multiple of 128 bytes.  */
void edgeGeomBeginCommandBufferHole(EdgeGeomSpuContext *ctx, CellGcmContextData *gcmCtx, uint32_t holeEa,
    EdgeGeomAllocationInfo *infos, uint32_t numInfos);
void edgeGeomSetVertexDataArrays(EdgeGeomSpuContext *ctx, CellGcmContextData *gcmCtx, EdgeGeomLocation *vtxLoc);
void edgeGeomEndCommandBufferHole(EdgeGeomSpuContext *ctx, CellGcmContextData *gcmCtx, uint32_t holeEa,
    EdgeGeomAllocationInfo *infos, uint32_t numInfos);

/* Takes SIZE bytes of an allocation.  */
static inline void edgeGeomUseOutputSpace(EdgeGeomAllocationInfo *info, uint32_t size, uint32_t *ea, uint32_t *offset)
{
    *ea = info->ea;
    *offset = info->offset;
    info->ea += size;
    info->offset += size;
}

/* For <edge/geom/edgegeom_decompress.h> and _compress.h.  */
void ps3dkEdgeGeomUnpack(EdgeGeomSpuContext *ctx, const EdgeGeomVertexStreamDescription *format,
    const void *vertexes, uint32_t numVertexes, const void *fixedOffsets);
void ps3dkEdgeGeomPack(EdgeGeomSpuContext *ctx, const EdgeGeomVertexStreamDescription *format,
    void *vertexes, uint32_t numVertexes);

#ifdef __cplusplus
}
#endif

#endif
