/* vag.h - decodes a VAG file (SPU ADPCM, one channel) block by block.
 *
 * The format: docs/tools/vagconv.md, "What the VAG format stores".
 */
#ifndef VAG_H
#define VAG_H

#include <stddef.h>
#include <stdint.h>

#define VAG_HEADER_BYTES   48u
#define VAG_BLOCK_BYTES    16u
#define VAG_BLOCK_SAMPLES  28u      /* samples in one block */

typedef struct vag_sound {
    const uint8_t *blocks;      /* the first sound block; the file must stay in memory */
    uint32_t       count;       /* sound blocks, up to the one with the end flag */
    uint32_t       rate;        /* samples per second */
    int            looped;
    uint32_t       loop_start;  /* the block that follows the last one, when looped */
    uint32_t       next;        /* the block that is decoded next */
    int32_t        hist[2];     /* the last two samples, newest first */
} vag_sound;

/* Checks the whole file once, so that vag_next needs no checks.  Returns NULL,
 * or why the file cannot be played. */
const char *vag_open(vag_sound *s, const void *file, size_t size);

/* Decodes one block of 16 bytes that vag_open has checked.  hist: the last two
 * samples, newest first. */
void vag_block(const uint8_t *block, int32_t hist[2], int16_t out[VAG_BLOCK_SAMPLES]);

/* Decodes the next block and returns 1, or returns 0 behind the end.  A sound
 * with a loop has no end. */
int vag_next(vag_sound *s, int16_t out[VAG_BLOCK_SAMPLES]);

#endif /* VAG_H */
