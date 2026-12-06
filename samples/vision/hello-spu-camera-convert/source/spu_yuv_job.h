#ifndef SPU_YUV_JOB_H
#define SPU_YUV_JOB_H
/* Shared by the PPU and the SPU threads of hello-spu-camera-convert: each SPU
 * converts rows [first_row, first_row + rows) of a packed Y0 U Y1 V frame to
 * byte RGBA (the PPU's eye_yuv422_rgba arithmetic, exactly) and to planar
 * Y, U, V.  Effective addresses are 64-bit on both sides. */
#include <stdint.h>

enum { SPU_YUV_WIDTH = 640, SPU_YUV_HEIGHT = 480, SPU_YUV_THREADS = 4,
       SPU_YUV_CHUNK_ROWS = 8 };               /* rows per DMA round */

typedef struct SpuYuvJob {
	uint64_t yuv, rgba, y, u, v;               /* frame and outputs (128-byte aligned) */
	uint64_t status;                           /* this SPU's SpuYuvStatus */
	uint32_t first_row, rows, width, pad;
} __attribute__((aligned(16))) SpuYuvJob;

typedef struct SpuYuvStatus {
	uint32_t seq;                              /* last frame finished; ~0u once exiting */
	uint32_t ticks;                            /* decrementer ticks spent on it */
	uint32_t pad[30];
} __attribute__((aligned(128))) SpuYuvStatus;

/* Mailbox commands: a frame sequence number (nonzero), or 0 to exit. */
#define SPU_YUV_EXIT 0u
#define SPU_YUV_EXITING 0xFFFFFFFFu

#endif
