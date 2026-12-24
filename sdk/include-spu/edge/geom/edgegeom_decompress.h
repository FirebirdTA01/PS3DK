/* edge/geom/edgegeom_decompress.h - for a function of the program that unpacks
   its own vertex format (EdgeGeomDecompressVertexStreamCallback):

       EDGE_GEOM_DECOMPRESS_INIT_GLOBAL_COMMON(ctx, vertexes, numVertexes, fixedOffsets);
       EDGE_GEOM_DECOMPRESS_INIT_GLOBAL(16);                                    // bytes of a vertex
       EDGE_GEOM_DECOMPRESS_INIT_F32(EDGE_GEOM_ATTRIBUTE_ID_POSITION, 0, 3);    // offset, components
       EDGE_GEOM_DECOMPRESS_INIT_F16(EDGE_GEOM_ATTRIBUTE_ID_UV0, 12, 2);
       EDGE_GEOM_DECOMPRESS_LOAD_COMMON();
       do {
           EDGE_GEOM_DECOMPRESS_LOOP_START();
           EDGE_GEOM_DECOMPRESS_LOOP_F32(EDGE_GEOM_ATTRIBUTE_ID_POSITION);
           EDGE_GEOM_DECOMPRESS_LOOP_F16(EDGE_GEOM_ATTRIBUTE_ID_UV0);
           EDGE_GEOM_DECOMPRESS_LOOP_END();
       } while (!EDGE_GEOM_DECOMPRESS_LOOP_DONE());
       EDGE_GEOM_DECOMPRESS_FINALIZE_F32(EDGE_GEOM_ATTRIBUTE_ID_POSITION);
       EDGE_GEOM_DECOMPRESS_FINALIZE_F16(EDGE_GEOM_ATTRIBUTE_ID_UV0);

   The lines before the loop describe the format; LOAD_COMMON unpacks all
   vertexes, and the others do nothing.  So the loop runs once, and code that a
   program puts into it runs once too.  */
#ifndef PS3DK_EDGEGEOM_DECOMPRESS_H
#define PS3DK_EDGEGEOM_DECOMPRESS_H

#include <edge/geom/edgegeom_stream.h>

#define EDGE_GEOM_DECOMPRESS_INIT_GLOBAL_COMMON(ctx, vertexes, numVertexes, fixedOffsets) \
    Ps3dkEdgeGeomStream ps3dk_in_; \
    EdgeGeomSpuContext *const ps3dk_in_ctx_ = (ctx); \
    const void *const ps3dk_in_vertexes_ = (vertexes), *const ps3dk_in_offsets_ = (fixedOffsets); \
    const uint32_t ps3dk_in_count_ = (numVertexes)
#define EDGE_GEOM_DECOMPRESS_INIT_GLOBAL(stride) ps3dkEdgeGeomStreamStart(&ps3dk_in_, (stride))

