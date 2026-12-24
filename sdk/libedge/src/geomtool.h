// Between the sources of libedgegeomtool.
#ifndef PS3DK_EDGE_GEOMTOOL_H
#define PS3DK_EDGE_GEOMTOOL_H

#include <edge/libedgegeomtool/libedgegeomtool.h>

#include <algorithm>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <type_traits>
#include <vector>

// Also in release builds: a wrong buffer would stop an SPU much later.
#define CHECK(condition, message) \
    do { \
        if (!(condition)) { \
            fprintf(stderr, "libedgegeomtool: %s: %s\n", __func__, message); \
            abort(); \
        } \
    } while (0)

namespace ps3dk_geomtool {

constexpr uint32_t round_up(uint32_t x, uint32_t to) { return (x + to - 1) / to * to; }

// Large models are for the functions that cut them.  All sizes of them have 32 bits.
constexpr uint32_t MAX_TRIANGLES = 1u << 28;
inline void check_triangles(uint32_t count) { CHECK(count <= MAX_TRIANGLES, "too many triangles"); }

// The low BYTES bytes of VALUE, big-endian.
void put(uint8_t *to, uint32_t value, uint32_t bytes);

// Zeros; a multiple of 16 bytes.  Stops if the size has more than 32 bits.
uint8_t *new_buffer(uint64_t bytes);

// Call it before the buffer is made: it stops if the buffer is too large for a job.
void dma_sizes(uint64_t bytes, uint16_t *sizes, uint32_t count);

constexpr bool is_single(EdgeGeomSkinningFlavor f) { return f >= kSkinSingleBoneNoScaling; }
constexpr bool is_compressed(EdgeGeomIndexesFlavor f) { return f >= kIndexesCompressedTriangleListCW; }
constexpr uint32_t matrix_size(EdgeGeomMatrixFormat f) { return f == kMatrix3x4RowMajor ? 48 : 64; }

// The two ranges of matrices that a job fetches for those that it uses (ascending).
struct Ranges { uint32_t first[2], count[2]; };
Ranges matrix_ranges(const std::vector<uint32_t> &used);

// Those of one vertex into an ascending list.
inline void add_matrixes(const int32_t *matrixes, uint32_t vertex, std::vector<uint32_t> &used)
{
    for (uint32_t i = 0; i < kEdgeGeomNumInputBonesPerVertex; ++i) {
        const int32_t m = matrixes[(size_t)vertex * kEdgeGeomNumInputBonesPerVertex + i];
        if (m < 0) continue;
        const auto at = std::lower_bound(used.begin(), used.end(), (uint32_t)m);
        if (at == used.end() || *at != (uint32_t)m) used.insert(at, (uint32_t)m);
    }
}

// The compressed indexes have a short form for a triangle that starts with an edge of
// the last one: the number of that edge, else 3.
inline uint32_t shared_edge(const uint32_t *last, const uint32_t *t)
{
    static const uint8_t edges[3][2] = { { 0, 2 }, { 2, 1 }, { 1, 0 } };
    for (uint32_t e = 0; e < 3; ++e) if (t[0] == last[edges[e][0]] && t[1] == last[edges[e][1]]) return e;
    return 3;
}

// Turns T, with the same winding, to start with such an edge if there is one.
inline uint32_t turn(const uint32_t *last, uint32_t *t)
{
    for (uint32_t i = 0; i < 3; ++i) {
        const uint32_t e = shared_edge(last, t);
        if (e < 3) return e;
        std::rotate(t, t + 1, t + 3);
    }
    return 3;
}

// Vertexes of the program: floats, with the start of each attribute.
struct Source {
    const float *data;
    uint32_t stride;
    const uint16_t *starts;
    const EdgeGeomAttributeId *ids;
    uint32_t attributes;
};

uint8_t *spu_vertexes(const Source &s, const uint32_t *vertexes, uint32_t count, const EdgeGeomSpuVertexFormat &format,
                      uint32_t **offsets, uint32_t *offsets_size);

// True if any number of the vertex that FORMAT has is not 0.
bool moves(const Source &s, uint32_t vertex, const EdgeGeomSpuVertexFormat &format);

// edgeGeomPartitioner for a known number of blend shapes.
void partition(const EdgeGeomPartitionerInput &in, uint32_t shapes, EdgeGeomPartitionerOutput *out);

} // namespace ps3dk_geomtool

#endif
