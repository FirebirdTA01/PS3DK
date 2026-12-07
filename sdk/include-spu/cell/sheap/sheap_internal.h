/* cell/sheap/sheap_internal.h -- low-level SPU shared-heap internals (libsheap.a).
 *
 * These 13 entry points expose the lower-level primitives of our libsheap
 * implementation:
 *
 *   - cellNodeStateTree*: portable binary buddy-tree allocator operating on a
 *     caller-supplied 32-bit word array (2 bits per node, 128-byte leaves).
 *   - mfc_memset / _cellSheapMemset: SPU MFC main-memory byte fill.
 *   - _cellSheapInitialize: shared initialiser for plain and keyed heaps.
 *   - _cellKeySheap{NewObject,FinalizeNew,DeleteObject,FinalizeDelete}:
 *     atomic lock-line transitions on a keyed heap's 256-entry key table.
 *
 * Note on semantics: these symbols are undocumented internal entry points in
 * libsheap.a with no public specification.  The signatures and behaviour
 * documented here are our own clean-room design over sdk/libsheap's portable
 * core and SPU layer (see docs/sdk/libsheap.md).
 */
#ifndef __PS3DK_CELL_SHEAP_INTERNAL_H_SPU__
#define __PS3DK_CELL_SHEAP_INTERNAL_H_SPU__

#include <stdint.h>
#include <cell/sheap/error.h>
#include <cell/sheap/sheap_types.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- node-state buddy tree (local storage or host memory) -------------- */

/* Minimum 128-byte-aligned tree buffer size in bytes needed to track a heap
 * buffer of `buffer_bytes` (must be a positive multiple of 128 bytes whose
 * largest node id fits in uint32_t).  Returns 0 on invalid `buffer_bytes`. */
uint64_t cellNodeStateTreeSize(uint64_t buffer_bytes);

/* Zero-initialise `tree` (at least cellNodeStateTreeSize(buffer_bytes) bytes)
 * and fence off any virtual leaves past `buffer_bytes`.
 * Returns CELL_OK or CELL_SHEAP_ERROR_INVAL. */
int cellNodeStateTreeInitialize(uint32_t *tree, uint64_t tree_bytes,
                                uint64_t buffer_bytes);

/* Allocate the leftmost free power-of-two block >= `size` bytes (minimum
 * 128 bytes) and store its byte offset in `*offset_out`.
 * Returns CELL_OK, CELL_SHEAP_ERROR_SHORTAGE, or CELL_SHEAP_ERROR_INVAL. */
int cellNodeStateTreeAllocateFromLeft(uint32_t *tree, uint64_t buffer_bytes,
                                      uint64_t size, uint64_t *offset_out);

/* Free the block starting at `offset` (128-byte aligned, < `buffer_bytes`)
 * and coalesce free buddies upward.
 * Returns CELL_OK, CELL_SHEAP_ERROR_INVAL, or CELL_SHEAP_ERROR_FAULT. */
int cellNodeStateTreeFree(uint32_t *tree, uint64_t buffer_bytes,
                          uint64_t offset);

/* Return the block size in bytes of the first FREE node in 1..n_nodes
 * (an upper bound on the largest allocatable block, matching cellSheapQueryMax),
 * or 0 if no node is free or arguments are invalid. */
uint64_t cellNodeStateTreeQueryMax(const uint32_t *tree, uint64_t buffer_bytes);

/* Return total free bytes reachable from the root (matching cellSheapQueryFree),
 * or 0 on invalid arguments. */
uint64_t cellNodeStateTreeQueryFree(const uint32_t *tree,
                                    uint64_t buffer_bytes);

/* ---- SPU MFC fill and shared-heap initialiser -------------------------- */

/* Fill `size` bytes of main memory at `ea` with `(uint8_t)value` using DMA
 * tag `tag` (0..31) and wait for completion.  Arbitrary alignment and length
 * are handled via naturally aligned MFC prologue/body/epilogue transfers.
 * No-op if `ea == 0`, `size == 0`, or `tag > 31`. */
void mfc_memset(uint64_t ea, int value, uint64_t size, uint32_t tag);

/* Checked wrapper over mfc_memset: fills `size` bytes at `ea` with
 * `(uint8_t)value` on `spu_dma_tag` and waits for completion.
 * Returns CELL_OK or CELL_SHEAP_ERROR_INVAL (null ea, wraparound, tag > 31). */
int _cellSheapMemset(uint64_t ea, int value, uint64_t size,
                     uint32_t spu_dma_tag);

/* Initialise a plain (`keyed == 0`) or keyed (`keyed != 0`) shared heap at
 * 128-byte aligned `ea_sheap` of `size` bytes using `spu_dma_tag`.
 * Returns CELL_OK, CELL_SHEAP_ERROR_INVAL, or CELL_SHEAP_ERROR_ALIGN. */
int _cellSheapInitialize(uint64_t ea_sheap, uint64_t size,
                         uint32_t spu_dma_tag, int keyed);

/* ---- keyed shared-heap key-table transitions --------------------------- */

/* Acquire a reference on `key` in the keyed heap at `ea_ksheap`.
 * On CELL_OK: `*ea_object` is 0 if this caller is the creator (entry is now
 * in the NEWING state and must be finished with _cellKeySheapFinalizeNew), or
 * the published object EA if an existing object was attached.
 * Returns CELL_OK, CELL_SHEAP_ERROR_INVAL, or CELL_SHEAP_ERROR_ALIGN. */
int _cellKeySheapNewObject(uint64_t ea_ksheap, CellSheapKey key,
                           uint64_t *ea_object);

/* Complete a creator transaction started by _cellKeySheapNewObject.
 * If `ea_object != 0`, publishes `ea_object` (must lie inside the heap buffer
 * on a 128-byte boundary) and transitions NEWING -> LIVE.
 * If `ea_object == 0`, cancels creation and transitions NEWING -> EMPTY.
 * Returns CELL_OK, CELL_SHEAP_ERROR_BUSY, CELL_SHEAP_ERROR_INVAL, or
 * CELL_SHEAP_ERROR_ALIGN. */
int _cellKeySheapFinalizeNew(uint64_t ea_ksheap, CellSheapKey key,
                             uint64_t ea_object);

/* Release a reference on `key` in the keyed heap at `ea_ksheap`.
 * On CELL_OK: `*ea_object` is 0 if references remain, or the object's EA if
 * this was the last reference (entry is now DELETING; caller should free the
 * block and call _cellKeySheapFinalizeDelete).
 * Returns CELL_OK, CELL_SHEAP_ERROR_BUSY, CELL_SHEAP_ERROR_INVAL, or
 * CELL_SHEAP_ERROR_ALIGN. */
int _cellKeySheapDeleteObject(uint64_t ea_ksheap, CellSheapKey key,
                              uint64_t *ea_object);

/* Complete deletion of `key` after the last reference was dropped and its
 * storage freed, transitioning DELETING -> EMPTY.
 * Returns CELL_OK, CELL_SHEAP_ERROR_BUSY, CELL_SHEAP_ERROR_INVAL, or
 * CELL_SHEAP_ERROR_ALIGN. */
int _cellKeySheapFinalizeDelete(uint64_t ea_ksheap, CellSheapKey key);

#ifdef __cplusplus
}
#endif

#endif /* __PS3DK_CELL_SHEAP_INTERNAL_H_SPU__ */
