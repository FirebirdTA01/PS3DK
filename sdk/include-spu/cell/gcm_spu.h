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
 *     init, IO mapping, flips, tiles/zcull, the PPU label/report address
 *     forms (the cellGcmSpu* helpers below take their place),
 *     Flush / Finish / buffer reset, and the default-buffer callback.
 *   - Ordering is the caller's: words are plain LS stores; DMA completion
 *     (tag wait) and GPU submission are separate steps this library does
 *     not perform.
 *
 * Address helpers (inline, below): SPU code that writes or polls labels,
 * reports, notify data or the FIFO control registers by DMA works out their
 * effective addresses without calling the PPU.  The tables they take are
 * PPU values passed in: the eaAddress table of cellGcmGetOffsetTable (DMAed
 * into local storage, CELL_GCM_SPU_EA_TABLE_ENTRIES entries), the label base
 * cellGcmGetLabelAddress(0), the local report base
 * cellGcmGetReportDataAddressLocation(0, CELL_GCM_LOCATION_LOCAL), and the
 * local memory address and size of cellGcmGetConfiguration.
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

/* IO megabytes the eaAddress table covers (the IO address space: 512 MB). */
#define CELL_GCM_SPU_EA_TABLE_ENTRIES 512
#define CELL_GCM_SPU_IO_UNMAPPED 0xFFFFu
/* Fixed places in the IO address space: main-memory reports from 0x0E000000
 * (16-byte records), notify data from 0x0F100000 (64-byte records). */
#define CELL_GCM_SPU_IO_REPORT_MAIN 0x0E000000u
#define CELL_GCM_SPU_IO_NOTIFY      0x0F100000u

/* The RSX offset of an effective address: main memory through the IO->EA
 * table (the first, lowest IO megabyte mapped to it), else local memory.
 * eaTable NULL skips main memory; localSize 0 skips local memory. */
static inline int32_t cellGcmSpuAddressToOffset(const uint16_t *eaTable, const uintptr_t localAddress,
                                                const uintptr_t localSize, const uintptr_t address, uint32_t *offset)
{
	if (__builtin_expect(eaTable != 0, 1)) {
		const uint32_t mb = (uint32_t)address >> 20;
		for (uint32_t io = 0; io < CELL_GCM_SPU_EA_TABLE_ENTRIES; io++)
			if (__builtin_expect(eaTable[io] == mb, 0)) {
				*offset = (io << 20) | ((uint32_t)address & 0xFFFFFu);
				return CELL_OK;
			}
	}
	if (address - localAddress < localSize) {
		*offset = (uint32_t)(address - localAddress);
		return CELL_OK;
	}
	return (int32_t)CELL_GCM_ERROR_FAILURE;
}

/* Effective address of an IO offset through the IO->EA table (0 if unmapped). */
static inline uintptr_t __cellGcmSpuIoToEa(const uint16_t *table, uint32_t io)
{
	const uint16_t mb = table[io >> 20];
	return mb == CELL_GCM_SPU_IO_UNMAPPED ? 0 : ((uintptr_t)mb << 20) | (io & 0xFFFFFu);
}

/* Label index (0-255; 0-63 are the system's) from the base of label 0. */
static inline uintptr_t cellGcmSpuGetLabelAddress(const uint32_t index, const uintptr_t base)
{
	return base + index * 16u;
}

/* Notify data index (0-7). */
static inline uintptr_t cellGcmSpuGetNotifyDataAddress(const uint32_t index, const uint16_t *table)
{
	return __cellGcmSpuIoToEa(table, CELL_GCM_SPU_IO_NOTIFY + index * 64u);
}

/* Report index in local memory (0-2047, from base) or main memory
 * (0-1048575, through the table). */
static inline uintptr_t cellGcmSpuGetReportDataAddressLocation(const uint32_t index, const uint32_t location,
                                                               const uint16_t *table, const uintptr_t base)
{
	if (__builtin_expect(location == CELL_GCM_LOCATION_LOCAL, 1)) return base + index * 16u;
	return __cellGcmSpuIoToEa(table, CELL_GCM_SPU_IO_REPORT_MAIN + index * 16u);
}

/* Four-byte DMA parameters { ls, ea, 4, current word } for a get of ea
 * into the 16-byte quadword at ls: the word sits at ls's slot matching
 * ea's low four bits (DMAs under 16 bytes keep those bits equal). */
static inline vec_uint4 cellGcmSpuGetDmaGetVecUint4Ls(uintptr_t ls, uintptr_t ea)
{
	const uint32_t at = ((uint32_t)ls & ~15u) | ((uint32_t)ea & 15u);
	return (vec_uint4){ at, (uint32_t)ea, 4u, *(volatile uint32_t *)(uintptr_t)at };
}

/* The same for a put: val is splatted across the quadword at ls first. */
static inline vec_uint4 cellGcmSpuGetDmaPutVecUint4Ls(uintptr_t ls, uintptr_t ea, uint32_t val)
{
	*(volatile vec_uint4 *)(ls & ~(uintptr_t)15) = spu_splats(val);
	const uint32_t at = ((uint32_t)ls & ~15u) | ((uint32_t)ea & 15u);
	return (vec_uint4){ at, (uint32_t)ea, 4u, val };
}

#endif /* PS3TC_CELL_GCM_SPU_H */
