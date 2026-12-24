// libedgepost: the tiles of a workload on an SPU.
//
// SPUs share the first eight bytes of the workload.  Each takes the next tile
// with an atomic transfer, and the one that completes the last tile of a stage
// starts the next stage.  While a tile is worked on, the input of the next one
// comes in and the output of the last one goes out.
#include <string.h>

#include <edge/edge_assert.h>
#include <edge/post/edgepost_framework_spu.h>
#include <edge/post/edgepost_rsxtile.h>
#include <spu_intrinsics.h>
#include <spu_mfcio.h>

#include "post_limits.h"

using namespace ps3dk_post;

namespace {

EdgePostSpuConfig config;
EdgePostProcessStage current __attribute__((aligned(128)));
uint32_t code_ea;               // what is at the start of the heap

struct Tile { uint16_t stage, tile; bool valid; };

struct Memory {                 // of one picture of the stage
    uint8_t *buffer[2];
    mfc_list_element_t *list[2];
    uint32_t row;               // bytes, with border
};
struct Layout {
    uint8_t *code, *parameters;
    Memory picture[EDGE_POST_MAX_TILES];
    EdgePostTileCallback work;
};

void wait(uint32_t tag)
{
    mfc_write_tag_mask(1u << tag);
    mfc_read_tag_status_all();
}

void get(void *ls, uint32_t ea, uint32_t size, uint32_t tag)
{
    uint8_t *to = (uint8_t *)ls;
    for (size = (size + 15) & ~15u; size;) {
        const uint32_t now = size < (uint32_t)DMA_MAX ? size : (uint32_t)DMA_MAX;
        mfc_get(to, ea, now, tag, 0, 0);
        to += now;
        ea += now;
        size -= now;
    }
}

// CHANGE gets a copy of the workload and says if it is to be written back.
template <class F>
EdgePostWorkload atomic(uint32_t ea, F change)
{
    uint8_t line[128] __attribute__((aligned(128)));
    EdgePostWorkload *const w = (EdgePostWorkload *)(line + (ea & 127));
    for (;;) {
        mfc_getllar(line, ea & ~127u, 0, 0);
        (void)mfc_read_atomic_status();
        EdgePostWorkload now = *w;
        if (!change(now)) return now;
        *w = now;
        spu_dsync();
        mfc_putllc(line, ea & ~127u, 0, 0);
        if (!(mfc_read_atomic_status() & MFC_PUTLLC_STATUS)) return now;
    }
}

uint32_t stage_ea(const EdgePostWorkload &w, uint32_t n) { return w.processStageArrayEa + n * sizeof(EdgePostProcessStage); }

bool there(const EdgePostSourceTile &s) { return s.type == EDGE_POST_TILE_SCRATCH || (s.type && s.addressEa); }

// Code, parameters, then for each picture its pixels and its list.
void lay_out(Layout &l, const EdgePostProcessStage &s)
{
    uint8_t *at = (uint8_t *)config.heapStart;
    const auto take = [&](uint32_t size) {
        uint8_t *const p = at;
        at += (size + 15) & ~15u;
        EDGE_ASSERT(at <= (uint8_t *)config.heapStart + config.heapSize);
        return p;
    };
    l.code = take(s.effectCodeSize);
    l.parameters = s.stageParametersEa ? take(s.stageParametersSize) : nullptr;
    const bool once = s.numTileX * s.numTileY <= 1;
    for (uint32_t i = 0; i < EDGE_POST_MAX_TILES; ++i) {
        const EdgePostSourceTile &t = s.sources[i];
        Memory &m = l.picture[i];
        m.buffer[0] = m.buffer[1] = nullptr;
        m.list[0] = m.list[1] = nullptr;
        if (!there(t)) continue;
        const uint32_t rows = t.height + 2 * t.borderHeight;
        m.row = (t.width + 2 * t.borderWidth) * t.bytesPerPixel;
        const uint32_t size = m.row * rows * (t.multiplier ? t.multiplier : 1);
        EDGE_ASSERT((t.width * t.bytesPerPixel & 15) == 0 && (t.borderWidth * t.bytesPerPixel & 15) == 0 && t.borderWidth <= t.width);
        m.buffer[0] = m.buffer[1] = take(size);
        if (t.type == EDGE_POST_TILE_SCRATCH) continue;
        if (!once) m.buffer[1] = take(size);
        if (t.rsxtiled) {
            EDGE_ASSERT(t.width == TILED_WIDTH && rows == TILED_HEIGHT && t.bytesPerPixel == 4 && !t.borderWidth);
            EDGE_ASSERT(can_tile(t.addressEa, region_base(t.pitch), region_pitch(t.pitch), region_bank(t.pitch), t.width * s.numTileX));
            continue;
        }
        EDGE_ASSERT(can_transfer(t.addressEa, t.pitch, m.row, rows, t.borderWidth));
        const uint32_t elements = list_elements(rows, t.borderWidth);
        m.list[0] = m.list[1] = (mfc_list_element_t *)take(elements * sizeof(mfc_list_element_t));
        if (!once) m.list[1] = (mfc_list_element_t *)take(elements * sizeof(mfc_list_element_t));
    }
}

// Where the tile starts in the picture.
uint32_t place(const EdgePostProcessStage &s, const EdgePostSourceTile &t, uint32_t tile, uint32_t &x, uint32_t &y)
{
    x = tile % s.numTileX;
    y = tile / s.numTileX;
    return t.addressEa + y * t.height * t.pitch + x * t.width * t.bytesPerPixel;
}

// A tile of 128 x 64 pixels is two of the RSX, each 16 KB in one piece.
template <class F>
void each_half(const EdgePostProcessStage &s, const EdgePostSourceTile &t, uint32_t tile, F transfer)
{
    EdgePostRsxTileParams region;
    const uint32_t pitch = region_pitch(t.pitch), x = tile % s.numTileX, y = tile / s.numTileX;
    edgePostSetTileConfiguration(region_base(t.pitch), pitch, region_bank(t.pitch), &region);
    const uint32_t ea = t.addressEa + y * TILED_HEIGHT * pitch + x * TILED_WIDTH * 4;
    const vec_uint4 at = edgePostLinearToTileAddress((vec_uint4){ ea, ea + 256, ea, ea }, &region);
    transfer(0, spu_extract(at, 0) & -DMA_MAX);
    transfer(DMA_MAX, spu_extract(at, 1) & -DMA_MAX);
}

void start_input(const Layout &l, const EdgePostProcessStage &s, uint32_t tile, uint32_t side)
{
    for (uint32_t i = 0; i < EDGE_POST_MAX_TILES; ++i) {
        const EdgePostSourceTile &t = s.sources[i];
        if (t.type != EDGE_POST_TILE_INPUT || !t.addressEa) continue;
        if (t.rsxtiled) {
            each_half(s, t, tile, [&](uint32_t offset, uint32_t ea) {
                mfc_get(l.picture[i].buffer[side] + offset, ea, DMA_MAX, config.inputDmaTag, 0, 0);
            });
            continue;
        }
        uint32_t x, y;
        const uint32_t ea = place(s, t, tile, x, y), width = t.width * t.bytesPerPixel, border = t.borderWidth * t.bytesPerPixel;
        // Outside the picture: the nearest row, and any bytes of the row; after
        // the transfer edges() puts the nearest pixel there.
        const bool left = x == 0, right = x + 1u == s.numTileX;
        const int32_t first = -(int32_t)(y * t.height), last = (int32_t)((s.numTileY - y) * t.height) - 1;
        mfc_list_element_t *e = l.picture[i].list[side], *const list = e;
        const auto add = [&](uint32_t from, uint32_t size) {
            e->notify = 0;
            e->reserved = 0;
            e->size = size;
            e->eal = from;
            ++e;
        };
        for (int32_t row = -(int32_t)t.borderHeight; row < t.height + t.borderHeight; ++row) {
            const int32_t r = row < first ? first : row > last ? last : row;
            const uint32_t from = ea + r * (int32_t)t.pitch;
            if (!border) {
                add(from, width);
                continue;
            }
            const uint32_t start = left ? 0 : border;
            if (left) add(from, border);
            add(from - start, start + width + (right ? 0 : border));
            if (right) add(from, border);
        }
        mfc_getl(l.picture[i].buffer[side], 0, list, (e - list) * sizeof(mfc_list_element_t), config.inputDmaTag, 0, 0);
    }
}

// The columns left and right of the picture.
void edges(const Layout &l, const EdgePostProcessStage &s, uint32_t tile, uint32_t side)
{
    for (uint32_t i = 0; i < EDGE_POST_MAX_TILES; ++i) {
        const EdgePostSourceTile &t = s.sources[i];
        if (t.type != EDGE_POST_TILE_INPUT || !t.addressEa || !t.borderWidth) continue;
        const uint32_t x = tile % s.numTileX, size = t.bytesPerPixel, border = t.borderWidth * size, rows = t.height + 2 * t.borderHeight;
        const auto fill = [&](uint8_t *to, const uint8_t *from) {
            for (uint32_t r = 0; r < rows; ++r, to += l.picture[i].row, from += l.picture[i].row) {
                // One pixel in all places of a quadword: the border is whole ones.
                const uint32_t skew = (uintptr_t)from & 15;
                const vec_uchar16 count = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };
                const vec_uchar16 order = (vec_uchar16)spu_add((vec_ushort8)spu_and(count, (unsigned char)(size - 1)),
                                                               spu_splats((unsigned short)(skew * 0x101)));
                const vec_uchar16 q = *(const vec_uchar16 *)(from - skew), v = spu_shuffle(q, q, order);
                for (uint32_t b = 0; b < border; b += 16) *(vec_uchar16 *)(to + b) = v;
            }
        };
        uint8_t *const p = l.picture[i].buffer[side];
        const uint32_t width = t.width * size;
        if (x == 0) fill(p, p + border);
        if (x + 1u == s.numTileX) fill(p + border + width, p + border + width - size);
    }
}

