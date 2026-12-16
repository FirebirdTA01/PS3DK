/* What the task reports to the PPU, one DMA of 16 bytes. */
#ifndef TASK_CLEAN_START_RESULT_H
#define TASK_CLEAN_START_RESULT_H

#include <stdint.h>

#define DATA_VALUE 0x12345678u
#define DONE_VALUE 0xc0ffeeu

typedef struct {
    uint32_t dirty;         /* bytes of the big array that were not zero */
    uint32_t small_one;     /* a small variable in .bss, 0 */
    uint32_t value;         /* a variable in .data, DATA_VALUE */
    uint32_t done;
} task_result;

#endif
