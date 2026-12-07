# Internal LV2 System Calls

This document records the **provisional register interfaces** for non-public
CellOS LV2 system-call wrappers exposed by the PS3 Custom Toolchain SDK headers.

## Sourcing & Signature Policy

- Every syscall number and provisional register interface is sourced strictly
  from public open-source code, pinned to exact repository commits and lines:
  - `ps3dev/PSL1GHT` commit `dd4e8c9be744e3273d665c393fa6d97a87402e2e`
    (`ppu/include/lv2/syscalls.h`)
  - `RPCS3/rpcs3` commit `ee50b804ac62483b452daa1e6df80ffed1e72c99`
    (`rpcs3/Emu/Cell/lv2/lv2.cpp` and `sys_*.{h,cpp}`)
- Because many of these syscalls are unimplemented TODO stubs or commented
  declarations in RPCS3 and have no published official ABI specification, their
  C wrappers are **provisional register interfaces** rather than guaranteed
  typed contracts.  Where public sources do not publish argument counts or
  types, wrappers use project-chosen raw `uint64_t` register parameters.
- All wrappers use `LV2_SYSCALL` / `lv2syscallN` (`<sys/lv2_syscall.h>`), which
  works identically in both ILP32 and LP64 (`-mlp64`) data models.

## Runtime Probe Policy

The `Observed probe` column states the exact probe executed by the batch sample
(if any) rather than making a general safety guarantee:

- **`not-run`** — Verified at compile time and by `objdump -d` `r11` syscall
  number inspection in both ABIs, and not invoked by the runtime sample.
- **Probe description** — The exact call arguments and observed return behavior
  recorded in the batch sample.  Batch samples distinguish full functional
  validation (`LV2_INT*_OK`) from unavailable / emulator-stub outcomes
  (`LV2_INT*_UNAVAILABLE`) and unexpected failures (`LV2_INT*_FAIL`).

---

## Batch 1: Process, Overlay SDK Version, and IPC Event Port

Header files: `<sys/process.h>`, `<sys/overlay.h>`, `<sys/event.h>`  
Sample: `samples/lv2/hello-lv2-internal-1/`  
Test: `tests/sdk/lv2-internal-1-test.sh`

### Process (`<sys/process.h>`)

| Name | Number | Provisional register interface | Pinned public sources | Observed probe |
|---|---:|---|---|---|
| `sys_process_wait_for_child` | 2 | `(sys_pid_t pid, uint32_t *status, uint64_t unk)` | `PSL1GHT@dd4e8c9be744` `syscalls.h:L12`; `RPCS3@ee50b804ac62` `lv2.cpp:L142`, `sys_process.h:L122`, `sys_process.cpp:L339` (TODO stub; arg 3 is `u64 unk`). | `not-run` |
| `sys_process_get_status` | 4 | `(uint64_t arg)` | `PSL1GHT@dd4e8c9be744` `syscalls.h:L13`; `RPCS3@ee50b804ac62` `lv2.cpp:L144`, `sys_process.h:L119`, `sys_process.cpp:L353` (TODO stub; 1 raw `u64 unk`). | `not-run` |
| `sys_process_detach_child` | 5 | `(uint64_t arg)` | `PSL1GHT@dd4e8c9be744` `syscalls.h:L14`; `RPCS3@ee50b804ac62` `lv2.cpp:L145`, `sys_process.h:L124`, `sys_process.cpp:L360` (TODO stub; 1 raw `u64 unk`). | `not-run` |
| `sys_process_kill` | 19 | `(sys_pid_t pid)` | `PSL1GHT@dd4e8c9be744` `syscalls.h:L19`; `RPCS3@ee50b804ac62` `lv2.cpp:L156`, `sys_process.h:L121`, `sys_process.cpp:L333` (TODO stub). | `not-run` |
| `sys_process_wait_for_child2` | 23 | `(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6)` | `PSL1GHT@dd4e8c9be744` `syscalls.h:L20`; `RPCS3@ee50b804ac62` `lv2.cpp:L160`, `sys_process.h:L123`, `sys_process.cpp:L346` (TODO stub; 6 raw `u64`). | `not-run` |
| `sys_process_get_sdk_version` | 25 | `(sys_pid_t pid, int32_t *version)` | `PSL1GHT@dd4e8c9be744` `syscalls.h:L21`; `RPCS3@ee50b804ac62` `lv2.cpp:L162`, `sys_process.h:L118`, `sys_process.cpp:L316`. | Probed on `sys_process_getpid()` with two distinct initial sentinels; retail PS3 and RPCS3 both return `0` and write a consistent `sdk_ver`. |

### Overlay SDK version (`<sys/overlay.h>`)

