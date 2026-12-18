/* libmstream: the equaliser's block filter.  No pointers in shared records and no
 * PS3 headers: built for the PPU, the SPU worker and the host tests. */
#ifndef MS_FFT_H
#define MS_FFT_H
#include "ms_names.h"

#define MS_EQ_BLOCK 1024   /* samples per block (measured); a new block starts every 512 */
#define MS_EQ_BANDS 512

/* The weight of each sample of a block (measured): 0.5 - 0.46 cos(2 pi n / 1024).
 * Overlapping blocks add up to 1; the halves are the fades of ms_render.c. */
extern float ms_eq_window[MS_EQ_BLOCK];

/* Fill the tables; call once before ms_eq_filter. */
void ms_eq_tables(void);

/* Multiply the spectrum of two independent blocks by the 512 band factors, in
 * place (circular inside the block, as measured).  The band factors are real, so
 * both blocks go through one complex transform: a in the real parts, b in the
 * imaginary ones.  The frequency above the last band (24000 Hz) is removed. */
void ms_eq_filter(float *a, float *b, const float *bands);

#endif
