# libhash (cellMd5 / cellSha* — message digests) — MD5 and SHA-1/224/256/384/512

| Property | Value |
|---|---|
| Header | PPU: `<cell/hash/lib{md5,sha1,sha224,sha256,sha384,sha512}.h>`; SPURS: `<cell/hash/lib{md5,sha1,sha224,sha256,sha384,sha512}SPURS.h>`; shared codes in `<cell/hash/libhash.h>` |
| Link name | PPU: `-lmd5 -lsha1 -lsha224 -lsha256 -lsha384 -lsha512`; SPURS: `-lmd5SPURS -lsha1SPURS -lsha224SPURS -lsha256SPURS -lsha384SPURS -lsha512SPURS` (plus `-lspurs_stub`) |
| Availability | PPU static libraries (with embedded SPU Task2 ELFs in `lib*SPURS.a`), not a SPRX — no `cellSysmoduleLoad` needed. Both ABIs (ILP32 and LP64). |

The six `cell/hash` libraries are self-contained PPU implementations:
MD5 (RFC 1321) and the SHA family as FIPS 180-4 (SHA-1, SHA-224, SHA-256,
SHA-384, SHA-512). Each header declares four entry points with the same
shape (one one-shot digest plus the `BlockInit`/`BlockUpdate`/`BlockResult`
trio), and all of them share the code set in `<cell/hash/libhash.h>`.

## Surface

For each algorithm `<A>` (Md5, Sha1, Sha224, Sha256, Sha384, Sha512) the
header declares:

| Function | Signature |
|---|---|
| `cell<A>Digest` | `int(const void *plain, unsigned int len, unsigned char *digest)` |
| `cell<A>BlockInit` | `int(Cell<A>WorkArea *workarea)` |
| `cell<A>BlockUpdate` | `int(Cell<A>WorkArea *workarea, const void *plain, unsigned int len)` |
| `cell<A>BlockResult` | `int(Cell<A>WorkArea *workarea, unsigned char *digest)` |

`cell<A>Digest` hashes one buffer in a single call and writes the digest
into `digest`, which must hold `CELL_<A>_DIGEST_SIZE` bytes.

The `Block*` trio is for data that arrives in pieces: `BlockInit` starts a
work area, `BlockUpdate` may be called any number of times against that
same work area, and `BlockResult` finalises it and writes the digest. Each
algorithm's context is a caller-allocated `Cell<A>WorkArea` (MD5, SHA-1,
SHA-224, SHA-256, SHA-384, SHA-512 respectively); treat its members as
private.

### Digest sizes

| Algorithm | Digest bytes | Block bytes |
|---|---|---|
| MD5 | `CELL_MD5_DIGEST_SIZE` 16 | 64 |
| SHA-1 | `CELL_SHA1_DIGEST_SIZE` 20 | 64 |
| SHA-224 | `CELL_SHA224_DIGEST_SIZE` 28 | 64 |
| SHA-256 | `CELL_SHA256_DIGEST_SIZE` 32 | 64 |
| SHA-384 | `CELL_SHA384_DIGEST_SIZE` 48 | 128 |
| SHA-512 | `CELL_SHA512_DIGEST_SIZE` 64 | 128 |

## Error codes

The shared `<cell/hash/libhash.h>` declares the codes every one of the six
returns. Each call returns `CELL_OK` or one of:

| Error | Value |
|---|---|
| `CELL_ERROR_HASH_NULL_POINTER` | 0x80f00001 |
| `CELL_ERROR_HASH_QUEUE_CREATE_FAILED` | 0x80f00002 |
| `CELL_ERROR_HASH_FLAG_CREATE_FAILED` | 0x80f00003 |
| `CELL_ERROR_HASH_INVALID_ALIGN` | 0x80f00004 |
| `CELL_ERROR_HASH_INVALID_NOMEM` | 0x80f00005 |
| `CELL_ERROR_HASH_TASK_CREATE_FAILED` | 0x80f00006 |
| `CELL_ERROR_HASH_INVALID_STATE` | 0x80f00007 |
| `CELL_ERROR_HASH_INVALID_BUFFER_SIZE` | 0x80f00008 |
| `CELL_ERROR_HASH_INVALID_STREAM_ID` | 0x80f00009 |

A NULL pointer argument yields `CELL_ERROR_HASH_NULL_POINTER`. Feeding data
to a work area after `BlockResult` has run yields
`CELL_ERROR_HASH_INVALID_STATE`.

## Notable ABI quirks

- **Work-area layout is fixed.** The `Cell<A>WorkArea` structs use no
  pointers and no `size_t`, and the headers note this makes the layout the
  same in ILP32 and LP64, so a work area built against one data model is a
  valid one against the other.
- **No global state.** The functions keep no state across work areas, so
  separate `Cell<A>WorkArea`s may be driven from separate threads.
- **`BlockResult` is idempotent per start.** After `BlockResult` the work
  area accepts no more `BlockUpdate` data until `BlockInit` starts it
  again, but `BlockResult` itself may be repeated and writes the same
  digest.
- **One archive per algorithm.** Every algorithm links as its own archive
  (`-lmd5`, `-lsha1`, `-lsha224`, `-lsha256`, `-lsha384`, `-lsha512`).
  SHA-224 and SHA-384 each compile their own copy of the SHA-256 / SHA-512
  compression core, so no archive links against another.

## SPURS task surface (all six algorithms)