| Name | Number | Provisional register interface | Pinned public sources | Observed probe |
|---|---:|---|---|---|
| `sys_overlay_get_sdk_version` | 456 | `(uint64_t arg1, uint64_t arg2)` | `PSL1GHT@dd4e8c9be744` `syscalls.h:L194`; `RPCS3@ee50b804ac62` `lv2.cpp:L502` (`NULL_FUNC`), `sys_overlay.h:L26` (commented `//2 params` only). | Probed with `(SYS_OVERLAY_ID_INVALID, &ovlm_ver)`. Retail PS3 returns an error; RPCS3 `NULL_FUNC` returns `0` without writing `ovlm_ver` (reported as emulator stub, not functional validation). |

### IPC event port (`<sys/event.h>`)

| Name | Number | Provisional register interface | Pinned public sources | Observed probe |
|---|---:|---|---|---|
| `sys_event_port_connect_ipc` | 140 | `(sys_event_port_t eport_id, sys_ipc_key_t ipc_key)` | `PSL1GHT@dd4e8c9be744` `syscalls.h:L74`; `RPCS3@ee50b804ac62` `lv2.cpp:L271`, `sys_event.h:L151`. | Probed with `(SYS_EVENT_PORT_ID_INVALID, 0)` and `(SYS_EVENT_PORT_ID_INVALID, 0x5053335443495043ULL)`; retail PS3 and RPCS3 return `EINVAL`/`ESRCH`. |

---

## Batch 2: I/O Buffer Pool and Kernel Trace

Header files: `<sys/io_buffer.h>`, `<sys/trace.h>`  
Sample: `samples/lv2/hello-lv2-internal-2/`  
Test: `tests/sdk/lv2-internal-2-test.sh`

### I/O buffer pool (`<sys/io_buffer.h>`)

| Name | Number | Provisional register interface | Pinned public sources | Observed probe |
|---|---:|---|---|---|
| `sys_io_buffer_create` | 624 | `(uint32_t block_count, uint32_t block_size, uint32_t blocks, uint32_t unk, sys_io_buffer_t *handle)` | `PSL1GHT@dd4e8c9be744` `syscalls.h:L243`; `RPCS3@ee50b804ac62` `lv2.cpp:L667`, `sys_io.h:L30` (`u32 unk1`, widened to `u64` at the syscall boundary), `sys_io.cpp:L11-L26` (TODO stub; allocation semantics marked uncertain). | `not-run` |
| `sys_io_buffer_destroy` | 625 | `(sys_io_buffer_t handle)` | `PSL1GHT@dd4e8c9be744` `syscalls.h:L244`; `RPCS3@ee50b804ac62` `lv2.cpp:L668`, `sys_io.h:L31`, `sys_io.cpp:L29` (TODO stub). | `not-run` |
| `sys_io_buffer_allocate` | 626 | `(sys_io_buffer_t handle, sys_addr_t *block)` | `PSL1GHT@dd4e8c9be744` `syscalls.h:L245`; `RPCS3@ee50b804ac62` `lv2.cpp:L669`, `sys_io.h:L32`, `sys_io.cpp:L38` (TODO stub). | Probed with `(0xffffffffU, &block)` (sentinel `0x5a5a5a5aU`); retail PS3 and RPCS3 return `ESRCH` without modifying `block`. |
| `sys_io_buffer_free` | 627 | `(sys_io_buffer_t handle, sys_addr_t block)` | `PSL1GHT@dd4e8c9be744` `syscalls.h:L246`; `RPCS3@ee50b804ac62` `lv2.cpp:L670`, `sys_io.h:L33`, `sys_io.cpp:L65` (TODO stub). | Probed with `(0xffffffffU, 0)`; retail PS3 and RPCS3 return `ESRCH`. |

### Kernel trace (`<sys/trace.h>`)

All four trace wrappers use a **project-chosen raw six-register form**
(`uint64_t a1..a6`), not a sourced argument count.  Syscall numbers are cited
from RPCS3 `rpcs3/Emu/Cell/lv2/lv2.cpp`.

| Name | Number | Provisional register interface | Pinned public sources | Observed probe |
|---|---:|---|---|---|
| `sys_trace_allocate_buffer` | 67 | `(uint64_t a1..a6)` (project-chosen raw 6-register form) | `RPCS3@ee50b804ac62` `lv2.cpp:L198`, `sys_trace.h:L13` (0-arg stub). | `not-run` |
| `sys_trace_free_buffer` | 68 | `(uint64_t a1..a6)` (project-chosen raw 6-register form) | `RPCS3@ee50b804ac62` `lv2.cpp:L199`, `sys_trace.h:L14` (0-arg stub). | `not-run` |
| `sys_trace_create2` | 69 | `(uint64_t a1..a6)` (project-chosen raw 6-register form) | `RPCS3@ee50b804ac62` `lv2.cpp:L200`, `sys_trace.h:L15` (0-arg stub). | `not-run` |
| `sys_trace_create2_in_cbepm` | 77 | `(uint64_t a1..a6)` (project-chosen raw 6-register form) | `RPCS3@ee50b804ac62` `lv2.cpp:L208` (`NULL_FUNC`). | `not-run` |
