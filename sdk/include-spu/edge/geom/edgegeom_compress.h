/* edge/geom/edgegeom_compress.h - for a function of the program that packs its
   own vertex format (EdgeGeomCompressVertexStreamCallback).  As in
   edgegeom_decompress.h, but INIT_GLOBAL_COMMON takes (ctx, numVertexes,
   outVertexes), the third argument of the attributes is their size in bytes,
   LOOP_START packs all vertexes, and there is no LOAD_COMMON and no FINALIZE.  */
#ifndef PS3DK_EDGEGEOM_COMPRESS_H
#define PS3DK_EDGEGEOM_COMPRESS_H

#include <edge/geom/edgegeom_stream.h>

#define EDGE_GEOM_COMPRESS_INIT_GLOBAL_COMMON(ctx, numVertexes, outVertexes) \
    Ps3dkEdgeGeomStream ps3dk_out_; \
    EdgeGeomSpuContext *const ps3dk_out_ctx_ = (ctx); \
    void *const ps3dk_out_vertexes_ = (outVertexes); \
    const uint32_t ps3dk_out_count_ = (numVertexes)
#define EDGE_GEOM_COMPRESS_INIT_GLOBAL(stride) ps3dkEdgeGeomStreamStart(&ps3dk_out_, (stride))

#define PS3DK_EDGE_GEOM_OUT_(format, attribute, offset, components, size) \
    ((void)ps3dkEdgeGeomStreamAdd(&ps3dk_out_, EDGE_GEOM_ATTRIBUTE_FORMAT_##format, (attribute), (offset), (components), (size)))
#define EDGE_GEOM_COMPRESS_INIT_F32(attribute, offset, size) \
    PS3DK_EDGE_GEOM_OUT_(F32, attribute, offset, (size) / 4, size)
#define EDGE_GEOM_COMPRESS_INIT_F16(attribute, offset, size) \
    PS3DK_EDGE_GEOM_OUT_(F16, attribute, offset, (size) / 2, size)
#define EDGE_GEOM_COMPRESS_INIT_U8(attribute, offset, size) \
    PS3DK_EDGE_GEOM_OUT_(U8, attribute, offset, (size) / 1, size)
#define EDGE_GEOM_COMPRESS_INIT_I16(attribute, offset, size) \
    PS3DK_EDGE_GEOM_OUT_(I16, attribute, offset, (size) / 2, size)
#define EDGE_GEOM_COMPRESS_INIT_U8N(attribute, offset, size) \
    PS3DK_EDGE_GEOM_OUT_(U8N, attribute, offset, (size) / 1, size)
#define EDGE_GEOM_COMPRESS_INIT_I16N(attribute, offset, size) \
    PS3DK_EDGE_GEOM_OUT_(I16N, attribute, offset, (size) / 2, size)
#define EDGE_GEOM_COMPRESS_INIT_X11Y11Z10N(attribute, offset, size) \
    PS3DK_EDGE_GEOM_OUT_(X11Y11Z10N, attribute, offset, 3, size)

#define EDGE_GEOM_COMPRESS_LOOP_START() \
    ps3dkEdgeGeomPack(ps3dk_out_ctx_, &ps3dk_out_.head, ps3dk_out_vertexes_, ps3dk_out_count_)
#define EDGE_GEOM_COMPRESS_LOOP_END()  ((void)0)
#define EDGE_GEOM_COMPRESS_LOOP_DONE() 1

#define EDGE_GEOM_COMPRESS_LOOP_F32(attribute) ((void)(attribute))
#define EDGE_GEOM_COMPRESS_LOOP_F16(attribute) ((void)(attribute))
#define EDGE_GEOM_COMPRESS_LOOP_U8(attribute) ((void)(attribute))
#define EDGE_GEOM_COMPRESS_LOOP_I16(attribute) ((void)(attribute))
#define EDGE_GEOM_COMPRESS_LOOP_U8N(attribute) ((void)(attribute))
#define EDGE_GEOM_COMPRESS_LOOP_I16N(attribute) ((void)(attribute))
#define EDGE_GEOM_COMPRESS_LOOP_X11Y11Z10N(attribute) ((void)(attribute))

#endif
