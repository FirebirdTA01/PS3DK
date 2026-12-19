/* edge/post/edgepost.h - filters over whole pictures on the SPUs, tile by tile
   (libedgepost): what the PPU and the SPUs share.

   A stage is one filter with up to four pictures.  All its pictures are cut in
   the same number of tiles; a tile of each goes through local store together.
   The stages of a workload run one after the other, on any number of SPUs.

   Guide: docs/edge-post.md.  */
#ifndef PS3DK_EDGEPOST_H
#define PS3DK_EDGEPOST_H

#include <edge/edge_stdint.h>
#include <edge/edge_stdbool.h>

#define EDGEPOST_DEFAULT_HEAP_SIZE (1024 * 220)

/* EdgePostProcessStage::flags */
#define EDGE_POST_WRITE_RSX_LABEL 0x01      /* write the label when the stage is done */
#define EDGE_POST_BREAKPOINT      0x02      /* stop for the debugger before each tile */

/* EdgePostSourceTile::type */
#define EDGE_POST_TILE_INPUT   1
#define EDGE_POST_TILE_OUTPUT  2
#define EDGE_POST_TILE_SCRATCH 3

#define EDGE_POST_MAX_TILES 4

/* A picture of a stage.  The size is that of one tile.  */
typedef struct EdgePostSourceTile {
    uint32_t addressEa;             /* of the picture; 0: not there */
    uint32_t pitch;                 /* with rsxtiled: only for the library */
    uint16_t width, height;         /* without border */
    uint8_t  borderWidth, borderHeight;
    uint8_t  bytesPerPixel;
    uint8_t  multiplier : 5;        /* room in local store, times the size of the tile */
    uint8_t  rsxtiled : 1;
    uint8_t  type : 2;
} __attribute__((aligned(16))) EdgePostSourceTile;

typedef struct EdgePostProcessStage {
    uint8_t  numTileX, numTileY;
    uint8_t  pad;
    uint8_t  flags;
    uint32_t rsxLabelAddress;
    uint32_t rsxLabelValue;
    uint32_t effectCodeEa;          /* loaded before the stage starts; 0: nothing */
    uint32_t effectCodeSize;        /* room for it, with .bss */
    uint32_t effectCodeDmaSize;     /* what is loaded */
    uint32_t stageParametersEa;
    uint32_t stageParametersSize;
    uint32_t user0, user1, user2, user3;
    __extension__ union {
        uint32_t userDataI[4];
        float    userDataF[4];
    };
    EdgePostSourceTile sources[EDGE_POST_MAX_TILES];
} __attribute__((aligned(128))) EdgePostProcessStage;

/* The SPUs change the first eight bytes with atomic transfers.  */
typedef struct EdgePostWorkload {
    uint16_t stage;                 /* stageCount: all done */
    uint16_t tile;                  /* the next one that nobody has */
    uint16_t tileCompleted;
    uint16_t tileCount;             /* of this stage */
    uint16_t stageCount;
    uint16_t pad;
    uint32_t processStageArrayEa;
} __attribute__((aligned(16))) EdgePostWorkload;

#endif