void start_output(const Layout &l, const EdgePostProcessStage &s, uint32_t tile, uint32_t side)
{
    for (uint32_t i = 0; i < EDGE_POST_MAX_TILES; ++i) {
        const EdgePostSourceTile &t = s.sources[i];
        if (t.type != EDGE_POST_TILE_OUTPUT || !t.addressEa) continue;
        if (t.rsxtiled) {
            each_half(s, t, tile, [&](uint32_t offset, uint32_t ea) {
                mfc_put(l.picture[i].buffer[side] + offset, ea, DMA_MAX, config.outputDmaTag, 0, 0);
            });
            continue;
        }
        uint32_t x, y;
        const uint32_t ea = place(s, t, tile, x, y), width = t.width * t.bytesPerPixel;
        const uint8_t *const from = l.picture[i].buffer[side] + t.borderHeight * l.picture[i].row + t.borderWidth * t.bytesPerPixel;
        if (t.borderWidth) {
            for (uint32_t r = 0; r < t.height; ++r) {
                mfc_put((volatile void *)(from + r * l.picture[i].row), ea + r * t.pitch, width, config.outputDmaTag, 0, 0);
            }
            continue;
        }
        mfc_list_element_t *const list = l.picture[i].list[side];
        for (uint32_t r = 0; r < t.height; ++r) {
            list[r].notify = 0;
            list[r].reserved = 0;
            list[r].size = width;
            list[r].eal = ea + r * t.pitch;
        }
        mfc_putl((volatile void *)from, 0, list, t.height * sizeof(mfc_list_element_t), config.outputDmaTag, 0, 0);
    }
}

