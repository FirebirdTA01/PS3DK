/* For edgegeom_decompress.h and edgegeom_compress.h: puts together the
   description of a vertex format.  */
#ifndef PS3DK_EDGEGEOM_STREAM_H
#define PS3DK_EDGEGEOM_STREAM_H

#include <edge/geom/edgegeom.h>

#define PS3DK_EDGE_GEOM_STREAM_ATTRIBUTES 16

/* The attribute blocks, then the fixed blocks.  The first block is at byte 8,
   inside of sizeof the description.  */
typedef union __attribute__((aligned(16))) Ps3dkEdgeGeomStream {
    EdgeGeomVertexStreamDescription head;
    uint8_t bytes[8 + 2 * PS3DK_EDGE_GEOM_STREAM_ATTRIBUTES * sizeof(EdgeGeomGenericBlock)];
} Ps3dkEdgeGeomStream;

static inline void ps3dkEdgeGeomStreamStart(Ps3dkEdgeGeomStream *stream, uint32_t stride)
{
    stream->head.numAttributes = 0;
    stream->head.numBlocks = 0;
    stream->head.stride = (uint8_t)stride;
}

static inline EdgeGeomAttributeFixedBlock *ps3dkEdgeGeomStreamAdd(Ps3dkEdgeGeomStream *stream, uint32_t format,
    uint32_t attribute, uint32_t offset, uint32_t components, uint32_t size)
{
    const uint32_t i = stream->head.numAttributes++;
    EdgeGeomGenericBlock *const blocks = stream->head.blocks;
    EdgeGeomAttributeBlock *const block = &blocks[i].attributeBlock;
    EDGE_ASSERT(i < PS3DK_EDGE_GEOM_STREAM_ATTRIBUTES);
    stream->head.numBlocks = PS3DK_EDGE_GEOM_STREAM_ATTRIBUTES + i + 1;
    block->offset = (uint8_t)offset;
    block->format = (uint8_t)format;
    block->componentCount = (uint8_t)components;
    block->edgeAttributeId = (uint8_t)attribute;
    block->size = (uint8_t)size;
    block->vertexProgramSlotIndex = 0;
    block->fixedBlockOffset = (uint8_t)((PS3DK_EDGE_GEOM_STREAM_ATTRIBUTES + i) * sizeof(EdgeGeomGenericBlock));
    block->padding = 0;
    return &blocks[PS3DK_EDGE_GEOM_STREAM_ATTRIBUTES + i].fixedBlock;
}

#endif
