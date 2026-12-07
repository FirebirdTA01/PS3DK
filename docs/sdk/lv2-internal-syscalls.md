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

---

## Batch 3: Internal PRX and RSX Kernel Syscalls

Header files: `<sys/prx.h>`, `<sys/rsx.h>`  
Sample: `samples/lv2/hello-lv2-internal-3/`  
Test: `tests/sdk/lv2-internal-3-test.sh`

### Internal PRX (`<sys/prx.h>`)

All six wrappers use a **project-chosen raw six-register form** (`uint64_t a1..a6`),
not a sourced argument count (RPCS3 declares 0-arg stubs).

| Name | Number | Provisional register interface | Pinned public sources | Observed probe |
|---|---:|---|---|---|
| `_sys_prx_query_module` | 485 | `(uint64_t a1..a6)` (project-chosen raw 6-register form) | `PSL1GHT@dd4e8c9be744` `syscalls.h:L207`; `RPCS3@ee50b804ac62` `lv2.cpp:L531`, `sys_prx.h:L262`. | `not-run` |
| `_sys_prx_link_library` | 488 | `(uint64_t a1..a6)` (project-chosen raw 6-register form) | `PSL1GHT@dd4e8c9be744` `syscalls.h:L210`; `RPCS3@ee50b804ac62` `lv2.cpp:L534`, `sys_prx.h:L265`. | `not-run` |
| `_sys_prx_unlink_library` | 489 | `(uint64_t a1..a6)` (project-chosen raw 6-register form) | `PSL1GHT@dd4e8c9be744` `syscalls.h:L211`; `RPCS3@ee50b804ac62` `lv2.cpp:L535`, `sys_prx.h:L266`. | `not-run` |
| `_sys_prx_query_library` | 490 | `(uint64_t a1..a6)` (project-chosen raw 6-register form) | `PSL1GHT@dd4e8c9be744` `syscalls.h:L212`; `RPCS3@ee50b804ac62` `lv2.cpp:L536`, `sys_prx.h:L267`. | `not-run` |
| `_sys_prx_start` | 498 | `(uint64_t a1..a6)` (project-chosen raw 6-register form) | `PSL1GHT@dd4e8c9be744` `syscalls.h:L217`; `RPCS3@ee50b804ac62` `lv2.cpp:L544`, `sys_prx.h:L272`. | `not-run` |
| `_sys_prx_stop` | 499 | `(uint64_t a1..a6)` (project-chosen raw 6-register form) | `PSL1GHT@dd4e8c9be744` `syscalls.h:L218`; `RPCS3@ee50b804ac62` `lv2.cpp:L545`, `sys_prx.h:L273`. | `not-run` |

### Internal RSX (`<sys/rsx.h>`)

