// What libedgepost can transfer, for the PPU (which chooses the tiles) and the SPU.
#ifndef PS3DK_EDGE_POST_LIMITS_H
#define PS3DK_EDGE_POST_LIMITS_H

#include <stdint.h>

namespace ps3dk_post {

enum { DMA_MAX = 16384, LIST_MAX = 2048 };      // bytes of a transfer, transfers of a list

// With a border, the left and the right one can be transfers of their own.
static inline uint32_t list_elements(uint32_t rows, uint32_t border_width) { return rows * (border_width ? 3 : 1); }

// ROW: bytes with border; ROWS: with border.
static inline bool can_transfer(uint32_t ea, uint32_t pitch, uint32_t row, uint32_t rows, uint32_t border_width, bool tiled)
{
    return !tiled && ((ea | pitch) & 15) == 0 && row <= DMA_MAX && list_elements(rows, border_width) <= LIST_MAX;
}

} // namespace ps3dk_post

#endif
