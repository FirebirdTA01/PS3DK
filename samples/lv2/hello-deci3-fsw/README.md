# hello-deci3-fsw

Exercises the seven development-hardware LV2 system calls in `<sys/deci3.h>`
(`sys_deci3_open`, `sys_deci3_create_event_path`, `sys_deci3_send`,
`sys_deci3_receive`, `sys_deci3_close` — syscalls 880–884) and `<sys/fsw.h>`
(`sys_fsw_connect_event`, `sys_fsw_disconnect_event` — syscalls 633–634).

## What it checks

1. Creates a local LV2 event queue (`sys_event_queue_create`).
2. Calls `sys_fsw_connect_event` and `sys_fsw_disconnect_event`.
3. Calls `sys_deci3_open` (using local vendor protocol `0xe0000001`),
   `sys_deci3_create_event_path`, `sys_deci3_send`, `sys_deci3_receive`, and
   `sys_deci3_close`.
4. Destroys the local event queue cleanly.
5. Evaluates the whole sequence with a state-aware judge (`deci3_fsw_judge.h`):
   fails unexpected errors on valid inputs (such as `EFAULT` or `EINVAL`),
   requires `sid` to be written when `sys_deci3_open` returns `0`, requires
   clean teardown when a handle actually opened/connected, and separates
   `ENOSYS` / hardware-unavailable outcomes from functional validation:
   - `SYSDEV_OK validated=7 unavailable=0 stub=0` — all 7 calls functionally validated
   - `SYSDEV_UNAVAILABLE validated=<v> unavailable=<u> enosys=<e> stub=<s>` —
     zero failures, one or more calls unavailable (`ENOSYS`/devkit-only) or
     returned `0` from an emulator stub without writing `sid`
   - `SYSDEV_FAIL fails=<f> ...` — unexpected error or state mismatch (exit 1)