| Name | Number | Provisional register interface | Pinned public sources | Observed probe |
|---|---:|---|---|---|
| `sys_rsx_device_open` | 666 | `(void)` | `PSL1GHT@dd4e8c9be744` `syscalls.h:L254`; `RPCS3@ee50b804ac62` `lv2.cpp:L707`, `sys_rsx.h:L150`. | `not-run` |
| `sys_rsx_device_close` | 667 | `(void)` | `PSL1GHT@dd4e8c9be744` `syscalls.h:L255`; `RPCS3@ee50b804ac62` `lv2.cpp:L708`, `sys_rsx.h:L151`. | `not-run` |
| `sys_rsx_memory_allocate` | 668 | `(uint32_t *mem_handle, uint64_t *mem_addr, uint64_t size, uint64_t flags, uint64_t a5, uint64_t a6, uint64_t a7)` | `PSL1GHT@dd4e8c9be744` `syscalls.h:L256`; `RPCS3@ee50b804ac62` `lv2.cpp:L709`, `sys_rsx.h:L152`. | `not-run` |
| `sys_rsx_memory_free` | 669 | `(uint32_t mem_handle)` | `PSL1GHT@dd4e8c9be744` `syscalls.h:L257`; `RPCS3@ee50b804ac62` `lv2.cpp:L710`, `sys_rsx.h:L153`. | Probed with invalid handle `0xffffffffU`: retail PS3 returns `0x80010002` (`EINVAL`); RPCS3 returns `0x80010004` (`ENOMEM`). |
| `sys_rsx_context_allocate` | 670 | `(uint32_t *context_id, uint64_t *lpar_dma_control, uint64_t *lpar_driver_info, uint64_t *lpar_reports, uint64_t mem_ctx, uint64_t system_mode)` | `PSL1GHT@dd4e8c9be744` `syscalls.h:L258`; `RPCS3@ee50b804ac62` `lv2.cpp:L711`, `sys_rsx.h:L154`. | `not-run` |
| `sys_rsx_context_free` | 671 | `(uint32_t context_id)` | `PSL1GHT@dd4e8c9be744` `syscalls.h:L259`; `RPCS3@ee50b804ac62` `lv2.cpp:L712`, `sys_rsx.h:L155`. | `not-run` |
| `sys_rsx_context_iomap` | 672 | `(uint32_t context_id, uint64_t io, uint64_t ea, uint64_t size, uint64_t flags)` | `PSL1GHT@dd4e8c9be744` `syscalls.h:L260`; `RPCS3@ee50b804ac62` `lv2.cpp:L713`, `sys_rsx.h:L156`. | `not-run` |
| `sys_rsx_context_iounmap` | 673 | `(uint32_t context_id, uint64_t io, uint64_t size)` | `PSL1GHT@dd4e8c9be744` `syscalls.h:L261`; `RPCS3@ee50b804ac62` `lv2.cpp:L714`, `sys_rsx.h:L157`. | `not-run` |
| `sys_rsx_context_attribute` | 674 | `(uint32_t context_id, uint32_t package_id, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6)` | `PSL1GHT@dd4e8c9be744` `syscalls.h:L262`; `RPCS3@ee50b804ac62` `lv2.cpp:L715`, `sys_rsx.h:L158`. | `not-run` |
| `sys_rsx_device_map` | 675 | `(uint64_t *dev_addr, uint64_t *a2, uint32_t dev_id)` | `PSL1GHT@dd4e8c9be744` `syscalls.h:L263`; `RPCS3@ee50b804ac62` `lv2.cpp:L716`, `sys_rsx.h:L159`. | `not-run` |
| `sys_rsx_device_unmap` | 676 | `(uint32_t dev_id)` | `PSL1GHT@dd4e8c9be744` `syscalls.h:L264`; `RPCS3@ee50b804ac62` `lv2.cpp:L717`, `sys_rsx.h:L160`. | `not-run` |
| `sys_rsx_attribute` | 677 | `(uint32_t package_id, uint32_t a2, uint32_t a3, uint32_t a4, uint32_t a5)` | `PSL1GHT@dd4e8c9be744` `syscalls.h:L265`; `RPCS3@ee50b804ac62` `lv2.cpp:L718`, `sys_rsx.h:L161`. | `not-run` |

---

## Batch 4: Storage, Gamepad Ycon, and BD Emulator

Header files: `<sys/storage.h>`, `<sys/gamepad_ycon.h>`, `<sys/bdemu.h>`  
Sample: `samples/lv2/hello-lv2-internal-4/`  
Test: `tests/sdk/lv2-internal-4-test.sh`

### Storage (`<sys/storage.h>`)

