// Morphological antialiasing of a picture in one direction with the functions of
// mlaa_core.h, and the turning of a block, for edgemlaa-rows-test.py.
#include "mlaa_core.h"

#include <string.h>
#include <vector>

using namespace ps3dk_mlaa;

extern "C" {

// WIDTH is a multiple of 32.  LAST: pixels of a row that count.  EDGES: for each row
// the bits between it and the next one, then those along it.
void mlaa_pass(uint32_t *out, const uint32_t *in, uint32_t *edges, uint32_t width, uint32_t last, uint32_t height, uint32_t base,
               uint32_t scale, uint32_t flags)
{
    const uint32_t words = width / 32;
    std::vector<vu> limit(height * width / 4);
    const auto row = [=](uint32_t y) { return in + y * width; };
    const auto limits = [&](uint32_t y) { return limit.data() + y * width / 4; };
    memcpy(out, in, width * height * 4);
    for (uint32_t y = 0; y < height; ++y) {
        thresholds(limits(y), (const vu *)row(y), width, base, scale);
        edges_along(edges + (2 * y + 1) * words, (const vu *)row(y), limits(y), width, last);
    }
    for (uint32_t y = 0; y + 1 < height; ++y) {
        uint32_t *const e = edges + 2 * y * words;
        edges_between(e, (const vu *)row(y), limits(y), (const vu *)row(y + 1), limits(y + 1), width);
        // One row at a time, as two processors would do it.
        for (uint32_t part : { WRITE_UPPER, WRITE_LOWER }) {
            blend(out + y * width, out + (y + 1) * width, row(y), row(y + 1), e, e + words, e + 3 * words, last, part | flags);
        }
    }
}

void mlaa_turn(void *out, const void *in, uint32_t size) { turn_block((vu *)out, (const vu *)in, size); }

}
