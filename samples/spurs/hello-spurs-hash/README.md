# hello-spurs-hash

Verifies the SPURS Task2 MD5 (`libmd5SPURS.a`) and SHA-1 (`libsha1SPURS.a`)
single-task hash libraries against the PPU `libmd5.a` and `libsha1.a`
implementations.

## What it checks

1. Stands up a 4-SPU `Spurs2` instance and a class-1 `Taskset2`.
2. Runs both `cellMd5Spu*` and `cellSha1Spu*` (`CreateTask2`, `ProcessData`,
   `CheckStatus`, `EndTask2`) over:
   - zero-chunk (`CreateTask2 -> EndTask2` with no `ProcessData` calls);
   - empty (0-byte) input and `"abc"` (3-byte non-16-byte-multiple tail DMA),
     exercising non-blocking `ProcessData(..., wait=0)` and `CheckStatus(..., wait=0)`;
   - a ~70 KB payload streamed across two alternating 16-byte-aligned buffers
     in 10 uneven chunks (`1, 15, 16, 17, 63, 64, 65, 128, 4097, 65537` bytes),
     exercising auto-allocated (`NULL`) and caller-provided 128-byte-aligned
     `CellSpursQueue` / `CellSpursEventFlag` objects as well as default
     (`2 KB`), small (`64 B`), and maximum (`16 KB`) SPU DMA buffer sizes.
3. Confirms every SPURS digest matches the PPU `cellMd5Digest` /
   `cellSha1Digest` bit-exact and does not overwrite canary bytes past the
   digest length (16 bytes for MD5, 20 bytes for SHA-1).
4. Checks documented argument validation (`NULL`, misaligned queue/event/data/
   hash, invalid `spu_dma_buffer_size`) and `CELL_ERROR_HASH_INVALID_STATE`
   after `EndTask2`.
5. Prints `HASH_SPURS_OK cases=13` on full pass, or `HASH_SPURS_FAIL <case>`.
