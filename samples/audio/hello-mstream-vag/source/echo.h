/* echo.h - what the PPU and the SPU effect agree on.  See spu/echo.c. */
#ifndef ECHO_H
#define ECHO_H

#include <stdint.h>

#define ECHO_SAMPLES   (36 * 512)     /* 384 ms: three sixteenth notes; whole halves of a block */
#define ECHO_CHANNELS  2              /* left and right */
#define ECHO_BYTES     (ECHO_CHANNELS * ECHO_SAMPLES * 4)

/* The parameters of the slot.  The library brings them to the SPU for every call, and brings back
 * what lies behind byte 128: only there may the effect keep something. */
typedef struct echo_param {
	uint32_t line;                    /* the address of ECHO_BYTES, all 0 at first, 128-byte aligned */
	float    feedback;                /* how loud each repeat is, against the one before */
	uint8_t  unused[120];
	uint32_t at[ECHO_CHANNELS];       /* where the next block goes in the line; begins at 0 */
} echo_param;

#endif /* ECHO_H */
