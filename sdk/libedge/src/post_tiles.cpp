// libedgepost: addresses in a tiled region of the RSX.
//
// A region is cut in tiles of 256 bytes and 64 rows, 16 KB, numbered row by row.
// Four tiles with following numbers share 64 KB.  Which 16 KB of these a tile gets
// moves on with each row of tiles.
#include "post_core.h"
#ifndef __SPU__
typedef Words vec_uint4;
struct EdgePostRsxTileParams { uint32_t prime, factor, base_adr, bank_sense; };
#endif
#include "post_limits.h"
#include <edge/edge_assert.h>

using namespace ps3dk_post;

extern "C" {

void edgePostSetTileConfiguration(uint32_t baseAddress, uint32_t pitch, uint32_t bankSense, EdgePostRsxTileParams *configuration)
{
    EDGE_ASSERT((baseAddress & 0xffff) == 0 && tiled_pitch(pitch) == pitch && bankSense < 4);
    const uint32_t width = pitch >> 8;
    configuration->factor = width & -width;
    configuration->prime = width >> __builtin_ctz(width);
    configuration->base_adr = baseAddress >> 16;
    configuration->bank_sense = bankSense;
}

vec_uint4 edgePostLinearToTileAddress(vec_uint4 adrIn, const EdgePostRsxTileParams *configuration)
{
    const uint32_t prime = configuration->prime, width = prime * configuration->factor, over = 262143 / prime + 1;
    const vu base = splat_u(configuration->base_adr << 16), in = (vu)adrIn - base;

    // The row, in * 1 / (256 * width), in two steps: the products stay below 2^32.
    const vu n = in >> (8 + __builtin_ctz(configuration->factor));
    const vu high = (n >> 12) * over >> 18, rest = ((n >> 12) - high * prime) << 12 | (n & 4095);
    const vu y = (high << 12) + (rest * over >> 18);
    const vu x = in - y * (width << 8);

    const vu column = x >> 8, row = y >> 6, tile = row * width + column;
    // In a region with an even number of columns, two tiles side by side are 32 KB apart.
    const vu bank = (width & 1 ? tile : ((column & 1) << 1 | (column >> 1 & 1)) + row) + configuration->bank_sense;
    const vu inside = (x & 31) | (y & 3) << 5 | ((x >> 6 ^ y >> 2) & 1) << 7 | (x >> 5 & 1) << 8 | ((x >> 6 ^ y >> 4 ^ tile) & 1) << 9 |
                      ((x >> 7 ^ y >> 3) & 1) << 10 | (y >> 3 & 7) << 11;
    return (vec_uint4)(base + ((tile >> 2) << 16 | (bank & 3) << 14 | inside));
}

} // extern "C"
