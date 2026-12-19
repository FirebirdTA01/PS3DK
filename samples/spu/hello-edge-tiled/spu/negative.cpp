// The negative of a picture.  Input and output can each be in rows or tiled.
#include <spu_intrinsics.h>
#include <sys/spu_thread.h>

#include <edge/post/edgepost_framework_spu.h>
#include <edge/post/edgepost_rsxtile.h>

#include "../source/negative.h"

static uint8_t heap[HEAP] __attribute__((aligned(128)));

static void negative(EdgePostTileInfo *t)
{
    const EdgePostSourceTile *const picture = t->stage->sources;
    const bool from_tiled = picture[1].rsxtiled, to_tiled = picture[0].rsxtiled;
    // Picture 2 is memory for one tile in rows.
    vec_uchar16 *rows = reinterpret_cast<vec_uchar16 *>(t->tiles[1]);
    if (from_tiled) {
        rows = reinterpret_cast<vec_uchar16 *>(t->tiles[2]);
        edgePostDetileFBTile(rows, t->tiles[1]);
    }
    vec_uchar16 *const out = reinterpret_cast<vec_uchar16 *>(to_tiled ? t->tiles[2] : t->tiles[0]);
    const vec_uchar16 colors = reinterpret_cast<vec_uchar16>(spu_splats(0x00ffffffu));
    for (int i = 0; i < 128 * 64 / 4; ++i) out[i] = spu_xor(rows[i], colors);
    if (to_tiled) edgePostTileFBTile(t->tiles[0], out);
}

static EdgePostTileCallback enter(const EdgePostProcessStage *, void *) { return negative; }

int main(uint64_t workload, uint64_t, uint64_t, uint64_t)
{
    EdgePostSpuConfig config = {};
    config.heapStart = heap;
    config.heapSize = sizeof heap;
    config.controlDmaTag = 1;
    config.inputDmaTag = 2;
    config.outputDmaTag = 3;
    config.stageEnterCallback = enter;
    edgePostSetSpuConfig(&config);
    int result;
    while ((result = edgePostRunWorkload(uint32_t(workload))) == EDGEPOST_WORKLOAD_IDLE) {}
    sys_spu_thread_exit(result == EDGEPOST_WORKLOAD_ENDED ? 0 : 1);
    return 0;
}