| Name | Number | Provisional register interface | Pinned public sources | Observed probe |
|---|---:|---|---|---|
| `sys_storage_open` | 600 | `(uint64_t device, uint64_t mode, uint32_t *fd, uint64_t flags)` | `PSL1GHT@dd4e8c9be744` `syscalls.h:L220`; `RPCS3@ee50b804ac62` `lv2.cpp:L643`, `sys_storage.h:L61`. | `not-run` |
| `sys_storage_close` | 601 | `(uint32_t fd)` | `PSL1GHT@dd4e8c9be744` `syscalls.h:L221`; `RPCS3@ee50b804ac62` `lv2.cpp:L644`, `sys_storage.h:L62`. | `not-run` |
| `sys_storage_read` | 602 | `(uint32_t fd, uint32_t mode, uint32_t start_sector, uint32_t num_sectors, void *bounce_buf, uint32_t *sectors_read, uint64_t flags)` | `PSL1GHT@dd4e8c9be744` `syscalls.h:L222`; `RPCS3@ee50b804ac62` `lv2.cpp:L645`, `sys_storage.h:L63`. | `not-run` |
| `sys_storage_write` | 603 | `(uint32_t fd, uint32_t mode, uint32_t start_sector, uint32_t num_sectors, const void *data, uint32_t *sectors_wrote, uint64_t flags)` | `PSL1GHT@dd4e8c9be744` `syscalls.h:L223`; `RPCS3@ee50b804ac62` `lv2.cpp:L646`, `sys_storage.h:L64`. | `not-run` |
| `sys_storage_send_device_command` | 604 | `(uint32_t dev_handle, uint64_t cmd, void *in, uint64_t inlen, void *out, uint64_t outlen)` | `PSL1GHT@dd4e8c9be744` `syscalls.h:L224`; `RPCS3@ee50b804ac62` `lv2.cpp:L647`, `sys_storage.h:L65`. | `not-run` |
| `sys_storage_async_configure` | 605 | `(uint32_t fd, uint32_t io_buf, uint32_t equeue_id, uint32_t unk)` | `PSL1GHT@dd4e8c9be744` `syscalls.h:L225`; `RPCS3@ee50b804ac62` `lv2.cpp:L648`, `sys_storage.h:L66` (arg 4 `u32 unk`). | `not-run` |
| `sys_storage_async_read` | 606 | `(uint64_t a1..a6)` (project-chosen raw 6-register form) | `PSL1GHT@dd4e8c9be744` `syscalls.h:L226`; `RPCS3@ee50b804ac62` `lv2.cpp:L649`, `sys_storage.h:L67` (0-arg stub). | `not-run` |
| `sys_storage_async_write` | 607 | `(uint64_t a1..a6)` (project-chosen raw 6-register form) | `PSL1GHT@dd4e8c9be744` `syscalls.h:L227`; `RPCS3@ee50b804ac62` `lv2.cpp:L650`, `sys_storage.h:L68` (0-arg stub). | `not-run` |
| `sys_storage_async_cancel` | 608 | `(uint64_t a1..a6)` (project-chosen raw 6-register form) | `PSL1GHT@dd4e8c9be744` `syscalls.h:L228`; `RPCS3@ee50b804ac62` `lv2.cpp:L651`, `sys_storage.h:L69` (0-arg stub). | `not-run` |
| `sys_storage_get_device_info` | 609 | `(uint64_t device, void *buffer)` | `PSL1GHT@dd4e8c9be744` `syscalls.h:L229`; `RPCS3@ee50b804ac62` `lv2.cpp:L652`, `sys_storage.h:L70`. | Probed with `(0ULL, info_buf[128])` (sentinel `0xA5`): retail PS3 returns `0x80010002` (`EINVAL`) with sentinel intact; RPCS3 returns `0` (reported as emulator stub). |
| `sys_storage_get_device_config` | 610 | `(uint32_t *storages, uint32_t *devices)` | `PSL1GHT@dd4e8c9be744` `syscalls.h:L230`; `RPCS3@ee50b804ac62` `lv2.cpp:L653`, `sys_storage.h:L71`. | `not-run` |
| `sys_storage_report_devices` | 611 | `(uint32_t storages, uint32_t start, uint32_t devices, uint64_t *device_ids)` | `PSL1GHT@dd4e8c9be744` `syscalls.h:L231`; `RPCS3@ee50b804ac62` `lv2.cpp:L654`, `sys_storage.h:L72`. | Probed with `(0, 0, 0, dev_ids)` (sentinel `0x5a5a...`): retail PS3 returns `0x80010004` (`ENOMEM`); RPCS3 returns `0x80010002` (`EINVAL`); both leave sentinel intact. |
| `sys_storage_configure_medium_event` | 612 | `(uint32_t fd, uint32_t equeue_id, uint32_t unk)` | `PSL1GHT@dd4e8c9be744` `syscalls.h:L232`; `RPCS3@ee50b804ac62` `lv2.cpp:L655`, `sys_storage.h:L73` (arg 3 `u32 c`). | `not-run` |
| `sys_storage_set_medium_polling_interval` | 613 | `(uint64_t a1..a6)` (project-chosen raw 6-register form) | `PSL1GHT@dd4e8c9be744` `syscalls.h:L233`; `RPCS3@ee50b804ac62` `lv2.cpp:L656`, `sys_storage.h:L74` (0-arg stub). | `not-run` |
| `sys_storage_create_region` | 614 | `(uint64_t a1..a6)` (project-chosen raw 6-register form) | `PSL1GHT@dd4e8c9be744` `syscalls.h:L234`; `RPCS3@ee50b804ac62` `lv2.cpp:L657`, `sys_storage.h:L75` (0-arg stub). | `not-run` |
| `sys_storage_delete_region` | 615 | `(uint64_t a1..a6)` (project-chosen raw 6-register form) | `PSL1GHT@dd4e8c9be744` `syscalls.h:L235`; `RPCS3@ee50b804ac62` `lv2.cpp:L658`, `sys_storage.h:L76` (0-arg stub). | `not-run` |
| `sys_storage_execute_device_command` | 616 | `(uint32_t fd, uint64_t cmd, void *cmdbuf, uint64_t cmdbuf_size, void *databuf, uint64_t databuf_size, uint32_t *driver_status)` | `PSL1GHT@dd4e8c9be744` `syscalls.h:L236`; `RPCS3@ee50b804ac62` `lv2.cpp:L659`, `sys_storage.h:L77`. | `not-run` |
| `sys_storage_get_region_acl` | 617 | `(uint64_t a1..a6)` (project-chosen raw 6-register form) | `PSL1GHT@dd4e8c9be744` `syscalls.h:L237`; `RPCS3@ee50b804ac62` `lv2.cpp:L660`, `sys_storage.h:L78` (0-arg stub, named `sys_storage_check_region_acl`). | `not-run` |
| `sys_storage_set_region_acl` | 618 | `(uint64_t a1..a6)` (project-chosen raw 6-register form) | `PSL1GHT@dd4e8c9be744` `syscalls.h:L238`; `RPCS3@ee50b804ac62` `lv2.cpp:L661`, `sys_storage.h:L79` (0-arg stub). | `not-run` |
| `sys_storage_async_send_device_command` | 619 | `(uint32_t dev_handle, uint64_t cmd, void *in, uint64_t inlen, void *out, uint64_t outlen, uint64_t unk)` | `PSL1GHT@dd4e8c9be744` `syscalls.h:L239`; `RPCS3@ee50b804ac62` `lv2.cpp:L662`, `sys_storage.h:L80` (arg 7 `u64 unk`). | `not-run` |
| `sys_storage_get_region_offset` | 622 | `(uint64_t a1..a6)` (project-chosen raw 6-register form) | `PSL1GHT@dd4e8c9be744` `syscalls.h:L240`; `RPCS3@ee50b804ac62` `lv2.cpp:L665`, `sys_storage.h:L81` (0-arg stub). | `not-run` |
| `sys_storage_set_emulated_speed` | 623 | `(uint64_t a1..a6)` (project-chosen raw 6-register form) | `PSL1GHT@dd4e8c9be744` `syscalls.h:L241`; `RPCS3@ee50b804ac62` `lv2.cpp:L666`, `sys_storage.h:L82` (0-arg stub). | `not-run` |

