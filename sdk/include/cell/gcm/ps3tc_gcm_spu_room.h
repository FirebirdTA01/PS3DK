/*
 * PS3 Custom Toolchain — sdk/include/cell/gcm/ps3tc_gcm_spu_room.h
 *
 * SPU only: the checked reservation rule shared by the native command
 * writers (ps3tc_gcm_reserve) and the legacy emitters
 * (RSX_CONTEXT_CURRENT_BEGIN) when they are built for the SPU.
 *
 * A context has room for n words when current and end are both set,
 * current <= end and end - current >= n.  On a valid context this is the
 * PPU rule (current + n > end refuses), so capacity is the same; it never
 * forms current + n.  An empty context (all NULL, as an invalid
 * cellGcmSetupContextData leaves it) has no room for any n, including 0,
 * and is never compared or subtracted.  The comparison and subtraction
 * assume current and end point into the same live local-store buffer.
 *
 * When the room is short the callback decides: NULL refuses, a non-zero
 * return refuses, and a zero return is accepted only if the context (which
 * the callback may have moved to a new buffer) now has the room.
 */
#ifndef PS3TC_GCM_SPU_ROOM_H
#define PS3TC_GCM_SPU_ROOM_H

#ifdef __SPU__

#include <stdint.h>

static inline int ps3tc_gcm_spu_room_ok(const uint32_t *current, const uint32_t *end, uint32_t n)
{
    if (current == 0 || end == 0)
        return 0;
    if (current > end)
        return 0;
    return (uint32_t)(end - current) >= n;
}

/* 1 when n words may be written at ctx->current (calling the callback if
 * the room is short), 0 when the writer must refuse.  ctx is a
 * CellGcmContextData / gcmContextData (same layout); a macro so both
 * spellings work without a cast. */
#define PS3TC_GCM_SPU_MAKE_ROOM(ctx, n)                                            \
    (ps3tc_gcm_spu_room_ok((ctx)->current, (ctx)->end, (uint32_t)(n))              \
     || ((ctx)->callback != 0                                                      \
         && (ctx)->callback((ctx), (uint32_t)(n)) == 0                             \
         && ps3tc_gcm_spu_room_ok((ctx)->current, (ctx)->end, (uint32_t)(n))))

#endif /* __SPU__ */

#endif /* PS3TC_GCM_SPU_ROOM_H */
