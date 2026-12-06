#ifndef RAW_JOB_H
#define RAW_JOB_H
/* Shared by the PPU and the SPU threads of hello-spu-camera-raw: each SPU
 * demosaics rows [first_row, first_row + rows) of a W x H Bayer RAW8 frame
 * into byte RGBA, with bayer.c's arithmetic exactly (bilinear, integer,
 * mirrored borders).  Effective addresses are 64-bit on both sides. */
#include <stdint.h>

enum { RAW_W = 640, RAW_H = 480, RAW_THREADS = 4, RAW_CHUNK_ROWS = 8 };

typedef struct RawJob {
	uint64_t raw, rgba;        /* frame and output (128-byte aligned) */
	uint64_t status;           /* this SPU's RawStatus */
	uint32_t first_row, rows, pattern, pad;   /* pattern: 0 RGGB, 1 GRBG, 2 GBRG, 3 BGGR */
} __attribute__((aligned(16))) RawJob;

typedef struct RawStatus {
	uint32_t seq;              /* last frame finished; ~0u once exiting */
	uint32_t ticks;            /* decrementer ticks spent on it */
	uint32_t pad[30];
} __attribute__((aligned(128))) RawStatus;

#define RAW_EXIT 0u
#define RAW_EXITING 0xFFFFFFFFu

#endif
