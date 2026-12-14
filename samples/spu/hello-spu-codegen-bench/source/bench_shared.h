/* hello-spu-codegen-bench - layout shared by the PPU and SPU sides. */
#ifndef HELLO_SPU_CODEGEN_BENCH_SHARED_H
#define HELLO_SPU_CODEGEN_BENCH_SHARED_H

#include <stdint.h>

#define BENCH_KERNELS 11
#define BENCH_RUNS 5
#define BENCH_MAGIC 0x53504342u /* "SPCB" */

/* One row per kernel: the best (lowest) decrementer tick count over
   BENCH_RUNS runs and the result checksum, which must be the same on
   every run and with every compiler. */
typedef struct {
    uint32_t ticks;
    uint32_t check;
    uint32_t check_stable; /* 1 when every run gave the same checksum */
    uint32_t pad;
} bench_row;

typedef struct {
    uint32_t magic;
    uint32_t kernels;
    uint32_t runs;
    uint32_t pad;
    bench_row row[BENCH_KERNELS];
} __attribute__((aligned(128))) bench_result;

/* Kernel names, in row order. */
#define BENCH_NAMES \
    { "copy_words", "state_machine", "crc32", "sort", \
      "ray_box", "particles", "lz_decode", "mat4_transform", \
      "record_gather", "entity_flags", "bulk_copy" }

#endif
