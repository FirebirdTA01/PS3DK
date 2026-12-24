// libedgepost: stages and workloads, for the PPU.
#include <string.h>
#include <sys/timer.h>

#include <edge/edge_assert.h>
#include <edge/post/edgepost_ppu.h>

#include "post_limits.h"

namespace {

const uint32_t SIZES[] = { 160, 90, 80, 90, 80, 60, 80, 45, 80, 30, 80, 15, 40, 22, 20, 11, 128, 64 };
const uint32_t SIZE_COUNT = sizeof SIZES / sizeof SIZES[0] / 2;

uint32_t up(uint32_t size) { return (size + 15) & ~15u; }

// What the SPU needs for one picture cut in NX x NY tiles; 0 if it cannot be cut so
// or not be transferred.
uint64_t room(const EdgePostImage &p, uint32_t nx, uint32_t ny)
{
    if (p.m_width % nx || p.m_height % ny) return 0;
    const uint32_t width = p.m_width / nx, height = p.m_height / ny, border = p.m_borders[0] * p.m_pixelSize;
    if ((width * p.m_pixelSize & 15) || (border & 15)) return 0;
    if (p.m_borders[0] > width || p.m_borders[1] > height) return 0;       // only the next tile
    const uint32_t rows = height + 2 * p.m_borders[1], row = width * p.m_pixelSize + 2 * border;
    uint64_t size = (uint64_t)row * rows * (p.m_multiplier ? p.m_multiplier : 1);      // a multiple of 16, as ROW is
    if (p.m_dir != kEdgePostScratchTile) {
        if (p.m_tiled) {
            if (width != ps3dk_post::TILED_WIDTH || height != ps3dk_post::TILED_HEIGHT || p.m_pixelSize != 4) return 0;
            if (p.m_borders[0] || p.m_borders[1]) return 0;
            if (!ps3dk_post::can_tile(p.m_ea, p.m_regionBase, p.m_pitch, p.m_bankSense, p.m_width)) return 0;
        } else {
            if (!ps3dk_post::can_transfer(p.m_ea, p.m_pitch, row, rows, p.m_borders[0])) return 0;
            size += up(ps3dk_post::list_elements(rows, p.m_borders[0]) * 8);
        }
        if (nx * ny > 1) size *= 2;
    }
    return size;
}

} // namespace

EdgePostImage::EdgePostImage(EdgePostTileDir dir, void *pEa, uint16_t w, uint16_t h, uint8_t ps, uint8_t borderX, uint8_t borderY,
                             uint8_t multiplier)
    : m_tiled(false), m_dir(dir), m_ea((uint32_t)(uintptr_t)pEa), m_pitch((uint32_t)w * ps), m_width(w), m_height(h), m_pixelSize(ps),
      m_multiplier(multiplier), m_bankSense(0), m_regionBase(0)
{
    m_borders[0] = borderX;
    m_borders[1] = borderY;
}

EdgePostImage::EdgePostImage(uint16_t w, uint16_t h, uint8_t ps, uint8_t borderX, uint8_t borderY, uint8_t multiplier)
    : m_tiled(false), m_dir(kEdgePostScratchTile), m_ea(0), m_pitch((uint32_t)w * ps), m_width(w), m_height(h), m_pixelSize(ps),
      m_multiplier(multiplier), m_bankSense(0), m_regionBase(0)
{
    m_borders[0] = borderX;
    m_borders[1] = borderY;
}

EdgePostImage edgePostMakeRsxTiledImage(EdgePostTileDir dir, void *pTileAreaBase, void *pImageBase, uint8_t bankSense, uint16_t w, uint16_t h)
{
    EDGE_ASSERT(w % ps3dk_post::TILED_WIDTH == 0 && h % ps3dk_post::TILED_HEIGHT == 0);
    EdgePostImage p(dir, pImageBase, w, h, 4);
    p.m_tiled = true;
    p.m_pitch = ps3dk_post::tiled_pitch((uint32_t)w * 4);
    p.m_regionBase = (uint32_t)(uintptr_t)pTileAreaBase;
    p.m_bankSense = bankSense;
    return p;
}

