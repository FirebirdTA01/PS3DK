// libedgepost: morphological antialiasing, the passes over a picture.
//
// A pass smooths the edges between rows.  For the edges between columns the picture
// is turned first, each block of 64 or 128 pixels in its place: a column is then
// in pieces of one block, one below the other.  Each SPU has a band of rows.
#include <edge/post/edgepost_mlaa_memory_layout.h>

#include <cell/spurs/barrier.h>
#include <edge/edge_assert.h>
#include <spu_intrinsics.h>
#include <spu_mfcio.h>

#include "mlaa_core.h"

using namespace ps3dk_mlaa;

namespace {

enum { RING = EDGE_POST_MLAA_ROWS, AHEAD = RING - 2, WORDS = EDGE_POST_MLAA_MAX_WIDTH / 32 };
enum { MARK = 0xff };

void wait(uint32_t tags)
{
    mfc_write_tag_mask(tags);
    mfc_read_tag_status_all();
}

uint32_t block_size(const EdgePostMlaaTaskParameters &p) { return p.mode & EDGE_POST_MLAA_MODE_TRANSPOSE_64 ? 64 : 128; }

void barrier(const EdgePostMlaaTaskParameters &p)
{
    if (!p.barrierAddress) return;
    cellSpursBarrierNotify(p.barrierAddress);
    cellSpursBarrierWait(p.barrierAddress);
}

// The rows of a pass, in the picture or in the turned one.
struct Rows {
    uint32_t ea, pitch, block, pieces, bytes;   // PIECES: 0 if a row is in one
    uint32_t at(uint32_t y) const { return pieces ? ea + y / block * block * 4 + y % block * pitch : ea + y * pitch; }
    void move(void *ls, uint32_t y, mfc_list_element_t *list, uint32_t tag, bool put) const
    {
        uint32_t from = at(y);
        if (!pieces) {
            if (put) mfc_put(ls, from, bytes, tag, 0, 0); else mfc_get(ls, from, bytes, tag, 0, 0);
            return;
        }
        for (uint32_t i = 0; i < pieces; ++i, from += block * pitch) {
            list[i].notify = 0;
            list[i].reserved = 0;
            list[i].size = block * 4;
            list[i].eal = from;
        }
        if (put) mfc_putl(ls, 0, list, pieces * sizeof *list, tag, 0, 0); else mfc_getl(ls, 0, list, pieces * sizeof *list, tag, 0, 0);
    }
};

// Edges as colors: below a pixel red, beside it green.  The pass over the columns
// leaves its marks in the alpha of the pixels.
void show(uint32_t *out, const uint32_t *edges, uint32_t count, uint32_t pass)
{
    for (uint32_t x = 0; x < count; ++x) {
        const bool edge = edges && edges[x / 32] >> (31 - x % 32) & 1;
        if (pass) {
            out[x] = (out[x] & 0xffffff) | (edge ? (uint32_t)MARK << 24 : 0);
        } else {
            const bool beside = out[x] >> 24 == MARK;
            out[x] = edge || beside ? 0xff000000 | (edge ? 0xff0000 : 0) | (beside ? 0xff00 : 0) : out[x] | 0xff000000;
        }
    }
}

// Every COUNT-th block from block ID on.  The source has ROWS rows, the target HEIGHT.
void turn_blocks(EdgePostInplaceTranposeMemoryLayout *l, uint32_t source, uint32_t target, uint32_t pitch, uint32_t height, uint32_t rows,
                 uint32_t size, uint32_t id, uint32_t step, EdgePostInplaceTransposePostOpFunction after, void *parameter, uint32_t tag)
{
    const uint32_t across = pitch / (size * 4), count = across * (height / size), bytes = size * size * 4;
    EDGE_ASSERT((size == 64 || size == 128) && pitch % (size * 4) == 0 && height % size == 0);
    const auto move = [&](uint32_t block, uint32_t side, bool put) {
        mfc_list_element_t *const list = l->DmaList[2 * side + put];
        const uint32_t y = block / across * size, left = (put ? target : source) + block % across * size * 4;
        for (uint32_t i = 0; i < size; ++i) {
            const uint32_t row = put || y + i < rows ? y + i : rows - 1;       // below the picture its last row again
            list[i].notify = 0;
            list[i].reserved = 0;
            list[i].size = size * 4;
            list[i].eal = left + row * pitch;
        }
        // A get into a buffer waits for the put out of it.
        if (put) mfc_putl(l->TileBuffer[side], 0, list, size * sizeof *list, tag + side, 0, 0);
        else mfc_getlf(l->TileBuffer[side], 0, list, size * sizeof *list, tag + side, 0, 0);
    };
    uint32_t in = 0, out = 1, next = 2, block = id;
    if (block < count) move(block, in, false);
    for (; block < count; block += step) {
        if (block + step < count) move(block + step, next, false);
        wait(1u << (tag + in) | 1u << (tag + out));
        turn_block((vu *)l->TileBuffer[out], (const vu *)l->TileBuffer[in], size);
        if (after) after(parameter, l->TileBuffer[out], bytes);
        move(block, out, true);
        const uint32_t old = in;
        in = next;
        next = out;
        out = old;
    }
    wait(7u << tag);
}

} // namespace

