/*
 * PS3 Custom Toolchain — sdk/include-spu/cell/gcm_spu.h
 *
 * GCM command generation on the SPU (link libgcm_spu.a).  An SPU builds
 * RSX command words into a local-store buffer with the same cellGcmSet*
 * writers (and the C++ cell::Gcm forms) a PPU uses, then puts the buffer
 * to main memory itself; the PPU (or the list's own jump/call) submits it.
 *
 *   static uint32_t list[1024] __attribute__((aligned(16)));
 *   CellGcmContextData ctx;
 *   cellGcmSetupContextData(&ctx, list, sizeof(list), NULL);
 *   cellGcmSetClearColor(&ctx, 0xff2040c0);
 *   cellGcmSetReturnCommand(&ctx);
 *   ... mfc_put the (ctx.current - ctx.begin) words, wait for the tag ...
 *
 * On the SPU:
 *   - cellGcmSetupContextData has its own contract (sdk/libgcm_spu/src/
 *     gcm_spu_setup.c): LS buffer, size in bytes, NULL or invalid buffer
 *     -> an empty context; setup writes no words.
 *   - Checked writers refuse (write nothing) when the room is short and the
 *     callback is NULL, returns non-zero, or returns 0 without making room.
 *     The Unsafe / UnsafeInline forms do not check: the caller guarantees
 *     the room.
 *   - Not available (compile errors here): the current-context forms,
 *     init, IO mapping, flips, tiles/zcull, label and report addresses,
 *     Flush / Finish / buffer reset, and the default-buffer callback.
 *   - Ordering is the caller's: words are plain LS stores; DMA completion
 *     (tag wait) and GPU submission are separate steps this library does
 *     not perform.
 *
 * libgcm_spu_cmd.a (<cell/gcm/gcm_spu_cmd.h>, the cellGcmSpu* writer with
 * overflow counting) is a separate, independent library.
 */
#ifndef PS3TC_CELL_GCM_SPU_H
#define PS3TC_CELL_GCM_SPU_H

#ifndef __SPU__
#error "<cell/gcm_spu.h> is for SPU code; PPU code includes <cell/gcm.h>"
#endif

#ifndef CELL_GCM_MEMCPY
#define CELL_GCM_MEMCPY __builtin_memcpy
#endif

#include <stdint.h>
#include <stdbool.h>
#include <spu_intrinsics.h>
#include <cell/gcm.h>

#endif /* PS3TC_CELL_GCM_SPU_H */
