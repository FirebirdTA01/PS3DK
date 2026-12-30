/* memory_source.c - the VAG blocks of the voices, read where they are.  The
 * PPU mixes with it; the SPU has spu/worker.c instead. */
#include "mix.h"

static struct { const uint8_t *blocks; uint32_t count, loop_start, looped, next; } stream[MIX_VOICES];

static void start(uint32_t voice, const mix_voice_order *o)
{
    stream[voice].blocks = MIX_POINTER(o->blocks);
    stream[voice].count = o->count;
    stream[voice].loop_start = o->loop_start;
    stream[voice].looped = o->looped;
    stream[voice].next = 0;
}

static const uint8_t *next(uint32_t voice)
{
    if (stream[voice].next == stream[voice].count) {
        if (!stream[voice].looped)
            return NULL;
        stream[voice].next = stream[voice].loop_start;
    }
    return stream[voice].blocks + (size_t)VAG_BLOCK_BYTES * stream[voice].next++;
}

const mix_source mix_from_memory = { start, next };
