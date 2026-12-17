// What libedgepost can transfer, for the PPU (which chooses the tiles) and the SPU.
#ifndef PS3DK_EDGE_POST_LIMITS_H
#define PS3DK_EDGE_POST_LIMITS_H

#include <stdint.h>

namespace ps3dk_post {

enum { DMA_MAX = 16384, LIST_MAX = 2048 };      // bytes of a transfer, transfers of a list
enum { TILED_WIDTH = 128, TILED_HEIGHT = 64, TILED_SIZE = 2 * DMA_MAX };       // two tiles of the RSX, in pixels of 4 bytes

// With a border, the left and the right one can be transfers of their own.
static inline uint32_t list_elements(uint32_t rows, uint32_t border_width) { return rows * (border_width ? 3 : 1); }

// The first pitch of the RSX for tiled memory that is not below SIZE; 0 if there is none.
static inline uint32_t tiled_pitch(uint32_t size)
{
    for (uint32_t pitch = size <= 0x200 ? 0x200 : (size + 255) & ~255u; pitch && pitch <= 0x10000; pitch += 256) {
        uint32_t odd = pitch;
        while (!(odd & 1)) odd >>= 1;
        if (odd <= 7 || odd == 13) return pitch;
    }
    return 0;
}

// EdgePostSourceTile has no room of its own for the region of a tiled picture: its
// pitch is the base (a multiple of 64 KB), pitch / 256 in bits 2 to 10, and the bank.
static inline uint32_t pack_region(uint32_t base, uint32_t pitch, uint32_t bank) { return base | pitch >> 6 | bank; }
static inline uint32_t region_base(uint32_t packed) { return packed & 0xffff0000u; }
static inline uint32_t region_pitch(uint32_t packed) { return (packed & 0x7fc) << 6; }
static inline uint32_t region_bank(uint32_t packed) { return packed & 3; }

// A picture of WIDTH pixels starts with a pair of tiles of the region and does not
// leave its rows.  With an odd number of tiles in a row, pairs are not all alike.
static inline bool can_tile(uint32_t ea, uint32_t base, uint32_t pitch, uint32_t bank, uint32_t width)
{
    if ((base & 0xffff) || ea < base || bank > 3 || pitch > 0x10000 || (pitch & 511) || tiled_pitch(pitch) != pitch) return false;
    const uint32_t x = (ea - base) % pitch, y = (ea - base) / pitch;
    return (x & 511) == 0 && y % TILED_HEIGHT == 0 && width <= (pitch - x) / 4;
}

// ROW: bytes with border; ROWS: with border.
static inline bool can_transfer(uint32_t ea, uint32_t pitch, uint32_t row, uint32_t rows, uint32_t border_width)
{
    return ((ea | pitch) & 15) == 0 && row <= DMA_MAX && list_elements(rows, border_width) <= LIST_MAX;
}

} // namespace ps3dk_post

#endif
