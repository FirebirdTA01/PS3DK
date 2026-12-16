/* What the PPU and SPU parts of hello-daisy-dataflow share. */
#ifndef HELLO_DAISY_DATAFLOW_H
#define HELLO_DAISY_DATAFLOW_H
#include <stdint.h>

/* the picture: TILES_X * TILES_Y tiles of TILE * TILE pixels */
static const uint32_t TILE = 16;
static const uint32_t TILES_X = 8, TILES_Y = 16;
static const uint32_t TILES = TILES_X * TILES_Y;
static const uint32_t WIDTH = TILE * TILES_X, HEIGHT = TILE * TILES_Y;
static const uint32_t DEPTH = 4;

struct Tile { uint32_t pixel[TILE][TILE]; };

enum Role {
	READER,         /* picture tiles -> ScatterPipe */
	WORKER,         /* ScatterPipe -> work -> GatherPipe */
	WRITER,         /* GatherPipe -> list of tiles */
	SHARED_WORKER   /* picture -> work -> picture, the SPUs share the tiles */
};

/* every area is 128-byte aligned; the queue areas start as zero */
struct Shared {
	uint32_t queue[2][64];          /* ScatterPipe, GatherPipe */
	uint32_t interlock[32];
	uint32_t lockIn[32];
	uint32_t workedOn[8][4];        /* tiles per SPU */
	Tile scatter[DEPTH], gather[DEPTH];
	uint32_t in[HEIGHT][WIDTH];
	Tile list[TILES];
	uint32_t out[HEIGHT][WIDTH];
} __attribute__((aligned(128)));

static inline uint32_t work(uint32_t pixel) { return pixel * 3 + 1; }
#endif
