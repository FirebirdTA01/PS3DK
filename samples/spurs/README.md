# spurs/

libspurs sync primitives + Spurs task runtime.  PPU side goes through
`<cell/spurs.h>` (Spurs / Spurs2 attribute + scheduler bring-up,
Taskset class-0 and class-1, event-flag / queue / semaphore / barrier
sub-surfaces, task + workload APIs) linking against
`libspurs_stub.a`.  The Spurs-task samples additionally link their
SPU-side ELF against `libspurs_task.a` (our independent SPU task
runtime: `__spurs_task_start` crt + `cellSpursExit` /
`cellSpursTaskExit` / `cellSpursGet{TaskId,TasksetAddress}` /
`cellSpursYield` / `cellSpursTaskPoll` dispatching through the
SPRX-owned control block at LS 0x2fb0) using the
`$PS3DK/spu/ldscripts/spurs_task.ld` linker script that places task
code at `CELL_SPURS_TASK_TOP` (LS 0x3000).

| Sample | Validates | Status |
|---|---|---|
| `hello-ppu-spurs-core` | Spurs2 4-SPU bring-up + SPU thread-id enumeration + finalize via the `cell::Spurs::SpursAttribute` / `Spurs2` C++ class wrappers | **green** + RPCS3 runtime-verified |
| `hello-ppu-spurs-event-flag` | `cellSpursEventFlag*` IWL variant end-to-end: set + wait + GetTasksetAddress | **green** + RPCS3 runtime-verified |
| `hello-ppu-spurs-queue` | `cellSpursQueue*` IWL variant: init, size/depth/entry-size/direction queries, TryPop-busy return path | **green** + RPCS3 runtime-verified |
| `hello-ppu-spurs-semaphore` | `cellSpursSemaphore*` IWL variant: init + GetTasksetAddress | **green** + RPCS3 runtime-verified |
| `hello-spurs-task` | Full PPU + SPU round-trip.  PPU spawns an embedded SPU task via `cellSpursCreateTask` on a class-0 taskset.  SPU task receives a PPU-visible flag EA in `argTask.u64[0]`, DMAs `0xC0FFEE` via `mfc_put`, exits via `cellSpursTaskExit(0)`; PPU observes the flag, Shutdown+Join, finalize | **green** + RPCS3 runtime-verified |
| `hello-ppu-hl-spurs` | `hl/spurs.h` (PSL1GHT high-level `spurs::Spurs` C++ wrapper) bring-up + finalize, return-code logging |  |
| `hello-ppu-spurs-job-chain` | PPU-side job-chain bring-up: a 4-SPU Spurs2 instance + a tiny 2-entry job chain |  |
| `hello-spu-job` | SPURS JobChain + SPU job end-to-end: drive the JobChain machinery with an SPU job and inspect the raw job bytes |  |
| `hello-spu-spurs-umbrella` | PPU-side regression gate for the slim SPU `spurs.h` umbrella + the `lv2_event_queue.h` prototypes |  |
| `hello-spurs-getters` | validate libspurs SPU module-runtime getters: Spurs2 + Taskset, run an SPU task, query the getters |  |
| `hello-spurs-jq` | SPURS job-queue end-to-end: push N jobs through a `CellSpursJobQueueHandle` and collect their results |  |
| `hello-spurs-semaphore` | `CellSpursSemaphore` P/V validation: two SPU tasks share a 128-byte semaphore block |  |
| `hello-spurs-task2` | Taskset2 / Task2 API: Spurs2 bring-up (4 SPUs, `EXCLUSIVE_NON_CONTEXT`), class-1 taskset, three `createTask2` / `joinTask2` tasks returning 100 + number |  |
| `hello-spurs-hash` | `lib{md5,sha1,sha224,sha256,sha384,sha512}SPURS` single-task and concurrent streaming (up to 64 streams) on a `Taskset2`; self-checks every SPURS digest bit-exact against the PPU `libhash` `cell*Digest` |  |
| `spurs-status` | run every spurs-suite row and show a live status board (one line per row: state, run time, verdict + a live panel for the running row) |  |
| `edge-zlib-queue` | compress and decompress 64 KB segments on the SPUs through the queues of `<edge/zlib/edgezlib_ppu.h>`: all storage modes, any alignment, partial output, damaged data, and the speed | `edge-zlib-queue: PASS` |
| `edge-lz-queue` | LZMA and LZO1X on the SPUs through the queues of `<edge/lzma/edgelzma_ppu.h>` and `<edge/lzo/edgelzo_ppu.h>`: streams of other programs, any alignment, partial output, damaged data, and the speed | `edge-lz-queue: PASS` |
| `hello-edge-mlaa` | smooth outlines (morphological antialiasing) by one and by four tasks with `<edge/post/edgepost_mlaa_handler_ppu.h>`: eight cases, each compared with plain code on the PPU; then a picture before and after | `hello-edge-mlaa: PASS` |
| `task-clean-start` | `spu_printf` from a SPURS task, and a `.bss` of zeros at every start: one task runs three times on one SPU and fills its `.bss` each time | RPCS3 and PS3: `TASKSTART_ALL_PASS` |
| `task-plain-link` | a SPURS task linked like an ordinary SPU program: `-Ttext 0x3000` and `-lspurs`, no `-mspurs-task`; checks its static constructor, its `.bss` and its address | RPCS3 and PS3: `TASK_PLAIN_LINK ALL PASS` |
| `sync2-objects` | SPURS tasks, a SPURS job and PPU threads sharing `cellSync2` objects |  |
