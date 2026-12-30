/* cell/mstream_effect.h - writing an effect for libmstream (SPU side).
 *
 * An effect is a small position-independent SPU program.  Link it with
 *   spu-elf-gcc -O2 -fpic -nostartfiles -nostdlib -Wl,-entry=DSPPlugInSetup effect.c -o effect.pic
 * and load it on the PPU with cellMSDSPLoadDSPFromMemory.  The program has no start-up code: define DSPPlugInSetup, which fills in the two functions and the domain.
 *
 * A block has 1024 values and starts 512 samples after the one before.
 *   CELL_MS_EFFECT_TIME       1024 samples, for buses named in cellMSCoreRoutingInit.
 *   CELL_MS_EFFECT_FREQUENCY  512 frequencies as pairs (real, imaginary) of the windowed samples.
 * An effect runs only on a stream or bus that works in its domain.
 *
 * Keep nothing between two calls but in `param`: static data is shared by every stream and bus
 * that uses the effect, and `work` is scratch memory that other effects use too.
 *
 * The stack is small: stay well below 15 KiB with everything you call.  Large buffers go into `work`,
 * never into local arrays.
 *
 * DMA: an effect uses tag 2 (CELL_MS_EFFECT_DMA_TAG) and waits for all its transfers before it returns.
 * Tag 1 is the library's. */
#ifndef __PS3DK_CELL_MSTREAM_EFFECT_H__
#define __PS3DK_CELL_MSTREAM_EFFECT_H__

#ifndef __SPU__
#error "cell/mstream_effect.h is for SPU programs"
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define CELL_MS_EFFECT_FREQUENCY      0
#define CELL_MS_EFFECT_TIME           1
#define CELL_MS_EFFECT_BLOCK          1024    /* values in a block */
#define CELL_MS_EFFECT_PARAM_BYTES    248     /* the slot's parameters, 16-byte aligned */
#define CELL_MS_EFFECT_PARAM_OWN      128     /* from here on the effect may write: it is kept */
#define CELL_MS_EFFECT_WORK_BYTES     40960   /* 128-byte aligned */
#define CELL_MS_EFFECT_DMA_TAG        2       /* the tag of an effect's own transfers */

typedef struct CellMSEffectInfo {
	int call;               /* a stream: -1; a bus: which of its 8 mask pairs */
	char in_mask;           /* the channels added up in `in`, bit 0 is the first */
	char out_mask;          /* the channels that get `out` */
	int state;              /* 0; 1 in the block where a stream's data ends, then 2, 3, ... */
	void *reserved0, *reserved1;
	float *reserved2;
	unsigned char reserved3;
	void *reserved4;
	int reserved5, reserved6;
	int half_blocks;        /* 0 */
	int samples;            /* values to write in a block that works on samples: 1024 */
} CellMSEffectInfo;

typedef struct CellMSEffect {
	/* Once after the effect is put in a slot, before its first block.  May be 0. */
	void (*init)(char *param, void *work, CellMSEffectInfo *info);
	/* Every block: write all 1024 values of `out`.  Return 1 to go on after the stream's data has
	 * ended (an echo that still sounds), 0 otherwise. */
	int (*apply)(float *in, float *out, char *param, void *work, CellMSEffectInfo *info);
	int domain;             /* CELL_MS_EFFECT_* */
} CellMSEffect;

void DSPPlugInSetup(CellMSEffect *effect);

#ifdef __cplusplus
}
#endif
#endif /* __PS3DK_CELL_MSTREAM_EFFECT_H__ */