extern "C" {

void edgePostTransposeInPlace(EdgePostInplaceTranposeMemoryLayout *l, uint32_t source, uint32_t target, uint32_t pitch, uint32_t height,
                              uint32_t size, uint32_t id, uint32_t, EdgePostInplaceTransposePostOpFunction after, void *parameter, uint32_t tag)
{
    turn_blocks(l, source, target, pitch, height, height, size, id, 2, after, parameter, tag);
}

void edgePostTransposePass(EdgePostInplaceTranposeMemoryLayout *l, const EdgePostMlaaTaskParameters *p, uint32_t first, uint32_t most, uint32_t tag)
{
    uint32_t count = p->mode & EDGE_POST_MLAA_MODE_SINGLE_SPU_TRANSPOSE ? 1 : p->spuCount;
    if (count > most) count = most;
    if (p->spuId < count) {
        const uint32_t size = block_size(*p);
        const uint32_t height = (p->imageHeight + size - 1) / size * size;
        // Turned, the part below the picture is at the end of its rows.
        turn_blocks(l, first ? p->imageAddress : p->destAddress, p->destAddress, p->imagePitch, height, first ? p->imageHeight : height, size,
                    p->spuId, count, 0, 0, tag);
    }
    barrier(*p);
}

void edgePostMlaaPass(EdgePostMlaaMemoryLayout *l, const EdgePostMlaaTaskParameters *parameters, uint32_t pass, uint32_t first, uint32_t tag)
{
    const EdgePostMlaaTaskParameters &p = *parameters;
    const uint32_t block = block_size(p);
    const uint32_t height = pass ? p.imageWidth : p.imageHeight, width = pass ? p.imageHeight : p.imageWidth;
    const uint32_t n = (width + block - 1) / block * block;
    const bool works = p.spuId < p.spuCount;
    const uint32_t from = works ? height * p.spuId / p.spuCount : 0, to = works ? height * (p.spuId + 1) / p.spuCount : 0;
    EDGE_ASSERT(n <= EDGE_POST_MLAA_MAX_WIDTH && p.imageWidth % block == 0);

    const Rows target = { p.destAddress, p.imagePitch, block, pass ? n / block : 0, n * 4 };
    Rows source = target;
    if (first) source.ea = p.imageAddress;

    // The rows on both sides of the band, as they are before any SPU writes.  On the
    // stack: it is kept if the task has to leave the SPU at the barrier.
    vu beside[2][EDGE_POST_MLAA_MAX_WIDTH / 4];
    __asm__("" : "=m"(beside));        // filled by transfers
    if (from < to) {
        if (from) source.move(beside[0], from - 1, l->DmaList[0], tag, false);
        if (to < height) source.move(beside[1], to, l->DmaList[1], tag, false);
        wait(1u << tag);
    }
    barrier(p);
    if (from < to) {
        const uint32_t flags = p.mode & EDGE_POST_MLAA_MODE_LOW_QUALITY ? SKIP_SHORT : 0;
        const bool only_show = p.mode & EDGE_POST_MLAA_MODE_SHOW_EDGES;
        uint32_t between[WORDS], steps[2][WORDS];
        uint32_t fetched = from;
        const auto fetch = [&](uint32_t end) {
            for (; fetched < end && fetched < to; ++fetched) {
                const uint32_t slot = fetched % RING;
                source.move(l->Source[slot], fetched, l->DmaList[slot], tag + slot, false);
            }
        };
        const auto prepare = [&](const vu *row, uint32_t side) {
            thresholds((vu *)l->Limit[side], row, n, p.parameter0, p.parameter1);
            edges_along(steps[side], row, (vu *)l->Limit[side], n, width);
        };
        const auto original = [&](uint32_t y) { return y < from ? beside[0] : y == to ? beside[1] : (const vu *)l->Source[y % RING]; };
        // The output of row Y starts as a copy.
        const auto start = [&](uint32_t y) {
            const uint32_t slot = y % RING;
            wait(1u << (tag + slot) | 1u << (tag + RING + slot));
            const vu *const in = (const vu *)l->Source[slot];
            vu *const out = (vu *)l->Target[slot];
#pragma GCC unroll 8
            for (uint32_t i = 0; i < n / 4; ++i) out[i] = in[i];
        };
        const auto finish = [&](uint32_t y, const uint32_t *edges) {
            const uint32_t slot = y % RING;
            if (only_show) show(l->Target[slot], edges, width, pass);
            target.move(l->Target[slot], y, l->DmaList[RING + slot], tag + RING + slot, true);
        };
        fetch(from + AHEAD);
        start(from);
        prepare(original(from), from & 1);
        if (from) {
            const uint32_t a = (from - 1) & 1, b = from & 1;
            prepare(beside[0], a);
            edges_between(between, beside[0], (vu *)l->Limit[a], original(from), (vu *)l->Limit[b], n);
            if (!only_show) blend(0, l->Target[from % RING], (const uint32_t *)beside[0], l->Source[from % RING], between, steps[a], steps[b], width, WRITE_LOWER | flags);
        }
        for (uint32_t y = from; y < to; ++y) {
            if (y + 1 == height) {
                finish(y, 0);
                break;
            }
            const uint32_t a = y & 1, b = a ^ 1;
            fetch(y + AHEAD);
            const bool mine = y + 1 < to;
            if (mine) start(y + 1);
            const vu *const upper = original(y), *const lower = original(y + 1);
            prepare(lower, b);
            edges_between(between, upper, (vu *)l->Limit[a], lower, (vu *)l->Limit[b], n);
            if (!only_show) {
                blend(l->Target[y % RING], mine ? l->Target[(y + 1) % RING] : 0, (const uint32_t *)upper, (const uint32_t *)lower, between, steps[a], steps[b],
                      width, WRITE_UPPER | (mine ? WRITE_LOWER : 0) | flags);
            }
            finish(y, between);
        }
        wait(((1u << 2 * RING) - 1) << tag);
    }
    barrier(p);
}

} // extern "C"
