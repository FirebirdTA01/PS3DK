// One SPU of the glow: libedgepost brings the tiles, the functions here work on
// them row by row.
#include <spu_intrinsics.h>
#include <spu_mfcio.h>
#include <sys/spu_thread.h>

#include <edge/post/edgepost_framework_spu.h>
#include <edge/post/edgepost_spu.h>

#include "../source/glow.h"

static uint8_t heap[HEAP] __attribute__((aligned(128)));
static Report report;

// Half the size, and only what is bright.
static void bright(EdgePostTileInfo *t)
{
    const Glow &g = *static_cast<const Glow *>(t->parameters);
    const uint32_t width = t->stage->sources[0].width, stride = t->stage->sources[1].width * 4;
    for (uint32_t y = 0; y < t->stage->sources[0].height; ++y) {
        uint8_t *const out = t->tiles[0] + y * width * 4;
        edgePostDownsample8(out, t->tiles[1] + 2 * y * stride, stride, width);
        edgePostBloomCapture8(out, out, width, spu_splats(g.exposure), spu_splats(g.least), spu_splats(g.over));
    }
    ++report.tiles;
}

// The input has a border: its rows are longer.
static void across(EdgePostTileInfo *t)
{
    const vec_float4 weights = *static_cast<const vec_float4 *>(t->parameters);
    const EdgePostSourceTile &in = t->stage->sources[1];
    const uint32_t stride = (in.width + 2 * in.borderWidth) * 4;
    for (uint32_t y = 0; y < in.height; ++y)
        edgePostGauss7x1_8(t->tiles[0] + y * in.width * 4, t->tiles[1] + y * stride, in.width, weights);
    ++report.tiles;
}

static void down(EdgePostTileInfo *t)
{
    const vec_float4 weights = *static_cast<const vec_float4 *>(t->parameters);
    const EdgePostSourceTile &in = t->stage->sources[1];
    const uint32_t stride = in.width * 4;
    for (uint32_t y = 0; y < in.height; ++y)
        edgePostGauss1x7_8(t->tiles[0] + y * stride, t->tiles[1] + y * stride, stride, in.width, weights);
    ++report.tiles;
}

// Picture 3 is memory for two rows.
static void add(EdgePostTileInfo *t)
{
    const vec_uint4 strength = spu_splats(static_cast<const Glow *>(t->parameters)->strength);
    const EdgePostSourceTile &out = t->stage->sources[0], &glow = t->stage->sources[2];
    const uint32_t row = out.width * 4, stride = (glow.width + 2 * glow.borderWidth) * 4;
    for (uint32_t y = 0; y < out.height; y += 2) {
        edgePostUpsample8(t->tiles[3], t->tiles[2] + y / 2 * stride, stride, row, out.width);
        edgePostAddSat8(t->tiles[0] + y * row, t->tiles[1] + y * row, t->tiles[3], strength, 2 * out.width);
    }
    ++report.tiles;
}

static EdgePostTileCallback enter(const EdgePostProcessStage *stage, void *)
{
    // Not a table: the image can be at any address, so it has no addresses in its data.
    switch (stage->user0) {
    case BRIGHT: return bright;
    case ACROSS: return across;
    case DOWN:   return down;
    default:     return add;
    }
}

static void ended() { ++report.ended; }

int main(uint64_t workload, uint64_t report_ea, uint64_t, uint64_t)
{
    EdgePostSpuConfig config = {};
    config.heapStart = heap;
    config.heapSize = sizeof heap;
    config.controlDmaTag = 1;
    config.inputDmaTag = 2;
    config.outputDmaTag = 3;
    config.stageEnterCallback = enter;
    config.workloadEndCallback = ended;
    edgePostSetSpuConfig(&config);

    // Idle: the other SPUs have the last tiles of a stage.  A program with other
    // work would do some of it now.
    int result;
    while ((result = edgePostRunWorkload(uint32_t(workload))) == EDGEPOST_WORKLOAD_IDLE) ++report.idle;
    report.failed = result != EDGEPOST_WORKLOAD_ENDED;
    mfc_put(&report, report_ea, sizeof report, 1, 0, 0);
    mfc_write_tag_mask(1 << 1);
    mfc_read_tag_status_all();
    sys_spu_thread_exit(0);
    return 0;
}
