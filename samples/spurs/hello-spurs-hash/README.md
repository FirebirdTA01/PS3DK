# hello-spurs-hash

Verifies all six SPURS Task2 message-digest libraries (`libmd5SPURS.a`,
`libsha1SPURS.a`, `libsha224SPURS.a`, `libsha256SPURS.a`, `libsha384SPURS.a`,
`libsha512SPURS.a`) against the PPU `libhash` archives across both the
single-task and concurrent streaming APIs.

## What it checks

1. Stands up a 4-SPU `Spurs2` instance and a class-1 `Taskset2`.
2. For each of the six algorithms (MD5, SHA-1, SHA-224, SHA-256, SHA-384,
   SHA-512):
   - **Single-task API (`CreateTask2`, `ProcessData`, `CheckStatus`, `EndTask2`):**
     - zero-chunk (`CreateTask2 -> EndTask2` with no `ProcessData` calls);
     - `"abc"` (3-byte tail DMA, non-blocking `wait=0` push and status check);
     - ~70 KB streamed across two alternating 16-byte-aligned buffers in 10
       uneven chunks (`1, 15, 16, 17, 63, 64, 65, 128, 4097, 65537` bytes),
       exercising auto-allocated (`NULL`) and caller-provided 128-byte-aligned
       `CellSpursQueue` / `CellSpursEventFlag` objects as well as default
       (`2 KB`), small (`64 B`), and maximum (`16 KB`) SPU DMA buffer sizes.
   - **Concurrent streaming API (`CreateStreamingTasks`, `ProcessStreamData`,
     `CheckStreamStatus`, `GetStreamTaskStatus`, `GetStreamResult`,
     `TerminateStreamingTasks`):**
     - 6 concurrent streams across 2 SPURS tasks, 2 chunks per stream,
       verifying `GetStreamTaskStatus` idle → busy → idle transitions, stream
       slot reuse for a second distinct payload, and clean task termination.
3. Runs a **64-stream max-concurrency pass** (`sha512_streams_64`, 16 SPURS
   tasks simultaneously) and verifies every digest bit-exact against PPU
   `cellSha512Digest`.
4. Confirms every SPURS digest matches the PPU `cell*Digest` bit-exact and
   does not overwrite canary bytes past the exact digest length (`16`, `20`,
   `28`, `32`, `48`, or `64` bytes).
5. Checks documented argument, alignment, stream-ID, and post-end/terminate
   state error returns.
6. Prints `HASH_SPURS_OK cases=38` on full pass, or `HASH_SPURS_FAIL <case>`.
