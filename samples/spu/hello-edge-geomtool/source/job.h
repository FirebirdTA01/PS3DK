#pragma once
// What the PPU gives to the SPU for one model in one frame.
#include <stdint.h>
#include <edge/geom/edgegeom_structs.h>

enum { UNPACK, BLEND, SKIN, CULL, PACK, ALL, TICKS };
enum { LOCAL_STORE = 128 * 1024 };      // what the tool library lets a part use

struct Piece {
    uint32_t address, size;             // a multiple of 16, at most 64 KB
};

// One part of the model.
struct __attribute__((aligned(16))) Part {
    Piece output_format, indexes, matrices[2], weights, vertexes, input_format, config;
    uint32_t io_size, scratch_size;     // in bytes
    uint32_t shapes, shape_count;       // EdgeGeomBlendShapeInfo
    uint32_t hole;                      // in the command buffer
    uint32_t pad[3];
};

struct __attribute__((aligned(128))) Job {
    EdgeGeomViewportInfo viewport;
    EdgeGeomLocalToWorldMatrix world;
    uint32_t parts, part_count;
    uint32_t output;                    // EdgeGeomOutputBufferInfo
    uint32_t culling;                   // EDGE_GEOM_CULL_
    // The answer.
    uint32_t failed;
    uint32_t written_behind;            // parts that needed more memory than the library says
    uint32_t triangles_left;
    uint32_t most_commands;             // of the room for them, in percent
    uint32_t ticks[TICKS];
};
