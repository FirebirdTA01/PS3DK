// The SPU works on one row of blocks at a time: four lines of pixels in, one row
// of blocks out, and back again.
#include <stddef.h>
#include <spu_intrinsics.h>
#include <spu_mfcio.h>
#include <sys/spu_thread.h>

#include <edge/dxt/edgedxt.h>

#include "../source/dxt.h"

static uint32_t pixels[4][SIZE] __attribute__((aligned(128)));
static uint32_t again[4][SIZE] __attribute__((aligned(128)));
static uint8_t blocks[BLOCKS * 16] __attribute__((aligned(128)));
static uint32_t ticks[4] __attribute__((aligned(16)));

static void wait(uint32_t tag)
{
    mfc_write_tag_mask(1u << tag);
    mfc_read_tag_status_all();
}

static void compress(int mode)
{
    switch (mode) {
    case DXT1:  edgeDxtCompress1(blocks, pixels, sizeof pixels[0], BLOCKS); break;
    case DXT1A: edgeDxtCompress1a(blocks, pixels, sizeof pixels[0], BLOCKS, ALPHA_TEST); break;
    case DXT3:  edgeDxtCompress3(blocks, pixels, sizeof pixels[0], BLOCKS); break;
    default:    edgeDxtCompress5(blocks, pixels, sizeof pixels[0], BLOCKS); break;
    }
}

static void decompress(int mode)
{
    switch (mode) {
    case DXT1:
    case DXT1A: edgeDxtDecompress1(blocks, again, sizeof again[0], BLOCKS); break;
    case DXT3:  edgeDxtDecompress3(blocks, again, sizeof again[0], BLOCKS); break;
    default:    edgeDxtDecompress5(blocks, again, sizeof again[0], BLOCKS); break;
    }
}

int main(uint64_t shared, uint64_t, uint64_t, uint64_t)
{
    const uint64_t in = shared + offsetof(Shared, in), out = shared + offsetof(Shared, out);
    const uint64_t packed = shared + offsetof(Shared, blocks);

    spu_writech(SPU_WrDec, 0xffffffff);
    for (int mode = 0; mode < MODES; ++mode) {
        ticks[0] = ticks[1] = 0;
        for (int y = 0; y < BLOCKS; ++y) {
            mfc_get(pixels, in + y * sizeof pixels, sizeof pixels, 1, 0, 0);
            wait(1);
            const uint32_t t0 = spu_readch(SPU_RdDec);
            compress(mode);
            const uint32_t t1 = spu_readch(SPU_RdDec);
            decompress(mode);
            const uint32_t t2 = spu_readch(SPU_RdDec);
            ticks[0] += t0 - t1;
            ticks[1] += t1 - t2;
            mfc_put(blocks, packed + (mode * BLOCKS + y) * sizeof blocks, sizeof blocks, 2, 0, 0);
            mfc_put(again, out + (mode * BLOCKS + y) * sizeof again, sizeof again, 2, 0, 0);
            wait(2);
        }
        mfc_put(ticks, shared + offsetof(Shared, ticks) + mode * sizeof ticks, sizeof ticks, 2, 0, 0);
        wait(2);
    }
    sys_spu_thread_exit(0);
    return 0;
}
