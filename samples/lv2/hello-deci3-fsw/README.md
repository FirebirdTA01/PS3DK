# hello-deci3-fsw

Safely exercises the seven documented development-hardware LV2 system calls in
`<sys/deci3.h>` (`sys_deci3_open`, `sys_deci3_create_event_path`,
`sys_deci3_send`, `sys_deci3_receive`, `sys_deci3_close` — syscalls 880–884)
and `<sys/fsw.h>` (`sys_fsw_connect_event`, `sys_fsw_disconnect_event` —
syscalls 633–634).

## What it checks

1. Creates a local LV2 event queue (`sys_event_queue_create`).
2. Calls `sys_fsw_connect_event` and `sys_fsw_disconnect_event`.
3. Calls `sys_deci3_open` (using local vendor protocol `0xe0000001`),
   `sys_deci3_create_event_path`, `sys_deci3_send`, `sys_deci3_receive`, and
   `sys_deci3_close`.
4. Destroys the local event queue cleanly.
5. Verifies every call returns either `CELL_OK` / `SYS_DECI3_OK` or a
   documented not-available / `ENOSYS`-style error without crashing (and
   requires `CELL_OK` when closing/disconnecting a handle that actually
   succeeded).
6. Prints `SYSDEV_OK checks=7` on pass, or `SYSDEV_FAIL <detail>`.