### Gamepad / Move Ycon (`<sys/gamepad_ycon.h>`)

All ten wrappers dispatch through LV2 syscall `621` (`sys_gamepad_ycon_if`)
using packet IDs `0`–`9` from `RPCS3@ee50b804ac62` `lv2.cpp:L664`,
`sys_gamepad.h:L7`, and `sys_gamepad.cpp:L9-L93` (all ten packet handlers are
TODO stubs in RPCS3).  All are `not-run`.

| Name | Number | Provisional register interface | Pinned public sources | Observed probe |
|---|---:|---|---|---|
| `sys_gamepad_ycon_if` | 621 | `(uint8_t packet_id, uint8_t *in, uint8_t *out)` | `RPCS3@ee50b804ac62` `lv2.cpp:L664`, `sys_gamepad.h:L7`, `sys_gamepad.cpp:L68`. | `not-run` |
| `_sys_gamepad_ycon_initialize` | 621 (pkt 0) | `(uint8_t *in, uint8_t *out)` | `RPCS3@ee50b804ac62` `sys_gamepad.cpp:L72`. | `not-run` |
| `_sys_gamepad_ycon_finalize` | 621 (pkt 1) | `(uint8_t *in, uint8_t *out)` | `RPCS3@ee50b804ac62` `sys_gamepad.cpp:L74`. | `not-run` |
| `_sys_gamepad_ycon_has_input_ownership` | 621 (pkt 2) | `(uint8_t *in, uint8_t *out)` | `RPCS3@ee50b804ac62` `sys_gamepad.cpp:L76`. | `not-run` |
| `_sys_gamepad_ycon_enumerate_device` | 621 (pkt 3) | `(uint8_t *in, uint8_t *out)` | `RPCS3@ee50b804ac62` `sys_gamepad.cpp:L78`. | `not-run` |
| `_sys_gamepad_ycon_get_device_info` | 621 (pkt 4) | `(uint8_t *in, uint8_t *out)` | `RPCS3@ee50b804ac62` `sys_gamepad.cpp:L80`. | `not-run` |
| `_sys_gamepad_ycon_read_raw_report` | 621 (pkt 5) | `(uint8_t *in, uint8_t *out)` | `RPCS3@ee50b804ac62` `sys_gamepad.cpp:L82`. | `not-run` |
| `_sys_gamepad_ycon_write_raw_report` | 621 (pkt 6) | `(uint8_t *in, uint8_t *out)` | `RPCS3@ee50b804ac62` `sys_gamepad.cpp:L84`. | `not-run` |
| `_sys_gamepad_ycon_get_feature` | 621 (pkt 7) | `(uint8_t *in, uint8_t *out)` | `RPCS3@ee50b804ac62` `sys_gamepad.cpp:L86`. | `not-run` |
| `_sys_gamepad_ycon_set_feature` | 621 (pkt 8) | `(uint8_t *in, uint8_t *out)` | `RPCS3@ee50b804ac62` `sys_gamepad.cpp:L88`. | `not-run` |
| `_sys_gamepad_ycon_is_gem` | 621 (pkt 9) | `(uint8_t *in, uint8_t *out)` | `RPCS3@ee50b804ac62` `sys_gamepad.cpp:L90`. | `not-run` |

