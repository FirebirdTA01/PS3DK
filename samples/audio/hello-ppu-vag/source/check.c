/* check.c - compares the decoder with `vagconv decode`, sample by sample. */
#include "check.h"

#include <string.h>

#define WAV_HEADER_BYTES 44u        /* as vagconv writes it: the samples follow at once */

static uint32_t little32(const uint8_t *p)
{
    return (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0];
}

const char *check_first_pass(const vag_sound *sound, const void *wav, size_t size, uint32_t *compared)
{
    const uint8_t *data = wav;
    vag_sound s = *sound;
    *compared = 0;
    if (size < WAV_HEADER_BYTES || memcmp(data, "RIFF", 4) != 0 || memcmp(data + 36, "data", 4) != 0)
        return "the reference is not a WAV file of vagconv";
    const uint64_t bytes = (uint64_t)s.count * VAG_BLOCK_SAMPLES * 2u;
    if (little32(data + 40) != bytes || size - WAV_HEADER_BYTES != bytes)
        return "the reference has another length";

    const uint8_t *want = data + WAV_HEADER_BYTES;
    s.next = 0;
    s.hist[0] = s.hist[1] = 0;
    for (uint32_t block = 0; block < s.count; block++) {
        int16_t pcm[VAG_BLOCK_SAMPLES];
        vag_next(&s, pcm);
        for (uint32_t i = 0; i < VAG_BLOCK_SAMPLES; i++, want += 2) {
            if ((uint16_t)pcm[i] != (uint16_t)(want[0] | want[1] << 8))
                return "a sample differs from vagconv decode";
            ++*compared;
        }
    }
    return NULL;
}
