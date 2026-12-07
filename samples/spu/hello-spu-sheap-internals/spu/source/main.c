/* hello-spu-sheap-internals -- SPU side.
 *
 * Exercises all 13 low-level libsheap.a internal entry points on real SPU
 * local storage and PPU-allocated 128-byte-aligned main memory, then DMAs a
 * summary report back to the PPU.
 */
#include <stddef.h>
#include <stdint.h>
#include <spu_mfcio.h>
#include <sys/spu_thread.h>
#include <cell/sheap.h>

#include "shared.h"

#define DMA_TAG_CTRL  1u
#define DMA_TAG_FILL  2u
#define DMA_TAG_PLAIN 3u
#define DMA_TAG_KEYED 4u

static SheapInternalsParams params;
static SheapInternalsReport report;
static uint32_t local_tree[32] __attribute__((aligned(128)));

static uint32_t g_checks;
static uint32_t g_failures;
static uint64_t g_fail_mask;

static void check(int cond)
{
    uint32_t idx = g_checks++;

    if (!cond) {
        ++g_failures;
        if (idx < 64u)
            g_fail_mask |= (1ULL << idx);
    }
}

static void dma_wait(uint32_t tag)
{
    mfc_write_tag_mask(1u << tag);
    mfc_read_tag_status_all();
}

