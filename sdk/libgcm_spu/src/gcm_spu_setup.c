/*
 * PS3 Custom Toolchain — sdk/libgcm_spu/src/gcm_spu_setup.c
 *
 * cellGcmSetupContextData for the SPU (libgcm_spu.a).  Its own contract,
 * not the PPU one (no callback descriptor conversion, no measuring
 * context over a NULL buffer):
 *
 *   addr  an LS address, 4-byte aligned (16 is better for writers whose
 *         output depends on pointer alignment).
 *   size  in bytes, rounded down to a multiple of 4; at least 8 after
 *         rounding, and [addr, addr + size) inside the 256 KiB LS.
 *
 * A valid buffer gives begin = current = addr and end = addr + size - 4
 * (the end convention of the PPU contexts: the shared reservation rule
 * refuses when current + n would pass end).  Anything else gives an empty
 * context, begin = current = end = NULL, on which every checked writer
 * goes to the callback and, unless the callback installs a valid buffer,
 * refuses (cell/gcm/ps3tc_gcm_spu_room.h).  The callback is stored as
 * given (a native SPU function, or NULL).  Setup writes no command words.
 */
#include <stdint.h>
#include <cell/gcm_spu.h>

#define PS3TC_SPU_LS_SIZE 0x40000u

void cellGcmSetupContextData(CellGcmContextData *context, const uint32_t *addr,
                             const uint32_t size, CellGcmContextCallback callback)
{
    const uintptr_t a = (uintptr_t)addr;
    const uint32_t aligned = size & ~3u;

    context->callback = callback;

    /* Order matters: a is checked below the LS size before it is
     * subtracted from it, so the last bound cannot underflow. */
    if (addr == 0 || a >= PS3TC_SPU_LS_SIZE || (a & 3u) != 0u ||
        aligned < 8u || aligned > PS3TC_SPU_LS_SIZE - (uint32_t)a)
    {
        context->begin = 0;
        context->current = 0;
        context->end = 0;
        return;
    }

    context->begin = (uint32_t *)addr;
    context->current = (uint32_t *)addr;
    context->end = (uint32_t *)addr + (aligned / 4u - 1u);
}
