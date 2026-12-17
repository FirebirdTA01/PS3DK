/* edge/geom/edgegeom_attributes.h - numbers for the meaning of a vertex attribute.

   0 to 16 are for the library; a program can use 17 to 255 for its own.  */
#ifndef PS3DK_EDGEGEOM_ATTRIBUTES_H
#define PS3DK_EDGEGEOM_ATTRIBUTES_H

typedef enum EdgeGeomAttributeId {
    EDGE_GEOM_ATTRIBUTE_ID_UNKNOWN = 0,
    EDGE_GEOM_ATTRIBUTE_ID_POSITION = 1,
    EDGE_GEOM_ATTRIBUTE_ID_NORMAL = 2,
    EDGE_GEOM_ATTRIBUTE_ID_TANGENT = 3,
    EDGE_GEOM_ATTRIBUTE_ID_BINORMAL = 4,
    EDGE_GEOM_ATTRIBUTE_ID_UV0 = 5,
    EDGE_GEOM_ATTRIBUTE_ID_UV1 = 6,
    EDGE_GEOM_ATTRIBUTE_ID_UV2 = 7,
    EDGE_GEOM_ATTRIBUTE_ID_UV3 = 8,
    EDGE_GEOM_ATTRIBUTE_ID_COLOR = 9,
    EDGE_GEOM_ATTRIBUTE_ID_INSTANCED_COLOR = 16
} EdgeGeomAttributeId;

#endif
