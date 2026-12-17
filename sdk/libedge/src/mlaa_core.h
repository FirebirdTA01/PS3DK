// Morphological antialiasing on rows of pixels, for the SPU and the host test.
#ifndef PS3DK_EDGE_MLAA_CORE_H
#define PS3DK_EDGE_MLAA_CORE_H

#include "vec.h"

namespace ps3dk_mlaa {

// Rows are whole quadwords of a, r, g, b bytes; N is in pixels and a multiple of 32.
// One bit for each pixel; pixel 0 is the highest bit of word 0.

// For each pixel max(BASE, its largest color * SCALE / 256) in r, g and b, 255 in a.
void thresholds(vu *out, const vu *row, uint32_t n, uint32_t base, uint32_t scale);

// Two pixels have an edge between them if a color differs by more than the smaller
// one of their thresholds.  Between rows A and B:
void edges_between(uint32_t *bits, const vu *a, const vu *a_threshold, const vu *b, const vu *b_threshold, uint32_t n);
// Between pixels x and x + 1 of a row, for x below LAST:
void edges_along(uint32_t *bits, const vu *row, const vu *threshold, uint32_t n, uint32_t last);

enum { WRITE_UPPER = 1, WRITE_LOWER = 2, SKIP_SHORT = 4 };

// Smooths the steps at the edges between two rows.  UPPER and LOWER are the rows as
// they were; the outputs can have changes from the edges above and below them.
// EDGES: edges_between; the others: edges_along of each row.  LAST: pixels that count.
void blend(uint32_t *upper_out, uint32_t *lower_out, const uint32_t *upper, const uint32_t *lower, const uint32_t *edges,
           const uint32_t *upper_steps, const uint32_t *lower_steps, uint32_t last, uint32_t flags);

// SIZE x SIZE pixels, 64 or 128, rows and columns exchanged.
void turn_block(vu *out, const vu *in, uint32_t size);

} // namespace ps3dk_mlaa

#endif
