// The work of libedgegeom on plain memory, for the SPU and the host test.
#ifndef PS3DK_EDGE_GEOM_CORE_H
#define PS3DK_EDGE_GEOM_CORE_H

#include <edge/geom/edgegeom_structs.h>

#include "vec.h"

namespace ps3dk_geom {

// Four floats for each vertex.  Rows up to the next multiple of 4 can be
// written too.
using Table = vf *;

// One attribute of N vertexes to or from a table.  FIXED and OFFSETS are for
// FIXED_POINT only.  Formats that are not known change nothing.
// Reads whole quadwords and four vertexes at a time, so also some bytes after the
// last vertex.  It does not use them: in local store any address can be read.
void unpack(Table out, const uint8_t *in, uint32_t stride, uint32_t n, uint32_t format, uint32_t components,
            const EdgeGeomAttributeFixedBlock *fixed, const int32_t *offsets);
void pack(uint8_t *out, uint32_t stride, uint32_t n, uint32_t format, uint32_t components, const vf *in);

void fill(Table out, uint32_t n, vf value);

// The descriptions of the built-in formats; nullptr for another number.
const EdgeGeomVertexStreamDescription *spu_format(uint32_t id);
const EdgeGeomVertexStreamDescription *rsx_format(uint32_t id);

// NUM_INDEXES from the compressed form at TABLE to a list in its place, which
// can be longer.  TABLE is a multiple of 16.  Uses memory after the list, below
// LIMIT, and the stack if that is not enough.
void decode_indexes(uint8_t *table, uint32_t num_indexes, uint8_t *limit);

// The first three columns of each matrix, with the translation in their w: three
// quadwords, in place.
void prepare_matrices(vf *matrices, uint32_t count, uint32_t format);

enum class Scaling { none, uniform, any };

// Each table of the list is multiplied; w stays.  INFLUENCES: one byte (the
// matrix) for each vertex if SINGLE, else four pairs of weight and matrix.
// With scaling, all but the position get length 1, and with Scaling::any the
// normal goes through the cofactors.  Tables can be null.
struct Skinned { Table position, normal, tangent, binormal; };
void skin(const Skinned &tables, uint32_t n, const vf *matrices, const uint8_t *influences, bool single, Scaling scaling);

void normalize(Table table, uint32_t n);

// OUT = MATRIX (four rows) * IN.
void transform(Table out, const vf *in, uint32_t n, const vf matrix[4]);

// Rows of A * B; the last row of B is 0, 0, 0, 1.
void multiply(vf out[4], const vf a[4], const vf b[3]);

// What the RSX draws to, for the x, y, z that it calculates.
struct Screen {
    vf scale, offset;       // viewport
    vf low, high;           // scissor and depth range
    float samples;          // lines of samples in a pixel
};

// The table that cull() reads.  See edgeGeomGetTransformUniformTable.
void project(Table out, const vf *positions, uint32_t n, const vf matrix[4], const Screen &screen);

// The triangles that can be seen, in place.  CLOCKWISE: 1 drops those that are
// clockwise on the screen, -1 the others, 0 none for that.  BIAS is added to
// an index to get the row.  Returns how many indexes are left.
uint32_t cull(uint8_t *indexes, uint32_t num_indexes, const vf *projected, int32_t bias, int clockwise,
              EdgeGeomCullingResults *counts);

// Vertexes behind an occluder: bit K of the first word for occluder K.  MATRIX
// is for the positions, VIEW for the corners.
void hide(Table out, const vf *positions, uint32_t n, const vf matrix[4], const vf view[4],
          const vf (*occluders)[4], uint32_t count);
uint32_t cull_hidden(uint8_t *indexes, uint32_t num_indexes, const vf *hidden, int32_t bias,
                     EdgeGeomCullingResults *counts);

} // namespace ps3dk_geom

#endif