Tile take_tile(uint32_t ea, uint32_t stage)
{
    Tile got = {};
    atomic(ea, [&](EdgePostWorkload &w) {
        got.valid = w.stage == stage && w.tile < w.tileCount;
        got.stage = w.stage;
        got.tile = w.tile;
        if (got.valid) ++w.tile;
        return got.valid;
    });
    return got;
}

// One tile more is in main memory.  The last one of a stage starts the next.
void complete_tile(uint32_t ea)
{
    const EdgePostWorkload w = atomic(ea, [](EdgePostWorkload &v) { return ++v.tileCompleted, true; });
    if (w.tileCompleted != w.tileCount) return;

    // All others wait for this SPU now.
    if (current.flags & EDGE_POST_WRITE_RSX_LABEL) {
        uint32_t label[4] __attribute__((aligned(16)));
        const uint32_t at = current.rsxLabelAddress;
        label[at >> 2 & 3] = current.rsxLabelValue;
        mfc_put(&label[at >> 2 & 3], at, 4, config.controlDmaTag, 0, 0);
        wait(config.controlDmaTag);
    }
    // A stage that could not be set up has no tiles.
    uint32_t count = 0, next = w.stage + 1u;
    for (; next < w.stageCount; ++next) {
        uint8_t head[16] __attribute__((aligned(16)));
        mfc_get(head, stage_ea(w, next), 16, config.controlDmaTag, 0, 0);
        wait(config.controlDmaTag);
        count = head[0] * head[1];
        if (count) break;
    }
    atomic(ea, [&](EdgePostWorkload &v) {
        v.stage = (uint16_t)next;
        v.tile = v.tileCompleted = 0;
        v.tileCount = (uint16_t)count;
        return true;
    });
    if (next >= w.stageCount && config.workloadEndCallback) config.workloadEndCallback();
}

