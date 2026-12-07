# `libsheap` (SPU) — Shared Heap and Internal Primitives

`libsheap.a` is the SPU static library backing `<cell/sheap.h>`. It implements
the 18 documented public shared-heap and keyed-object functions (`cellSheap*`
and `cellKeySheap*`) plus 13 undocumented low-level internal entry points
declared in `<cell/sheap/sheap_internal.h>` (included automatically by
`<cell/sheap.h>`).

## Scope and Clean-Room Semantics

The 13 internal symbols below are not part of any public specification; their
upstream signatures and calling conventions are undocumented. Rather than
guessing proprietary internal layouts, this toolchain defines and documents
clean-room semantics directly over our own `sdk/libsheap` core and SPU layers:

- The heap header, 2-bit node-state buddy tree, and 256-entry key table keep
  the shared-memory wire layout used by PPU/SPU interoperability.
- Where upstream internal semantics are unknown, the tables below document our
  exact implementation contract.
- Link SPU programs with `-lsheap -lsync -ldma -latomic`.
- Like the rest of `libsheap.a`, the SPU-side helpers are **not reentrant**:
  each call completes its DMA transfers before returning and reuses internal
  128-byte-aligned local-storage buffers.

## 1. Node-State Buddy Tree (`cellNodeStateTree*`)

Implemented in `sdk/libsheap/src/core/tree.c` (portable C; works on SPU local
storage or host memory without DMA or locking). Nodes are numbered from `1` as
an implicit binary tree with 2 bits per node stored in 32-bit words (word
`n >> 4`, shift `30 - 2 * (n & 15)`), with 128-byte leaves.

| Symbol | Signature | Behaviour & Return Codes |
|---|---|---|
| `cellNodeStateTreeSize` | `uint64_t cellNodeStateTreeSize(uint64_t buffer_bytes)` | Returns the 128-byte-aligned byte size required for the node-state tree backing `buffer_bytes`. `buffer_bytes` must be a non-zero multiple of 128 bytes whose maximum node id fits in `uint32_t`; returns `0` otherwise. |
| `cellNodeStateTreeInitialize` | `int cellNodeStateTreeInitialize(uint32_t *tree, uint64_t tree_bytes, uint64_t buffer_bytes)` | Zeroes the tree buffer (`tree_bytes >= cellNodeStateTreeSize(buffer_bytes)`) so all nodes start `FREE`, then fences off virtual leaves past `buffer_bytes`. Returns `CELL_OK` or `CELL_SHEAP_ERROR_INVAL`. |
| `cellNodeStateTreeAllocateFromLeft` | `int cellNodeStateTreeAllocateFromLeft(uint32_t *tree, uint64_t buffer_bytes, uint64_t size, uint64_t *offset_out)` | Allocates the leftmost free power-of-two block of at least `size` bytes (minimum 128 bytes) and stores its byte offset in `*offset_out`. Matches `cellSheapAllocate` row-scan rules (the rightmost candidate of each row is never allocated). Returns `CELL_OK`, `CELL_SHEAP_ERROR_SHORTAGE`, or `CELL_SHEAP_ERROR_INVAL`. |
| `cellNodeStateTreeFree` | `int cellNodeStateTreeFree(uint32_t *tree, uint64_t buffer_bytes, uint64_t offset)` | Frees the block starting at 128-byte-aligned `offset < buffer_bytes` and coalesces free buddies upward. Returns `CELL_OK`, `CELL_SHEAP_ERROR_INVAL` (bad args or already free), or `CELL_SHEAP_ERROR_FAULT` (leaf is `SPLIT`). |
| `cellNodeStateTreeQueryMax` | `uint64_t cellNodeStateTreeQueryMax(const uint32_t *tree, uint64_t buffer_bytes)` | Returns the block size in bytes of the first `FREE` node id in `1..n_nodes` (upper bound on the largest allocatable block, matching `cellSheapQueryMax`), or `0` on invalid arguments or full tree. |
| `cellNodeStateTreeQueryFree` | `uint64_t cellNodeStateTreeQueryFree(const uint32_t *tree, uint64_t buffer_bytes)` | Walks reachable `SPLIT`/`FREE` nodes from the root and returns total free bytes (matching `cellSheapQueryFree`), or `0` on invalid arguments. |

## 2. SPU MFC Fill and Shared-Heap Initialiser

Implemented in `sdk/libsheap/src/spu/lockline.c` and `sdk/libsheap/src/spu/sheap.c`.

