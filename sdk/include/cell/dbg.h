/*
 * cell/dbg.h - PPU thread stack back traces (libdbg.a).
 *
 *   cellDbgPpuThreadCountStackFrames(count)
 *       writes the number of return addresses on the calling thread's stack
 *       chain, starting with the caller's own return address.
 *   cellDbgPpuThreadGetStackBackTrace(skip, number, backtrace, option)
 *       writes those return addresses, innermost first: the first `skip` are
 *       left out, then up to `number` are written.  `option` must be NULL.
 *
 * The walk follows each frame's back chain and reads the return address
 * saved in the frame it reaches.  ILP32 entries are the low 32 bits of the
 * saved value; LP64 (-mlp64) entries are the full 64 bits.  The walk stops at
 * a zero back chain, or after 1024 frames in total (skipped frames included).
 *
 * Preconditions (not checked): every frame the walk reaches must be readable
 * memory (the live stack); `count` must point to one writable uint32_t;
 * `backtrace` must have room for `number` entries, and for one entry when
 * skip and number are both 0 (that call writes one entry).
 *
 * Errors: CELL_DBG_ENULL for a NULL `count` or `backtrace` (checked first),
 * CELL_DBG_EINVAL for a non-NULL `option` or when skip + number reaches
 * 0xFFFFFFFF, CELL_DBG_EABORT when the stack chain is too short to walk
 * (count is then set to 0) or, for the count, when the walk reaches its
 * 1024-frame bound with the chain still going (count set to 0xFFFFFFFF).
 * Argument errors write nothing.  See docs/libdbg.md.
 */
#ifndef __PS3DK_CELL_DBG_H__
#define __PS3DK_CELL_DBG_H__

#include <stdint.h>
#include <stddef.h>
#include <sys/types.h>
#include <cell/error.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CELL_DBG_MAKE_ERROR(status) CELL_ERROR_MAKE_ERROR(CELL_ERROR_FACILITY_DEBUG, status)

#define CELL_DBG_EINVAL CELL_DBG_MAKE_ERROR(0x0002)
#define CELL_DBG_EABORT CELL_DBG_MAKE_ERROR(0x000c)
#define CELL_DBG_ENULL  CELL_DBG_MAKE_ERROR(0x000e)

int cellDbgPpuThreadCountStackFrames(uint32_t *count);
int cellDbgPpuThreadGetStackBackTrace(uint32_t skip, uint32_t number, uintptr_t *backtrace, uint64_t *option);

#ifdef __cplusplus
}
#endif

#endif /* __PS3DK_CELL_DBG_H__ */
