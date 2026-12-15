/* Declaration-pin and link test for the eighteen cellGcm system functions
 * declared in <cell/gcm.h> and backed by libgcm_sys.a.
 *
 * Built and linked in C11 and C++17, ILP32 and LP64, by
 * tests/sdk/gcm-getters-test.sh.  Fails to compile against v0.38.0 headers
 * where these declarations were absent. */

#include <stdint.h>
#include <cell/gcm.h>

/* Pin every declaration's exact return type and parameter list. */
static int32_t (*const p_DumpGraphicsError)(void) = &cellGcmDumpGraphicsError;
static int32_t (*const p_GetCurrentDisplayBufferId)(uint8_t *) = &cellGcmGetCurrentDisplayBufferId;
static uint32_t (*const p_GetCurrentField)(void) = &cellGcmGetCurrentField;
static uint32_t (*const p_GetDefaultCommandWordSize)(void) = &cellGcmGetDefaultCommandWordSize;
static uint32_t (*const p_GetDefaultSegmentWordSize)(void) = &cellGcmGetDefaultSegmentWordSize;
static int32_t (*const p_GetDisplayBufferByFlipIndex)(const uint32_t) = &cellGcmGetDisplayBufferByFlipIndex;
static const CellGcmDisplayInfo *(*const p_GetDisplayInfo)(void) = &cellGcmGetDisplayInfo;
static uint32_t (*const p_GetReport)(const uint32_t, const uint32_t) = &cellGcmGetReport;
static uint64_t (*const p_GetTimeStampLocation)(const uint32_t, const uint32_t) = &cellGcmGetTimeStampLocation;
static uint64_t (*const p_GetVBlankCount)(void) = &cellGcmGetVBlankCount;
static int32_t (*const p_ReserveIoMapSize)(const uint32_t) = &cellGcmReserveIoMapSize;
static int32_t (*const p_UnreserveIoMapSize)(const uint32_t) = &cellGcmUnreserveIoMapSize;
static int32_t (*const p_SetDefaultCommandBufferAndSegmentWordSize)(const uint32_t, const uint32_t) =
    &cellGcmSetDefaultCommandBufferAndSegmentWordSize;
static int32_t (*const p_SetDefaultFifoSize)(const uint32_t, const uint32_t) = &cellGcmSetDefaultFifoSize;
static void (*const p_SetInvalidateTile)(const uint8_t) = &cellGcmSetInvalidateTile;
static void (*const p_SetSecondVFrequency)(const uint32_t) = &cellGcmSetSecondVFrequency;
static void (*const p_SetVBlankFrequency)(const uint32_t) = &cellGcmSetVBlankFrequency;
static int32_t (*const p_SortRemapEaIoAddress)(void) = &cellGcmSortRemapEaIoAddress;

#ifdef __cplusplus
/* Pin C++ cell::Gcm namespace visibility as well. */
static int32_t (*const ns_DumpGraphicsError)(void) = &cell::Gcm::cellGcmDumpGraphicsError;
static int32_t (*const ns_GetCurrentDisplayBufferId)(uint8_t *) = &cell::Gcm::cellGcmGetCurrentDisplayBufferId;
static uint32_t (*const ns_GetCurrentField)(void) = &cell::Gcm::cellGcmGetCurrentField;
static uint32_t (*const ns_GetDefaultCommandWordSize)(void) = &cell::Gcm::cellGcmGetDefaultCommandWordSize;
static uint32_t (*const ns_GetDefaultSegmentWordSize)(void) = &cell::Gcm::cellGcmGetDefaultSegmentWordSize;
static int32_t (*const ns_GetDisplayBufferByFlipIndex)(const uint32_t) = &cell::Gcm::cellGcmGetDisplayBufferByFlipIndex;
static const CellGcmDisplayInfo *(*const ns_GetDisplayInfo)(void) = &cell::Gcm::cellGcmGetDisplayInfo;
static uint32_t (*const ns_GetReport)(const uint32_t, const uint32_t) = &cell::Gcm::cellGcmGetReport;
static uint64_t (*const ns_GetTimeStampLocation)(const uint32_t, const uint32_t) = &cell::Gcm::cellGcmGetTimeStampLocation;
static uint64_t (*const ns_GetVBlankCount)(void) = &cell::Gcm::cellGcmGetVBlankCount;
static int32_t (*const ns_ReserveIoMapSize)(const uint32_t) = &cell::Gcm::cellGcmReserveIoMapSize;
static int32_t (*const ns_UnreserveIoMapSize)(const uint32_t) = &cell::Gcm::cellGcmUnreserveIoMapSize;
static int32_t (*const ns_SetDefaultCommandBufferAndSegmentWordSize)(const uint32_t, const uint32_t) =
    &cell::Gcm::cellGcmSetDefaultCommandBufferAndSegmentWordSize;
static int32_t (*const ns_SetDefaultFifoSize)(const uint32_t, const uint32_t) = &cell::Gcm::cellGcmSetDefaultFifoSize;
static void (*const ns_SetInvalidateTile)(const uint8_t) = &cell::Gcm::cellGcmSetInvalidateTile;
static void (*const ns_SetSecondVFrequency)(const uint32_t) = &cell::Gcm::cellGcmSetSecondVFrequency;
static void (*const ns_SetVBlankFrequency)(const uint32_t) = &cell::Gcm::cellGcmSetVBlankFrequency;
static int32_t (*const ns_SortRemapEaIoAddress)(void) = &cell::Gcm::cellGcmSortRemapEaIoAddress;
#endif

