/* hello-spu-codegen-bench - PPU side.
 *
 * Starts one SPU thread that runs eleven code-generation kernels and DMAs
 * back one row per kernel: the best decrementer tick count over five runs
 * and the result checksum.  Prints one line per kernel and a verdict.
 *
 * The eight integer kernels must match checksums computed on the host from
 * the same source (tests/host/spu-codegen-bench-kernels-test.sh keeps them
 * in step).  The three float kernels are not checked against constants,
 * because SPU single precision rounds toward zero; their checksums are
 * printed so that two builds of the sample (two compilers) can be compared
 * line by line.  Every kernel must give the same checksum on all runs.
 *
 * Ticks are SPU decrementer ticks (79.8 MHz on a retail PS3).  To compare
 * compilers, build the sample with each and compare the ticks column.
 */
#include <stdio.h>
#include <stdint.h>
#include <string.h>

#include <ppu-types.h>
#include <sys/spu.h>

#include "bench_shared.h"
#include "hello_spu_codegen_bench_bin.h"

#define ptr2ea(x) ((u64)((uintptr_t)(x)))

#define CHECK(call) do { \
    s32 rc_ = (call); \
    if (rc_ != 0) { \
        printf("SPUCGBENCH_FAIL %s rc=0x%08x\n", #call, (unsigned)rc_); \
        return 1; \
    } \
} while (0)

/* Host-computed checksums of the integer kernels; 0 = float kernel, not
   checked against a constant. */
static const uint32_t expected[BENCH_KERNELS] = {
    0x3b5fc603u, /* copy_words */
    0x79373a4cu, /* state_machine */
    0x36c4e64eu, /* crc32 */
    0x052ed7cfu, /* sort */
    0,           /* ray_box (float) */
    0,           /* particles (float) */
    0x388ab4a2u, /* lz_decode */
    0,           /* mat4_transform (float) */
    0xf777e956u, /* record_gather */
    0x6f626d1du, /* entity_flags */
    0xc9208b4au, /* bulk_copy */
};

static bench_result result __attribute__((aligned(128)));

int main(int argc, char **argv)
{
    static const char *const names[BENCH_KERNELS] = BENCH_NAMES;
    sysSpuImage image;
    u32 group_id, thread_id, cause, status;
    (void)argc; (void)argv;

    memset(&result, 0, sizeof(result));
    __sync_synchronize();

    CHECK(sysSpuInitialize(6, 0));
    CHECK(sysSpuImageImport(&image, hello_spu_codegen_bench_bin, 0));

    sysSpuThreadGroupAttribute grpattr = {
        .nsize     = 10,
        .name      = (const char *)ptr2ea("spucgbenc"),
        .type      = 0,
        .option.ct = 0,
    };
    CHECK(sysSpuThreadGroupCreate(&group_id, 1, 100, &grpattr));

    sysSpuThreadAttribute attr = {
        .name   = (const char *)ptr2ea("spucgbent"),
        .nsize  = 10,
        .option = SPU_THREAD_ATTR_NONE,
    };
    sysSpuThreadArgument arg = {
        .arg0 = ptr2ea(&result),
        .arg1 = 0,
        .arg2 = 0,
        .arg3 = 0,
    };

    CHECK(sysSpuThreadInitialize(&thread_id, group_id, 0, &image, &attr, &arg));
    CHECK(sysSpuThreadGroupStart(group_id));
    CHECK(sysSpuThreadGroupJoin(group_id, &cause, &status));
    CHECK(sysSpuThreadGroupDestroy(group_id));
    CHECK(sysSpuImageClose(&image));
    __sync_synchronize();

    int fail = 0;
    if (cause != SPU_THREAD_GROUP_JOIN_ALL_THREADS_EXIT || status != 0) {
        printf("SPUCGBENCH_FAIL join cause=%u status=%u\n", cause, status);
        fail = 1;
    }
    if (result.magic != BENCH_MAGIC || result.kernels != BENCH_KERNELS ||
        result.runs != BENCH_RUNS) {
        printf("SPUCGBENCH_FAIL result block magic=0x%08x kernels=%u runs=%u\n",
               result.magic, result.kernels, result.runs);
        return 1;
    }

    printf("SPUCGBENCH kernel ticks check verdict\n");
    for (int k = 0; k < BENCH_KERNELS; k++) {
        const bench_row *row = &result.row[k];
        const char *verdict = "ok";
        if (!row->check_stable)
            verdict = "UNSTABLE";
        else if (expected[k] != 0 && row->check != expected[k])
            verdict = "WRONG";
        else if (expected[k] == 0)
            verdict = "ok-float";
        if (verdict[0] != 'o')
            fail = 1;
        printf("SPUCGBENCH %-14s %10u 0x%08x %s\n",
               names[k], row->ticks, row->check, verdict);
    }
    printf(fail ? "SPUCGBENCH_FAIL\n" : "SPUCGBENCH_PASS\n");
    return fail;
}
