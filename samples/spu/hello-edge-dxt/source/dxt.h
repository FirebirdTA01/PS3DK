// What the PPU and the SPU share.
#ifndef DXT_H
#define DXT_H

#include <stdint.h>

enum { SIZE = 256, BLOCKS = SIZE / 4 };
enum Mode { DXT1, DXT1A, DXT3, DXT5, MODES };
enum { ALPHA_TEST = 127 };

struct Shared {
    uint32_t in[SIZE][SIZE] __attribute__((aligned(128)));          // A8R8G8B8
    uint32_t out[MODES][SIZE][SIZE];
    uint8_t blocks[MODES][BLOCKS][BLOCKS * 16] __attribute__((aligned(128)));
    // Decrementer ticks for the picture: compression, decompression.
    uint32_t ticks[MODES][4] __attribute__((aligned(16)));
};

#endif
