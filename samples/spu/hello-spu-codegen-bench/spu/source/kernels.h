/* hello-spu-codegen-bench - kernel table (SPU and host builds). */
#ifndef HELLO_SPU_CODEGEN_BENCH_KERNELS_H
#define HELLO_SPU_CODEGEN_BENCH_KERNELS_H

#include <stdint.h>
#include "bench_shared.h"

/* Kernel k (0 .. BENCH_KERNELS-1): setup is not timed; run is timed and
   returns the checksum. */
void bench_setup(int k);
uint32_t bench_run(int k);

#endif
