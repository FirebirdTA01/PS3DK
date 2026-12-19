#pragma once
// What the PPU gives to the SPU for one model in one frame.
#include <stdint.h>
#include <edge/geom/edgegeom_structs.h>

enum { RINGS = 24, SEGMENTS = 32, BONES = 3 };
enum { VERTEXES = (RINGS + 1) * (SEGMENTS + 1), INDEXES = RINGS * SEGMENTS * 6 };
enum { HOLE = 384 };        // bytes of the command buffer that the SPU fills
enum { UNPACK, SKIN, CULL, PACK, ALL, TICKS };

struct Vertex {
    float position[3];
    uint32_t normal;        // X11Y11Z10N
};

// Position and normal.  The description has its blocks at byte 8.
union __attribute__((aligned(16))) Format {
    EdgeGeomVertexStreamDescription head;
    uint8_t bytes[8 + 2 * sizeof(EdgeGeomGenericBlock)];
};

struct __attribute__((aligned(128))) Job {
    EdgeGeomSpuConfigInfo config;
    EdgeGeomViewportInfo viewport;
    EdgeGeomLocalToWorldMatrix world;
    float bones[BONES][12];
    Format format;                              // of the input and the output
    uint32_t vertexes, indexes, influences;     // addresses
    uint32_t output;                            // EdgeGeomOutputBufferInfo
    uint32_t hole;
    uint32_t culling;                           // EDGE_GEOM_CULL_
    uint32_t own_functions;                     // unpack and pack without the description
    // The answer.
    uint32_t failed;
    uint32_t vertexes_out, indexes_out, indexes_left;
    uint32_t ticks[TICKS];
    EdgeGeomCullingResults results;
};
