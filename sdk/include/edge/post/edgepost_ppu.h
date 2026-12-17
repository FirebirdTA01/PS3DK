/* edge/post/edgepost_ppu.h - stages and workloads of libedgepost, for the PPU.
   C++ only, as the functions have default arguments.  */
#ifndef PS3DK_EDGEPOST_PPU_H
#define PS3DK_EDGEPOST_PPU_H

#include <edge/post/edgepost.h>

#ifdef __cplusplus

enum EdgePostTileDir {
    kEdgePostInputTile = 1,
    kEdgePostOutputTile,
    kEdgePostScratchTile
};

/* A whole picture.  Border: pixels around a tile that the filter reads too; at
   the edge of the picture they repeat the last pixel.  Tiles, borders and the
   pitch must be multiples of 16 bytes, and a border not larger than a tile.  */
struct EdgePostImage {
    EdgePostImage() {}
    EdgePostImage(EdgePostTileDir dir, void *pEa, uint16_t w, uint16_t h, uint8_t ps, uint8_t borderX = 0,
                  uint8_t borderY = 0, uint8_t multiplier = 1);
    /* Memory for a tile that is never transferred.  */
    EdgePostImage(uint16_t w, uint16_t h, uint8_t ps, uint8_t borderX = 0, uint8_t borderY = 0, uint8_t multiplier = 1);

    bool            m_tiled;
    EdgePostTileDir m_dir;
    uint32_t        m_ea;
    uint32_t        m_pitch;
    uint16_t        m_width;
    uint16_t        m_height;
    uint8_t         m_pixelSize;
    uint8_t         m_borders[2];
    uint8_t         m_multiplier;
    uint8_t         m_bankSense;        /* these two if m_tiled */
    uint32_t        m_regionBase;
};

/* A picture in a tiled region of the RSX (cellGcmSetTileInfo), 4 bytes for a pixel.
   pTileAreaBase is where the region starts, bankSense its bank.  w is a multiple of
   128, h of 64; the picture starts at a multiple of 128 pixels and 64 rows of the
   region.  The pitch is cellGcmGetTiledPitchSize(w * 4): set m_pitch if the region has
   another one, which must be a multiple of 512.  Tiles are 128 x 64 without border, in
   the order of the RSX: see edge/post/edgepost_rsxtile.h for the SPU.  */
EdgePostImage edgePostMakeRsxTiledImage(EdgePostTileDir dir, void *pTileAreaBase, void *pImageBase, uint8_t bankSense,
                                        uint16_t w, uint16_t h);

/* Candidates are pairs of width and height of a tile of the first picture.  The
   number of the first pair that divides all pictures, fits in heapSize bytes and
   can be transferred; -1 if none does.  With its border, a tile has at most 16384
   bytes in a row and 2048 rows, or 682 if it has a border on the left and right.  */
uint32_t edgePostSelectTileSize(const uint32_t *pCandidates, uint32_t numCandidates, const EdgePostImage *pImages,
                                uint32_t numImages, uint32_t heapSize);

/* Without pCandidates: sizes for 1280x720 and its halves.  The stage must not
   change while a workload with it runs.  If no size fits, the stage has no tiles
   (numTileX is 0) and a workload goes on with the next one.  */
void edgePostSetupStage(EdgePostProcessStage *pStage, const EdgePostImage *pImages, uint32_t numImages,
                        const void *pEffectCode = 0, uint32_t effectCodeSize = 0, uint32_t effectCodeDmaSize = 0,
                        const void *pStageParameter = 0, uint32_t stageParameterSize = 0,
                        const uint32_t *pCandidates = 0, uint32_t numCandidates = 0,
                        uint32_t totalHeapSize = EDGEPOST_DEFAULT_HEAP_SIZE);

/* Before each run of a workload.  */
void edgePostInitializeWorkload(EdgePostWorkload *pWorkload, const EdgePostProcessStage *pStages, uint16_t stageCount);
bool edgePostIsWorkloadFinished(EdgePostWorkload *pWorkload);
/* Looks again and again, with short sleeps.  */
void edgePostStallForWorkload(EdgePostWorkload *pWorkload);

#endif
#endif