| Symbol | Signature | Behaviour & Return Codes |
|---|---|---|
| `mfc_memset` | `void mfc_memset(uint64_t ea, int value, uint64_t size, uint32_t tag)` | Fills `size` bytes of main memory at `ea` with `(uint8_t)value` over DMA `tag` (`0..31`) and waits for completion. Uses naturally aligned 1/2/4/8-byte prologue/epilogue transfers around 16-to-1024-byte body transfers so arbitrary `ea` alignment and byte lengths satisfy MFC alignment rules. Uses a zeroed BSS buffer for `value == 0`. No-op if `ea == 0`, `size == 0`, or `tag > 31`. |
| `_cellSheapMemset` | `int _cellSheapMemset(uint64_t ea, int value, uint64_t size, uint32_t spu_dma_tag)` | Argument-checked wrapper over `mfc_memset`. Validates `ea != 0`, `spu_dma_tag <= 31`, and `ea + size >= ea`, then fills and waits (no DMA issued when `size == 0`). Returns `CELL_OK` or `CELL_SHEAP_ERROR_INVAL`. |
| `_cellSheapInitialize` | `int _cellSheapInitialize(uint64_t ea_sheap, uint64_t size, uint32_t spu_dma_tag, int keyed)` | Shared initialiser behind `cellSheapInitialize` (`keyed == 0`) and `cellKeySheapInitialize` (`keyed != 0`). Validates all arguments and heap geometry before the first DMA (refused calls do not modify memory), zeroes the key table (when `keyed != 0`) and node-state tree, fences the tree, and atomically publishes the 128-byte header line. Returns `CELL_OK`, `CELL_SHEAP_ERROR_INVAL`, or `CELL_SHEAP_ERROR_ALIGN`. |

## 3. Keyed Shared-Heap Key-Table Transitions (`_cellKeySheap*`)

Implemented in `sdk/libsheap/src/spu/keytable.c` over the lock-line state
machine in `sdk/libsheap/src/core/heap.c`. Each 8-byte key-table entry stores
`{ref_count, encoded_ea}` with four states: `EMPTY (0, 0)`, `NEWING (c, 0)`,
`LIVE (c, v)`, and `DELETING (0, v)`. All updates use 128-byte lock-line
reservations (`cellAtomicLockLine64` / `cellAtomicStoreConditional64`) outside
the heap lock.

| Symbol | Signature | Behaviour & Return Codes |
|---|---|---|
| `_cellKeySheapNewObject` | `int _cellKeySheapNewObject(uint64_t ea_ksheap, CellSheapKey key, uint64_t *ea_object)` | Acquires a reference on `key` (`0..255`). Spins while the entry is in `NEWING` or `DELETING`. On `CELL_OK`, `*ea_object == 0` means this caller transitioned `EMPTY -> NEWING` and must allocate/initialise the object and call `_cellKeySheapFinalizeNew`; otherwise `*ea_object` is the published object EA (`LIVE`, refcount incremented). Returns `CELL_OK`, `CELL_SHEAP_ERROR_INVAL`, or `CELL_SHEAP_ERROR_ALIGN`. |
| `_cellKeySheapFinalizeNew` | `int _cellKeySheapFinalizeNew(uint64_t ea_ksheap, CellSheapKey key, uint64_t ea_object)` | Finishes a `NEWING` entry. If `ea_object != 0`, validates that `ea_object` is 128-byte aligned inside the heap buffer, encodes it, and transitions `NEWING -> LIVE`. If `ea_object == 0`, cancels creation and transitions `NEWING -> EMPTY`. Returns `CELL_OK`, `CELL_SHEAP_ERROR_BUSY` (entry not `NEWING`), `CELL_SHEAP_ERROR_INVAL`, or `CELL_SHEAP_ERROR_ALIGN`. |
| `_cellKeySheapDeleteObject` | `int _cellKeySheapDeleteObject(uint64_t ea_ksheap, CellSheapKey key, uint64_t *ea_object)` | Drops one reference on `key`. Spins if `NEWING`; returns `CELL_SHEAP_ERROR_BUSY` if `EMPTY` or already `DELETING`. On `CELL_OK`, `*ea_object == 0` when references remain, or the object EA when the last reference was dropped (`LIVE -> DELETING`, caller frees storage and calls `_cellKeySheapFinalizeDelete`). |
| `_cellKeySheapFinalizeDelete` | `int _cellKeySheapFinalizeDelete(uint64_t ea_ksheap, CellSheapKey key)` | Completes deletion of a `DELETING` entry, transitioning `DELETING -> EMPTY`. Returns `CELL_OK`, `CELL_SHEAP_ERROR_BUSY` (entry not `DELETING`), `CELL_SHEAP_ERROR_INVAL`, or `CELL_SHEAP_ERROR_ALIGN`. |

## Verification

- **Host core + simulated MFC unit tests:** `tests/sdk/sheap-core-host-test.sh`
  (`tests/sdk/sheap-core-host-test.c` and `tests/sdk/sheap-spu-host-test.c`)
  exercises all 13 entry points including edge cases, alignment prologues and
  epilogues, canaries, and lock-line reservation loss retries.
- **SPU archive symbol and C/C++ link test:** `tests/sdk/spu-sheap-link-test.sh`
  checks that `libsheap.a` defines all 31 expected symbols (18 public + 13
  internal) and no unexpected globals outside `__sheap_*`, and links C and
  C++17 callers against `-lsheap -lsync -ldma -latomic`.
- **Console-safe SPU + PPU sample:** `samples/spu/hello-spu-sheap-internals`
  runs all 13 entry points on an SPU thread against local storage and
  PPU-allocated 128-byte-aligned main memory, verifies every result on both SPU
  and PPU, and prints `SHEAP_INT_OK checks=<N>` / `SHEAP_INT_FAIL`.
