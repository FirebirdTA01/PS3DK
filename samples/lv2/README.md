# lv2/

lv2 syscall-layer primitives: threading, synchronisation, event flags,
timers.  These samples use the platform ABI-name sync compat headers
(`<sys/synchronization.h>`, `<sys/ppu_thread.h>`, `<sys/time_util.h>`,
`<sys/lv2_syscall.h>`) over our own / PSL1GHT's lv2 syscall surface.
The `hello-event-flag-spu` sample additionally pulls in our
`libsputhread.a` (SPU-side lv2 syscall wrappers) and `libc_stub.a`
(working `spu_printf_*` event-queue surface).

| Sample | Validates | Status |
|---|---|---|
| `hello-ppu-event-flag` | Master + 5 worker PPU threads coordinate via two `sys_event_flag_*` flags; every worker prints "succeeded my job" and exits cleanly | **green** + RPCS3 runtime-verified |
| `hello-event-flag-spu` | Full PPU + SPU sync round-trip.  Master + 5 PPU workers coordinate via `sys_event_flag_*`, then master spawns one SPU thread (linked against `libsputhread.a`) which takes commands via SNR1/SNR2 and uses `sys_event_flag_set_bit_impatient` to notify the master.  SPU thread also emits `spu_printf("SPU Worker finished my job\n")` which the PPU surfaces via our `libc_stub.a`-resident server thread (see `sdk/libc_stub_extras/src/spu_printf.c` for the dual-path impl: real-HW-canonical via `spu_thread_printf` + RPCS3-friendly direct LS read) | **green** + RPCS3 runtime-verified |
| `hello-ppu-tls` | PPU `__thread` local-exec TLS for scalar and aggregate objects; prints `TLS_OK` when the loader-initialised main-thread TLS image is visible at runtime | **green** + RPCS3 runtime-verified |
| `hello-ppu-pthread` | POSIX pthread shim over Lv-2 primitives: static mutex/cond/once initialisers, recursive mutexes, `pthread_mutex_trylock`, thread-specific data, create/join, self/equal, and condition signalling | **green** + RPCS3 runtime-verified |
| `hello-raw-spu-printf` | `spu_printf` from a raw SPU: an interrupt thread takes the mailbox and prints with `raw_spu_printf` |  |
| `hello-sdata` | Developer SDATA files made by `make_sdata` at build time (current format, both older layouts, 1 KB blocks, compressed layout) are written to `/dev_hdd0/tmp` and read back through `cellFsSdataOpen` in odd-sized pieces; prints `HELLO_SDATA DONE passed=5 of 5` | **green** + RPCS3 runtime-verified |
| `hello-raw-spu` | A raw SPU created, loaded and run through its problem-state registers with the `<sys/raw_spu.h>` names: `sys_raw_spu_create` / `image_load`, `SPU_In_MBox`, `SPU_NPC`, `SPU_RunCntl`, `SPU_Out_MBox` and `SPU_Status` via `sys_raw_spu_mmio_*`, the local store via `LS_BASE_ADDR`; prints `HELLO_RAW_SPU OK` | **green** + RPCS3 runtime-verified |
| `hello-ppu-lv2-memcontainer` | LV2 memory container: four sequential 512 KiB allocate / nonzero-address / readback / free cycles from a 2 MiB container must all complete, total unchanged afterwards; invalid container IDs must be refused and `sys_memory_free(0)` returns EINVAL (`README.md`) | builds both ABIs; RPCS3 run of this revision pending |
| `hello-ppu-cellfs-async-stream` | cellFs AIO + streaming read on a scratch file it creates exclusively under a unique `/dev_hdd0/tmp` name and removes: `cellFsAioRead` with a callback (data checked), an AIO read plus `cellFsAioCancel` (outcome printed), then a `cellFsStRead` ring buffer over 32 checked 8 KiB blocks; an AIO request that does not complete in time stops the run with its resources left in place (`README.md`) | builds both ABIs; AIO and streaming need a console (RPCS3 stops on `cellFsAioInit`) |
| `hello-event-port-spu` | exercise the SPU side of lv2 event ports: `sys_spu_thread_send_event` / `throw_event` / `receive_event` / `tryreceive_event` / `group_yield` |  |
| `hello-ppu-crashdump` | `sys_crash_dump_*` validation: register a user log area, query it back, verify the crash-dump param shape |  |
| `hello-ppu-fiber` | `libfiber` bring-up validation: the PPU fiber surface end-to-end (fiber A / B scheduling) |  |
| `hello-ppu-lv2-mempool` | LV2 random-number, mempool and spinlock surface (`sys/random_number.h`, `sys/mempool.h`, `sys/spinlock.h`) |  |
| `hello-ppu-shm` | System V IPC (`sys/ipc.h`, `sys/shm.h`): `ftok` keys, and `shmget`/`shmat`/`shmdt`/`shmctl` reporting `ENOSYS` | RPCS3 and console: SHM_OK |
| `hello-ppu-mman` | POSIX anonymous memory mapping (`sys/mman.h`: `mmap`, `munmap`, `mprotect`, `msync`, `madvise`, `mlock`) and its refusals | RPCS3 and console: MMAN_OK |
| `hello-ppu-lv2-mmapper` | LV2 memory allocation and the mmapper wrapper (`sys_memory_alloc` / `sys_memory_free`) |  |
| `hello-ppu-lv2-timer` | an event loop driven by an LV2 kernel timer (`sys_timer_*`: a periodic timer posts one event per expiry) |  |
| `hello-ppu-lv2-vm` | on-demand memory: LV2 virtual memory (`sys_vm_*`) and the mmapper; reserve 32 MB, map, touch, unmap, free |  |
| `hello-ppu-lv2dbg` | `lv2dbg` syscall surface validation: load `CELL_SYSMODULE_LV2DBG`, exercise the low-level debug syscall surface |  |
| `hello-ppu-malloc-stats` | `malloc_stats`, `reallocalign` and an `mspace`: how much memory a program uses, and whether the numbers fit its allocations |  |
| `hello-ppu-sheap` | `sheap` (shared-heap) surface validation: load `CELL_SYSMODULE_SHEAP`, exercise alloc / free |  |
| `hello-ppu-usbd` | `libusbd` bring-up validation: load `CELL_SYSMODULE_USBD`, exercise the `cellUsbd*` surface |  |
| `hello-sprx-export` | the build produces a SPRX from `exports.yml` (a `0x1c` function record) and the PPU loader reads the export table back to verify it |  |
| `hello-sprx-import` | import a function from a SPRX and call it (verifies ILP32 / LP64 container alignment + `ps3_add_prx` SIGN) |  |
| `hello-lv2-internal-1` | Batch 1 internal LV2 syscalls (`docs/sdk/lv2-internal-syscalls.md`): runs only console-safe read-only/invalid-handle checks (`sys_process_get_sdk_version`, `sys_overlay_get_sdk_version`, `sys_event_port_connect_ipc`); prints `LV2_INT1_OK` |  |
| `hello-deci3-fsw` | `<sys/deci3.h>` (syscalls 880-884) and `<sys/fsw.h>` (syscalls 633-634): safely invokes all 7 devkit/Reference-Tool calls, checks each returns `CELL_OK` or a documented not-available/`ENOSYS` error without crashing; prints `SYSDEV_OK` |  |
| `hello-lv2-internal-2` | Batch 2 internal LV2 syscalls (`docs/sdk/lv2-internal-syscalls.md`): runs only console-safe invalid-handle checks (`sys_io_buffer_allocate`, `sys_io_buffer_free`; all `sys_trace_*` and pool create/destroy are `not-run`); prints `LV2_INT2_OK` |  |
| `hello-lv2-internal-3` | Batch 3 internal LV2 syscalls (`docs/sdk/lv2-internal-syscalls.md`): runs only the console-safe invalid-handle RSX check (`sys_rsx_memory_free`; all `_sys_prx_*` and remaining 11 `sys_rsx_*` calls are `not-run`); prints `LV2_INT3_OK` |  |
| `hello-lv2-internal-4` | Batch 4 internal LV2 syscalls (`docs/sdk/lv2-internal-syscalls.md`): runs only read-only storage queries (`sys_storage_get_device_info(0)`, `sys_storage_report_devices(0,0,0)`); all open/read/write/config/ycon/bdemu calls are `not-run`; prints `LV2_INT4_OK` |  |