void enter(Layout &l)
{
    lay_out(l, current);
    if (current.effectCodeEa && current.effectCodeEa != code_ea) {
        EDGE_ASSERT(current.effectCodeDmaSize <= current.effectCodeSize);
        get(l.code, current.effectCodeEa, current.effectCodeDmaSize, config.controlDmaTag);
        wait(config.controlDmaTag);
        const uint32_t loaded = (current.effectCodeDmaSize + 15) & ~15u, size = (current.effectCodeSize + 15) & ~15u;
        memset(l.code + loaded, 0, size > loaded ? size - loaded : 0);
        spu_sync();
    }
    code_ea = current.effectCodeEa;
    if (l.parameters) {
        get(l.parameters, current.stageParametersEa, current.stageParametersSize, config.controlDmaTag);
        wait(config.controlDmaTag);
    }
    l.work = config.stageEnterCallback(&current, l.code);
}

void work_on(const Layout &l, uint32_t tile, uint32_t side)
{
    EdgePostTileInfo info;
    info.stage = &current;
    info.tile_x = tile % current.numTileX;
    info.tile_y = tile / current.numTileX;
    info.parameters = l.parameters;
    for (uint32_t i = 0; i < EDGE_POST_MAX_TILES; ++i) {
        const EdgePostSourceTile &t = current.sources[i];
        const Memory &m = l.picture[i];
        info.tiles[i] = m.buffer[side] ? m.buffer[side] + t.borderHeight * m.row + t.borderWidth * t.bytesPerPixel : nullptr;
    }
    if (current.flags & EDGE_POST_BREAKPOINT) spu_stop(0x3fff);
    l.work(&info);
}

// All tiles of one stage that this SPU can get.  True: give the SPU back.
bool run_stage(uint32_t ea, uint32_t stage, Tile tile)
{
    Layout l;
    enter(l);
    bool stop = false, going_out = false;
    uint32_t side = 0;
    start_input(l, current, tile.tile, side);
    while (tile.valid) {
        stop = stop || (config.pollCallback && config.pollCallback());
        // The output of the last tile left the other buffer, which the next input needs.
        Tile next = {};
        if (!stop) next = take_tile(ea, stage);
        if (going_out) wait(config.outputDmaTag);
        wait(config.inputDmaTag);
        if (going_out) complete_tile(ea);
        edges(l, current, tile.tile, side);
        if (next.valid) start_input(l, current, next.tile, side ^ 1);
        work_on(l, tile.tile, side);
        start_output(l, current, tile.tile, side);
        going_out = true;
        tile = next;
        side ^= 1;
    }
    wait(config.outputDmaTag);
    complete_tile(ea);
    if (config.stageExitCallback) config.stageExitCallback(&current, l.code);
    return stop;
}

} // namespace

void edgePostSetSpuConfig(const EdgePostSpuConfig *c)
{
    EDGE_ASSERT(((uintptr_t)c->heapStart & 15) == 0 && c->stageEnterCallback);
    config = *c;
    code_ea = 0;
}

EdgePostProcessStage *edgePostGetCurrentStage() { return &current; }

int edgePostRunWorkload(uint32_t ea)
{
    code_ea = 0;                // the program can have used the heap
    for (;;) {
        if (config.pollCallback && config.pollCallback()) return EDGEPOST_WORKLOAD_PREEMPTED;
        Tile tile = {};
        const EdgePostWorkload w = atomic(ea, [&](EdgePostWorkload &v) {
            tile.valid = v.stage < v.stageCount && v.tile < v.tileCount;
            tile.stage = v.stage;
            tile.tile = v.tile;
            if (tile.valid) ++v.tile;
            return tile.valid;
        });
        if (w.stage >= w.stageCount) return EDGEPOST_WORKLOAD_ENDED;
        if (!tile.valid) return EDGEPOST_WORKLOAD_IDLE;
        mfc_get(&current, stage_ea(w, tile.stage), sizeof current, config.controlDmaTag, 0, 0);
        wait(config.controlDmaTag);
        if (run_stage(ea, tile.stage, tile)) return EDGEPOST_WORKLOAD_PREEMPTED;
    }
}