uint32_t edgePostSelectTileSize(const uint32_t *pCandidates, uint32_t numCandidates, const EdgePostImage *pImages, uint32_t numImages,
                                uint32_t heapSize)
{
    for (uint32_t i = 0; i < numCandidates; ++i) {
        const uint32_t w = pCandidates[2 * i], h = pCandidates[2 * i + 1];
        if (!w || !h || pImages[0].m_width % w || pImages[0].m_height % h) continue;
        const uint32_t nx = pImages[0].m_width / w, ny = pImages[0].m_height / h;
        if (nx == 0 || ny == 0 || nx > 255 || ny > 255) continue;
        uint64_t sum = 0;
        uint32_t k = 0;
        for (; k < numImages; ++k) {
            const uint64_t size = room(pImages[k], nx, ny);
            if (!size) break;
            sum += size;
        }
        if (k == numImages && sum <= heapSize) return i;
    }
    EDGE_ASSERT(!"no tile size fits");
    return (uint32_t)-1;
}

void edgePostSetupStage(EdgePostProcessStage *pStage, const EdgePostImage *pImages, uint32_t numImages, const void *pEffectCode,
                        uint32_t effectCodeSize, uint32_t effectCodeDmaSize, const void *pStageParameter, uint32_t stageParameterSize,
                        const uint32_t *pCandidates, uint32_t numCandidates, uint32_t totalHeapSize)
{
    EDGE_ASSERT(numImages >= 1 && numImages <= EDGE_POST_MAX_TILES);
    if (!pCandidates) {
        pCandidates = SIZES;
        numCandidates = SIZE_COUNT;
    }
    const uint32_t used = up(effectCodeSize) + (pStageParameter ? up(stageParameterSize) : 0);
    const uint32_t n = edgePostSelectTileSize(pCandidates, numCandidates, pImages, numImages, totalHeapSize > used ? totalHeapSize - used : 0);

    memset(pStage, 0, sizeof *pStage);
    if (n == (uint32_t)-1) return;
    pStage->numTileX = (uint8_t)(pImages[0].m_width / pCandidates[2 * n]);
    pStage->numTileY = (uint8_t)(pImages[0].m_height / pCandidates[2 * n + 1]);
    pStage->effectCodeSize = effectCodeSize;
    if (pEffectCode) {
        pStage->effectCodeEa = (uint32_t)(uintptr_t)pEffectCode;
        pStage->effectCodeDmaSize = effectCodeDmaSize;
    }
    if (pStageParameter) {
        pStage->stageParametersEa = (uint32_t)(uintptr_t)pStageParameter;
        pStage->stageParametersSize = stageParameterSize;
    }
    for (uint32_t i = 0; i < numImages; ++i) {
        const EdgePostImage &p = pImages[i];
        EdgePostSourceTile &t = pStage->sources[i];
        t.addressEa = p.m_ea;
        t.pitch = p.m_tiled ? ps3dk_post::pack_region(p.m_regionBase, p.m_pitch, p.m_bankSense) : p.m_pitch;
        t.width = (uint16_t)(p.m_width / pStage->numTileX);
        t.height = (uint16_t)(p.m_height / pStage->numTileY);
        t.borderWidth = p.m_borders[0];
        t.borderHeight = p.m_borders[1];
        t.bytesPerPixel = p.m_pixelSize;
        t.multiplier = p.m_multiplier;
        t.rsxtiled = p.m_tiled;
        t.type = p.m_dir;
    }
}

void edgePostInitializeWorkload(EdgePostWorkload *pWorkload, const EdgePostProcessStage *pStages, uint16_t stageCount)
{
    uint16_t first = 0, tiles = 0;
    for (; first < stageCount; ++first) {       // a stage that could not be set up has no tiles
        tiles = (uint16_t)(pStages[first].numTileX * pStages[first].numTileY);
        if (tiles) break;
    }
    pWorkload->stage = first;
    pWorkload->tile = 0;
    pWorkload->tileCompleted = 0;
    pWorkload->tileCount = tiles;
    pWorkload->stageCount = stageCount;
    pWorkload->pad = 0;
    pWorkload->processStageArrayEa = (uint32_t)(uintptr_t)pStages;
    __sync_synchronize();
}

bool edgePostIsWorkloadFinished(EdgePostWorkload *pWorkload)
{
    const bool done = *(volatile uint16_t *)&pWorkload->stage >= pWorkload->stageCount;
    __sync_synchronize();       // what the SPUs wrote before
    return done;
}

void edgePostStallForWorkload(EdgePostWorkload *pWorkload)
{
    while (!edgePostIsWorkloadFinished(pWorkload)) sys_timer_usleep(30);
}
