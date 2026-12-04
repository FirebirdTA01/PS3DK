/* gcm-spu-words: the block the SPU puts to the PPU.  Same layout on both
 * sides (fixed-width fields only); its size is a multiple of 16 bytes (a DMA
 * size rule) and the PPU block is 128-byte aligned. */
#ifndef GCM_SPU_WORDS_RESULT_H
#define GCM_SPU_WORDS_RESULT_H

#include <stdint.h>

#define GSW_MATRIX_KINDS 8
#define GSW_DONE_MAGIC   0x47535744u   /* "GSWD" */

typedef struct {
    uint32_t count;        /* words the case used */
    uint32_t canary_ok;    /* 1: the canary past them survived */
    uint32_t pad[2];
    uint32_t words[GSW_MAX_WORDS];
} gsw_case_result;

typedef struct {
    gsw_case_result c[GSW_NCASES];
    uint32_t matrix_fail;  /* bit (writer * 16 + kind): that matrix case failed */
    uint32_t done;         /* GSW_DONE_MAGIC once everything is filled in */
    uint32_t pad[30];
} gsw_result;

#endif