`<cell/hash/lib{md5,sha1,sha224,sha256,sha384,sha512}SPURS.h>`
(`-l{md5,sha1,sha224,sha256,sha384,sha512}SPURS`) offload digest computation
to SPURS `Taskset2` tasks built from the same compression cores.  For `<A>` in
`{Md5, Sha1, Sha224, Sha256, Sha384, Sha512}`, each header declares ten entry
points (four single-task, six concurrent multi-stream):

| Function | Signature |
|---|---|
| `cell<A>SpuCreateTask2` | `int(Cell<A>SpuInstance *inst, CellSpursTaskset2 *taskset, CellSpursQueue *queue, CellSpursEventFlag *event, int queue_depth, int spu_dma_buffer_size)` |
| `cell<A>SpuProcessData` | `int(Cell<A>SpuInstance *inst, uint64_t data, unsigned int size, uint16_t flag, int wait)` |
| `cell<A>SpuCheckStatus` | `int(Cell<A>SpuInstance *inst, uint16_t flag, int wait)` |
| `cell<A>SpuEndTask2` | `int(Cell<A>SpuInstance *inst, uint64_t hash)` |
| `cell<A>SpuCreateStreamingTasks` | `int(Cell<A>SpuStreamsInstance *inst, CellSpursTaskset2 *taskset, uint32_t num_stream)` |
| `cell<A>SpuProcessStreamData` | `int(Cell<A>SpuStreamsInstance *inst, uint64_t data, unsigned int size, uint64_t stream_id, uint16_t flag, int wait)` |
| `cell<A>SpuCheckStreamStatus` | `int(Cell<A>SpuStreamsInstance *inst, uint16_t flag, uint64_t stream_id, int wait)` |
| `cell<A>SpuGetStreamTaskStatus` | `int(Cell<A>SpuStreamsInstance *inst, uint64_t stream_id, int *idle)` |
| `cell<A>SpuGetStreamResult` | `int(Cell<A>SpuStreamsInstance *inst, uint64_t stream_id, uint64_t hash)` |
| `cell<A>SpuTerminateStreamingTasks` | `int(Cell<A>SpuStreamsInstance *inst)` |

- `Cell<A>SpuInstance` and `Cell<A>SpuStreamsInstance` are public
  caller-allocated opaque structs with identical layout across all six
  `lib*SPURS.h` headers (storing task/queue/event handles, internal allocation
  pointers, finish-destination bindings, join/attach tracking masks, and saved
  task exit codes). Callers must not touch members directly and must rebuild
  if the struct layout changes.
- `queue` and `event` may be caller-allocated (128-byte aligned) or `NULL`
  (allocated internally with `memalign` and freed by `EndTask2`).
- `spu_dma_buffer_size` may be `0` (default 2 KB) or a multiple of 16 up to
  16 KB (`CELL_ERROR_HASH_INVALID_BUFFER_SIZE` otherwise).
- **Data/digest alignment (project policy):** `data` and `hash` effective
  addresses must be 16-byte aligned, returning `CELL_ERROR_HASH_INVALID_ALIGN`
  otherwise (matching the 16-byte MFC DMA alignment requirement while
  supporting arbitrary byte lengths `size`, including 0 and non-16-byte
  tails, via exact sub-16-byte SPU transfers).
- Concurrent streaming supports `1..64` streams (`(num_stream + 3) / 4` SPURS
  tasks, up to 4 streams per task).  After `GetStreamResult` completes, the
  stream's state is reset and `GetStreamTaskStatus` reports `*idle == 1` so the
  slot may be reused for another stream before `TerminateStreamingTasks`.
- `EndTask2` and `GetStreamResult` DMA the exact digest bytes (`16`, `20`,
  `28`, `32`, `48`, or `64` bytes respectively) into `hash`.
- **Finish retry and buffer lifetime:** if `EndTask2(inst, hash)` or
  `GetStreamResult(inst, stream_id, hash)` fails after queuing its finish
  command (for example, `cellSpursJoinTask2` or `cellSpursEventFlagWait`
  fails), both `hash` and any previously queued `data` buffers must remain
  live until a retry with the **same** `hash` address succeeds (no second
  finish command is pushed).  Retrying with a different `hash` address returns
  `CELL_ERROR_HASH_INVALID_STATE` without modifying state.
- **Detach-failure recovery:** if `DetachLv2EventQueue` fails during
  `CreateTask2` / `CreateStreamingTasks` unwind, `EndTask2`, or
  `TerminateStreamingTasks`, internal allocations and remaining attachment
  masks stay live in `inst` so a subsequent `EndTask2` /
  `TerminateStreamingTasks` retry can finish detaching without rejoining any
  already-joined task or detaching any already-detached queue.

## Samples

- `samples/util/hello-ppu-hash/` — for each of the six algorithms digests the
  standard test vectors ("abc", the alphabet pangram, and one million `a`)
  against the published digests, repeats the million through
  `BlockInit`/`BlockUpdate`/`BlockResult` in uneven pieces and confirms it
  matches, checks the two refusals, and times a 4 MB run.
- `samples/spurs/hello-spurs-hash/` — runs all six `lib*SPURS` archives on a
  4-SPU `Spurs2` `Taskset2` (single-task + 6-stream concurrent + reuse + a
  64-stream SHA-512 stress pass across 16 tasks) and compares every digest
  bit-exact against PPU `libhash`.