#define PS3DK_EDGE_GEOM_IN_(format, attribute, offset, components, size) \
    ((void)ps3dkEdgeGeomStreamAdd(&ps3dk_in_, EDGE_GEOM_ATTRIBUTE_FORMAT_##format, (attribute), (offset), (components), (size)))
#define EDGE_GEOM_DECOMPRESS_INIT_F32(attribute, offset, components) \
    PS3DK_EDGE_GEOM_IN_(F32, attribute, offset, components, 4 * (components))
#define EDGE_GEOM_DECOMPRESS_INIT_F16(attribute, offset, components) \
    PS3DK_EDGE_GEOM_IN_(F16, attribute, offset, components, 2 * (components))
#define EDGE_GEOM_DECOMPRESS_INIT_U8(attribute, offset, components) \
    PS3DK_EDGE_GEOM_IN_(U8, attribute, offset, components, 1 * (components))
#define EDGE_GEOM_DECOMPRESS_INIT_I16(attribute, offset, components) \
    PS3DK_EDGE_GEOM_IN_(I16, attribute, offset, components, 2 * (components))
#define EDGE_GEOM_DECOMPRESS_INIT_U8N(attribute, offset, components) \
    PS3DK_EDGE_GEOM_IN_(U8N, attribute, offset, components, 1 * (components))
#define EDGE_GEOM_DECOMPRESS_INIT_I16N(attribute, offset, components) \
    PS3DK_EDGE_GEOM_IN_(I16N, attribute, offset, components, 2 * (components))
#define EDGE_GEOM_DECOMPRESS_INIT_X11Y11Z10N(attribute, offset, components) \
    PS3DK_EDGE_GEOM_IN_(X11Y11Z10N, attribute, offset, components, 4)
#define EDGE_GEOM_DECOMPRESS_INIT_UNIT_VECTOR(attribute, offset, components) \
    PS3DK_EDGE_GEOM_IN_(UNIT_VECTOR, attribute, offset, components, 3)
/* I and M: the bits before and after the point of each component.  */
#define EDGE_GEOM_DECOMPRESS_INIT_FIXED_POINT(attribute, offset, components, i1, m1, i2, m2, i3, m3, i4, m4) \
    (*ps3dkEdgeGeomStreamAdd(&ps3dk_in_, EDGE_GEOM_ATTRIBUTE_FORMAT_FIXED_POINT, (attribute), (offset), (components), \
         ((i1) + (m1) + (i2) + (m2) + (i3) + (m3) + (i4) + (m4)) / 8) = \
         (EdgeGeomAttributeFixedBlock){ i1, m1, i2, m2, i3, m3, i4, m4 })

#define EDGE_GEOM_DECOMPRESS_LOAD_COMMON() \
    ps3dkEdgeGeomUnpack(ps3dk_in_ctx_, &ps3dk_in_.head, ps3dk_in_vertexes_, ps3dk_in_count_, ps3dk_in_offsets_)
#define EDGE_GEOM_DECOMPRESS_LOOP_START() ((void)0)
#define EDGE_GEOM_DECOMPRESS_LOOP_END()   ((void)0)
#define EDGE_GEOM_DECOMPRESS_LOOP_DONE()  1

#define EDGE_GEOM_DECOMPRESS_LOOP_F32(attribute) ((void)(attribute))
#define EDGE_GEOM_DECOMPRESS_LOOP_F16(attribute) ((void)(attribute))
#define EDGE_GEOM_DECOMPRESS_LOOP_U8(attribute) ((void)(attribute))
#define EDGE_GEOM_DECOMPRESS_LOOP_I16(attribute) ((void)(attribute))
#define EDGE_GEOM_DECOMPRESS_LOOP_U8N(attribute) ((void)(attribute))
#define EDGE_GEOM_DECOMPRESS_LOOP_I16N(attribute) ((void)(attribute))
#define EDGE_GEOM_DECOMPRESS_LOOP_X11Y11Z10N(attribute) ((void)(attribute))
#define EDGE_GEOM_DECOMPRESS_LOOP_UNIT_VECTOR(attribute) ((void)(attribute))
#define EDGE_GEOM_DECOMPRESS_LOOP_FIXED_POINT(attribute) ((void)(attribute))
#define EDGE_GEOM_DECOMPRESS_FINALIZE_F32(attribute) ((void)(attribute))
#define EDGE_GEOM_DECOMPRESS_FINALIZE_F16(attribute) ((void)(attribute))
#define EDGE_GEOM_DECOMPRESS_FINALIZE_U8(attribute) ((void)(attribute))
#define EDGE_GEOM_DECOMPRESS_FINALIZE_I16(attribute) ((void)(attribute))
#define EDGE_GEOM_DECOMPRESS_FINALIZE_U8N(attribute) ((void)(attribute))
#define EDGE_GEOM_DECOMPRESS_FINALIZE_I16N(attribute) ((void)(attribute))
#define EDGE_GEOM_DECOMPRESS_FINALIZE_X11Y11Z10N(attribute) ((void)(attribute))
#define EDGE_GEOM_DECOMPRESS_FINALIZE_UNIT_VECTOR(attribute) ((void)(attribute))
#define EDGE_GEOM_DECOMPRESS_FINALIZE_FIXED_POINT(attribute) ((void)(attribute))

#endif