static volatile uint64_t sink;

int main(void)
{
    uint8_t id = 0;
    uint64_t acc = 0;

    acc += (uint64_t)(uintptr_t)p_DumpGraphicsError;
    acc += (uint64_t)(uintptr_t)p_GetCurrentDisplayBufferId;
    acc += (uint64_t)(uintptr_t)p_GetCurrentField;
    acc += (uint64_t)(uintptr_t)p_GetDefaultCommandWordSize;
    acc += (uint64_t)(uintptr_t)p_GetDefaultSegmentWordSize;
    acc += (uint64_t)(uintptr_t)p_GetDisplayBufferByFlipIndex;
    acc += (uint64_t)(uintptr_t)p_GetDisplayInfo;
    acc += (uint64_t)(uintptr_t)p_GetReport;
    acc += (uint64_t)(uintptr_t)p_GetTimeStampLocation;
    acc += (uint64_t)(uintptr_t)p_GetVBlankCount;
    acc += (uint64_t)(uintptr_t)p_ReserveIoMapSize;
    acc += (uint64_t)(uintptr_t)p_UnreserveIoMapSize;
    acc += (uint64_t)(uintptr_t)p_SetDefaultCommandBufferAndSegmentWordSize;
    acc += (uint64_t)(uintptr_t)p_SetDefaultFifoSize;
    acc += (uint64_t)(uintptr_t)p_SetInvalidateTile;
    acc += (uint64_t)(uintptr_t)p_SetSecondVFrequency;
    acc += (uint64_t)(uintptr_t)p_SetVBlankFrequency;
    acc += (uint64_t)(uintptr_t)p_SortRemapEaIoAddress;

#ifdef __cplusplus
    acc += (uint64_t)(uintptr_t)ns_DumpGraphicsError;
    acc += (uint64_t)(uintptr_t)ns_GetCurrentDisplayBufferId;
    acc += (uint64_t)(uintptr_t)ns_GetCurrentField;
    acc += (uint64_t)(uintptr_t)ns_GetDefaultCommandWordSize;
    acc += (uint64_t)(uintptr_t)ns_GetDefaultSegmentWordSize;
    acc += (uint64_t)(uintptr_t)ns_GetDisplayBufferByFlipIndex;
    acc += (uint64_t)(uintptr_t)ns_GetDisplayInfo;
    acc += (uint64_t)(uintptr_t)ns_GetReport;
    acc += (uint64_t)(uintptr_t)ns_GetTimeStampLocation;
    acc += (uint64_t)(uintptr_t)ns_GetVBlankCount;
    acc += (uint64_t)(uintptr_t)ns_ReserveIoMapSize;
    acc += (uint64_t)(uintptr_t)ns_UnreserveIoMapSize;
    acc += (uint64_t)(uintptr_t)ns_SetDefaultCommandBufferAndSegmentWordSize;
    acc += (uint64_t)(uintptr_t)ns_SetDefaultFifoSize;
    acc += (uint64_t)(uintptr_t)ns_SetInvalidateTile;
    acc += (uint64_t)(uintptr_t)ns_SetSecondVFrequency;
    acc += (uint64_t)(uintptr_t)ns_SetVBlankFrequency;
    acc += (uint64_t)(uintptr_t)ns_SortRemapEaIoAddress;
#endif

    /* Direct calls force the linker to resolve every symbol in libgcm_sys.a. */
    acc += (uint64_t)(uint32_t)cellGcmDumpGraphicsError();
    acc += (uint64_t)(uint32_t)cellGcmGetCurrentDisplayBufferId(&id);
    acc += (uint64_t)id;
    acc += (uint64_t)cellGcmGetCurrentField();
    acc += (uint64_t)cellGcmGetDefaultCommandWordSize();
    acc += (uint64_t)cellGcmGetDefaultSegmentWordSize();
    acc += (uint64_t)(uint32_t)cellGcmGetDisplayBufferByFlipIndex(0u);
    acc += (uint64_t)(uintptr_t)cellGcmGetDisplayInfo();
    acc += (uint64_t)cellGcmGetReport(CELL_GCM_ZPASS_PIXEL_CNT, 0u);
    acc += cellGcmGetTimeStampLocation(0u, CELL_GCM_LOCATION_LOCAL);
    acc += cellGcmGetVBlankCount();
    acc += (uint64_t)(uint32_t)cellGcmReserveIoMapSize(0x100000u);
    acc += (uint64_t)(uint32_t)cellGcmUnreserveIoMapSize(0x100000u);
    acc += (uint64_t)(uint32_t)cellGcmSetDefaultCommandBufferAndSegmentWordSize(0x4000u, 0x1000u);
    acc += (uint64_t)(uint32_t)cellGcmSetDefaultFifoSize(0x4000u, 0x1000u);
    cellGcmSetInvalidateTile(0u);
    cellGcmSetSecondVFrequency(CELL_GCM_DISPLAY_FREQUENCY_59_94HZ);
    cellGcmSetVBlankFrequency(CELL_GCM_DISPLAY_FREQUENCY_59_94HZ);
    acc += (uint64_t)(uint32_t)cellGcmSortRemapEaIoAddress();

    sink = acc;
    return (int)(sink & 1u);
}