int main(uint64_t arg1, uint64_t arg2, uint64_t arg3, uint64_t arg4)
{
    uint64_t params_ea = arg1;
    uint64_t tsz, off1 = 0, off2 = 0, off3 = 0;
    uint64_t plain_blk = 0, keyed_blk = 0, obj = 0, obj2 = 0, del1 = 0, del2 = 0;

    (void)arg2;
    (void)arg3;
    (void)arg4;

    mfc_get(&params, params_ea, sizeof(params), DMA_TAG_CTRL, 0, 0);
    dma_wait(DMA_TAG_CTRL);

    /* 1. cellNodeStateTree* on SPU local storage (9984 B buffer). */
    check(cellNodeStateTreeSize(0) == 0 && cellNodeStateTreeSize(129) == 0);
    tsz = cellNodeStateTreeSize(9984);
    check(tsz == 128 && cellNodeStateTreeSize(65536) == 256);

    check(cellNodeStateTreeInitialize(NULL, tsz, 9984) == (int)CELL_SHEAP_ERROR_INVAL);
    check(cellNodeStateTreeInitialize(local_tree, tsz - 4, 9984) == (int)CELL_SHEAP_ERROR_INVAL);
    check(cellNodeStateTreeInitialize(local_tree, tsz, 9984) == CELL_OK);

    report.tree_size = tsz;
    report.tree_max_fresh = cellNodeStateTreeQueryMax(local_tree, 9984);
    check(report.tree_max_fresh == 8192);
    check(cellNodeStateTreeQueryFree(local_tree, 9984) == 9984);

    check(cellNodeStateTreeAllocateFromLeft(local_tree, 9984, 16384, &off1)
          == (int)CELL_SHEAP_ERROR_SHORTAGE);
    check(cellNodeStateTreeAllocateFromLeft(local_tree, 9984, 2048, &off1) == CELL_OK
          && off1 == 0);
    check(cellNodeStateTreeAllocateFromLeft(local_tree, 9984, 2048, &off2) == CELL_OK
          && off2 == 2048);
    check(cellNodeStateTreeAllocateFromLeft(local_tree, 9984, 100, &off3) == CELL_OK
          && off3 == 4096);
    check(cellNodeStateTreeQueryFree(local_tree, 9984) == 9984 - 2048 - 2048 - 128);

    check(cellNodeStateTreeFree(local_tree, 9984, 64) == (int)CELL_SHEAP_ERROR_INVAL);
    check(cellNodeStateTreeFree(local_tree, 9984, off1) == CELL_OK
          && cellNodeStateTreeFree(local_tree, 9984, off2) == CELL_OK
          && cellNodeStateTreeFree(local_tree, 9984, off3) == CELL_OK);
    report.tree_off1 = off1;
    report.tree_off2 = off2;
    report.tree_free_after = cellNodeStateTreeQueryFree(local_tree, 9984);
    check(report.tree_free_after == 9984
          && cellNodeStateTreeQueryMax(local_tree, 9984) == 8192);

    /* 2. mfc_memset and _cellSheapMemset (PPU checks bytes and canaries). */
    mfc_memset(0, 0xee, 64, DMA_TAG_FILL);
    mfc_memset(params.ea_fill_buf, 0xee, 0, DMA_TAG_FILL);
    mfc_memset(params.ea_fill_buf, 0xee, 64, 32);
    mfc_memset(params.ea_fill_buf + SHEAP_INT_MFC_OFF, SHEAP_INT_MFC_VAL,
               SHEAP_INT_MFC_LEN, DMA_TAG_FILL);

    check(_cellSheapMemset(0, 0x33, 16, DMA_TAG_FILL) == (int)CELL_SHEAP_ERROR_INVAL);
    check(_cellSheapMemset(params.ea_fill_buf, 0x33, 16, 32) == (int)CELL_SHEAP_ERROR_INVAL);
    check(_cellSheapMemset(params.ea_fill_buf, 0x33, 0, DMA_TAG_FILL) == CELL_OK);
    check(_cellSheapMemset(params.ea_fill_buf + SHEAP_INT_SHEAP_OFF,
                           SHEAP_INT_SHEAP_VAL, SHEAP_INT_SHEAP_LEN,
                           DMA_TAG_FILL) == CELL_OK);

    /* 3. _cellSheapInitialize: plain (keyed=0) and keyed (keyed=1). */
    check(_cellSheapInitialize(params.ea_plain_heap, 2047, DMA_TAG_PLAIN, 0)
          == (int)CELL_SHEAP_ERROR_INVAL);
    check(_cellSheapInitialize(params.ea_plain_heap, params.plain_size,
                               DMA_TAG_PLAIN, 0) == CELL_OK);
    check(cellSheapQueryFree(params.ea_plain_heap) == 9984);
    plain_blk = cellSheapAllocate(params.ea_plain_heap, 2048);
    check(plain_blk == params.ea_plain_heap + 256);
    check(cellSheapFree(params.ea_plain_heap, plain_blk) == CELL_OK
          && cellSheapQueryFree(params.ea_plain_heap) == 9984);

    check(_cellSheapInitialize(params.ea_keyed_heap, 2176, DMA_TAG_KEYED, 1)
          == (int)CELL_SHEAP_ERROR_INVAL);
    check(_cellSheapInitialize(params.ea_keyed_heap, params.keyed_size,
                               DMA_TAG_KEYED, 1) == CELL_OK);
    check(cellKeySheapQueryFree(params.ea_keyed_heap) == 7936);

    /* 4. _cellKeySheap* lock-line key-table transaction lifecycle. */
    check(_cellKeySheapNewObject(params.ea_plain_heap, 19, &obj)
          == (int)CELL_SHEAP_ERROR_INVAL);
    check(_cellKeySheapDeleteObject(params.ea_keyed_heap, 19, &del1)
          == (int)CELL_SHEAP_ERROR_BUSY);
    check(_cellKeySheapFinalizeDelete(params.ea_keyed_heap, 19)
          == (int)CELL_SHEAP_ERROR_BUSY);

    /* Creator -> cancel -> recreate -> publish -> attach -> detach -> delete. */
    obj = 0xdeadbeefULL;
    check(_cellKeySheapNewObject(params.ea_keyed_heap, 19, &obj) == CELL_OK
          && obj == 0);
    check(_cellKeySheapFinalizeNew(params.ea_keyed_heap, 19, 0) == CELL_OK);

    check(_cellKeySheapNewObject(params.ea_keyed_heap, 19, &obj) == CELL_OK
          && obj == 0);
    keyed_blk = cellSheapAllocate(params.ea_keyed_heap, 512);
    check(keyed_blk != 0);
    check(_cellKeySheapFinalizeNew(params.ea_keyed_heap, 19, keyed_blk + 64)
          == (int)CELL_SHEAP_ERROR_INVAL);
    check(_cellKeySheapFinalizeNew(params.ea_keyed_heap, 19, keyed_blk) == CELL_OK);

    check(_cellKeySheapNewObject(params.ea_keyed_heap, 19, &obj2) == CELL_OK
          && obj2 == keyed_blk);

    del1 = 0xdeadbeefULL;
    check(_cellKeySheapDeleteObject(params.ea_keyed_heap, 19, &del1) == CELL_OK
          && del1 == 0);
    del2 = 0;
    check(_cellKeySheapDeleteObject(params.ea_keyed_heap, 19, &del2) == CELL_OK
          && del2 == keyed_blk);
    check(cellSheapFree(params.ea_keyed_heap, del2) == CELL_OK);
    check(_cellKeySheapFinalizeDelete(params.ea_keyed_heap, 19) == CELL_OK);
    check(cellKeySheapQueryFree(params.ea_keyed_heap) == 7936);

    report.magic = SHEAP_INT_MAGIC;
    report.checks = g_checks;
    report.failures = g_failures;
    report.fail_mask = g_fail_mask;
    report.plain_block_ea = plain_blk;
    report.keyed_block_ea = keyed_blk;

    __asm__ __volatile__("" ::: "memory");
    mfc_put(&report, params.ea_report, sizeof(report), DMA_TAG_CTRL, 0, 0);
    dma_wait(DMA_TAG_CTRL);

    sys_spu_thread_exit(g_failures ? 1 : 0);
}
