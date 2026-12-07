# Internal LV2 System Calls

This reference documents the non-public and privileged CellOS LV2 system-call
wrappers exposed by the PS3 Custom Toolchain SDK headers.

## Sourcing & Signature Policy

- Every syscall number and parameter list is derived strictly from public
  sources: PSL1GHT `<lv2/syscalls.h>`, the public PS3 LV2 syscall table, and
  open-source LV2 HLE references (RPCS3 `Emu/Cell/lv2/`).
- Where public sources do not publish typed parameters for a call, the wrapper
  uses conservative raw `uint64_t` arguments matching the register count passed
  in `r3`..`r8` and states so in both the header comment and the tables below.
- All wrappers use `LV2_SYSCALL` / `lv2syscallN` (`<sys/lv2_syscall.h>`), which
  works identically in both ILP32 and LP64 (`-mlp64`) data models.

## Console Safety Policy

The `Safety` column records whether each wrapper is exercised at runtime in the
corresponding batch sample:

- **`tested-safe`** — Invoked by the sample using only read-only queries with
  valid output buffers or deliberately invalid handles/keys that must fail
  cleanly without modifying kernel or process state.
- **`not-run`** — Verified at compile time and by `objdump -d` `r11` syscall
  number inspection in both ABIs, but **never invoked on a console** (for
  example: process termination, blocking child-wait calls, privileged mutation
  calls, or calls whose full argument layout is unconfirmed in public sources).

---

## Batch 1: Process, Overlay SDK Version, and IPC Event Port

Header files: `<sys/process.h>`, `<sys/overlay.h>`, `<sys/event.h>`  
Sample: `samples/lv2/hello-lv2-internal-1/`  
Test: `tests/sdk/lv2-internal-1-test.sh`

### Process control (`<sys/process.h>`)

| Name | Number | Arguments | Notes | Safety |
|---|---:|---|---|---|
| `sys_process_wait_for_child` | 2 | `(sys_pid_t pid, uint32_t *status, uint64_t flags)` | ROOT privilege; waits for a child process state change / exit status. Sources: PSL1GHT `<lv2/syscalls.h>`, RPCS3 `sys_process.h`. | `not-run` (ROOT blocking child wait) |
| `sys_process_get_status` | 4 | `(uint64_t arg)` | DBG privilege; queries target process status. Public sources do not confirm full typed arguments (conservative raw `uint64_t` form; RPCS3 notes `r4` may be used as an output pointer on some firmware). Sources: PSL1GHT, RPCS3 `sys_process.h`. | `not-run` (DBG; unconfirmed `r4` pointer usage) |
| `sys_process_detach_child` | 5 | `(uint64_t arg)` | DBG privilege; detaches a child process from its parent. Conservative raw `uint64_t` form (public sources do not publish typed parameters). Sources: PSL1GHT, RPCS3 `sys_process.h`. | `not-run` (DBG child-lifecycle mutation) |
| `sys_process_kill` | 19 | `(sys_pid_t pid)` | Requests forced termination of target process `pid`. Sources: PSL1GHT, RPCS3 `sys_process.h`. | `not-run` (process termination; never run on console) |
| `sys_process_wait_for_child2` | 23 | `(uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6)` | DBG privilege; extended 6-argument child-wait variant. Conservative raw `uint64_t` form (public sources do not publish typed parameters). Sources: PSL1GHT, RPCS3 `sys_process.h`. | `not-run` (DBG blocking wait; 6 unconfirmed args) |
| `sys_process_get_sdk_version` | 25 | `(sys_pid_t pid, int32_t *version)` | Reads the SDK version from process `pid`'s `.sys_proc_param` into `*version`. Returns `CELL_OK`, `ESRCH`, `EFAULT`, or `EPERM`. Sources: PSL1GHT, RPCS3 `sys_process.h`. | `tested-safe` (read-only query on self PID with valid output buffer) |

### Overlay SDK version (`<sys/overlay.h>`)

| Name | Number | Arguments | Notes | Safety |
|---|---:|---|---|---|
| `sys_overlay_get_sdk_version` | 456 | `(uint64_t arg1, uint64_t arg2)` | Queries the SDK version associated with a loaded overlay module. Public sources record 2-parameter arity without formal parameter types (conservative raw `uint64_t` form). Sources: PSL1GHT (`SYSCALL_OVERLAY_GET_SDK_VERSION`), RPCS3 `sys_overlay.h`. | `tested-safe` (called with `SYS_OVERLAY_ID_INVALID` and a valid writable output buffer) |

### IPC event port (`<sys/event.h>`)

| Name | Number | Arguments | Notes | Safety |
|---|---:|---|---|---|
| `sys_event_port_connect_ipc` | 140 | `(sys_event_port_t eport_id, sys_ipc_key_t ipc_key)` | Connects an IPC event port to an inter-process event queue identified by `ipc_key`. Returns `CELL_OK`, `EINVAL` (`ipc_key == 0` or non-IPC port), `ESRCH` (unknown port or queue key), `EISCONN`, or `EPERM`. Sources: PSL1GHT, RPCS3 `sys_event.h`. | `tested-safe` (called only with `SYS_EVENT_PORT_ID_INVALID` and invalid/nonexistent IPC keys; must return error) |