### BD Emulator (`<sys/bdemu.h>`)

| Name | Number | Provisional register interface | Pinned public sources | Observed probe |
|---|---:|---|---|---|
| `sys_bdemu_send_command` | 699 | `(uint64_t cmd, uint64_t a2, uint64_t a3, void *buf, uint64_t buf_len)` | `PSL1GHT@dd4e8c9be744` `syscalls.h:L267`; `RPCS3@ee50b804ac62` `lv2.cpp:L740`, `sys_bdemu.h:L8`. | `not-run` |

### Omitted Names (No Public Syscall / Packet Number)

Per the no-invented-ABI-values rule, the following nine internal symbols are
**not** assigned guessed syscall numbers or packet IDs because no public source
publishes their numeric dispatch values:

- Gamepad ycon `_for_libpad` helpers (3): `_sys_gamepad_ycon_initialize_for_libpad`, `_sys_gamepad_ycon_finalize_for_libpad`, `_sys_gamepad_ycon_read_raw_report_for_libpad`.
- USB/Bluetooth headset audio helpers (6): `_sys_usbbtaudio_get_frame_index`, `_sys_usbbtaudio_get_hci_type`, `_sys_usbbtaudio_spark_get_status`, `_sys_usbbtaudio_spark_set_status`, `_sys_usbbtaudio_spark_update_sidetone`, `_sys_usbbtaudio_start_recording_ex`.
