/*
 * hello-ppu-gcm-getters — prints the values returned by the read-only
 * cellGcm system getters declared in <cell/gcm.h>.
 *
 * Calls only the nine read-only getters (none of the Set*, Reserve/Unreserve,
 * Invalidate, SortRemap or Dump functions):
 *   - cellGcmGetCurrentDisplayBufferId
 *   - cellGcmGetCurrentField
 *   - cellGcmGetDefaultCommandWordSize
 *   - cellGcmGetDefaultSegmentWordSize
 *   - cellGcmGetDisplayBufferByFlipIndex
 *   - cellGcmGetDisplayInfo
 *   - cellGcmGetReport
 *   - cellGcmGetTimeStampLocation
 *   - cellGcmGetVBlankCount
 */

#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "../../common/gcm_host_buffer.h"

#include <sys/process.h>
#include <cell/gcm.h>
#include <rsx/rsx.h>

SYS_PROCESS_PARAM(1001, 0x100000);

#define CB_SIZE   0x100000u
#define HOST_SIZE (16u * 1024u * 1024u)
#define FB_WIDTH  1280u
#define FB_HEIGHT 720u
#define FB_PITCH  (FB_WIDTH * 4u)

int main(void)
{
    sys_addr_t host_addr = 0;
    int32_t rc = gcm_host_buffer_alloc(HOST_SIZE, &host_addr);
    if (rc != CELL_OK) {
        printf("GCM_GETTERS_FAIL gcm_host_buffer_alloc rc=0x%08" PRIx32 "\n", (uint32_t)rc);
        fflush(stdout);
        return 1;
    }

    rc = cellGcmInit(CB_SIZE, HOST_SIZE, (void *)(uintptr_t)host_addr);
    if (rc != CELL_OK) {
        printf("GCM_GETTERS_FAIL cellGcmInit rc=0x%08" PRIx32 "\n", (uint32_t)rc);
        fflush(stdout);
        return 1;
    }

    /* Register display buffer 0 so cellGcmGetDisplayInfo() and
     * cellGcmGetCurrentDisplayBufferId() have a live buffer to report. */
    void *fb = rsxMemalign(64, FB_PITCH * FB_HEIGHT);
    uint32_t fb_offset = 0;
    if (!fb || cellGcmAddressToOffset(fb, &fb_offset) != CELL_OK ||
        cellGcmSetDisplayBuffer(0, fb_offset, FB_PITCH, FB_WIDTH, FB_HEIGHT) != CELL_OK) {
        printf("GCM_GETTERS_FAIL display buffer setup\n");
        fflush(stdout);
        return 1;
    }

    uint8_t cur_id = 0xffu;
    int32_t cur_id_rc = cellGcmGetCurrentDisplayBufferId(&cur_id);
    uint32_t cur_field = cellGcmGetCurrentField();
    uint32_t cmd_words = cellGcmGetDefaultCommandWordSize();
    uint32_t seg_words = cellGcmGetDefaultSegmentWordSize();
    int32_t flip_buf0 = cellGcmGetDisplayBufferByFlipIndex(0u);
    const CellGcmDisplayInfo *dinfo = cellGcmGetDisplayInfo();
    uint32_t report_val = cellGcmGetReport(CELL_GCM_ZPASS_PIXEL_CNT, 0u);
    uint64_t ts_local = cellGcmGetTimeStampLocation(0u, CELL_GCM_LOCATION_LOCAL);
    uint64_t vblank = cellGcmGetVBlankCount();

    printf("cellGcmGetCurrentDisplayBufferId: rc=%" PRId32 " id=%u\n", cur_id_rc, (unsigned)cur_id);
    printf("cellGcmGetCurrentField: %" PRIu32 "\n", cur_field);
    printf("cellGcmGetDefaultCommandWordSize: %" PRIu32 "\n", cmd_words);
    printf("cellGcmGetDefaultSegmentWordSize: %" PRIu32 "\n", seg_words);
    printf("cellGcmGetDisplayBufferByFlipIndex(0): %" PRId32 "\n", flip_buf0);
    if (dinfo != NULL) {
        printf("cellGcmGetDisplayInfo: ptr=%p buf0=(offset=0x%08" PRIx32 " pitch=%" PRIu32 " %" PRIu32 "x%" PRIu32 ")\n",
               (const void *)dinfo, dinfo[0].offset, dinfo[0].pitch, dinfo[0].width, dinfo[0].height);
    } else {
        printf("cellGcmGetDisplayInfo: ptr=NULL\n");
    }
    printf("cellGcmGetReport(ZPASS_PIXEL_CNT, 0): %" PRIu32 "\n", report_val);
    printf("cellGcmGetTimeStampLocation(0, LOCAL): %" PRIu64 "\n", ts_local);
    printf("cellGcmGetVBlankCount: %" PRIu64 "\n", vblank);
    printf("GCM_GETTERS_OK\n");
    fflush(stdout);
    return 0;
}
