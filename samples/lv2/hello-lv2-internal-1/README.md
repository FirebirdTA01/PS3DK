# hello-lv2-internal-1

Safe runtime check for Batch 1 of the internal LV2 system-call wrappers
documented in `docs/sdk/lv2-internal-syscalls.md`.

## Calls exercised (`tested-safe` only)

1. `sys_process_get_sdk_version(self_pid, &sdk_ver)` (syscall 25) — read-only
   query on the calling process PID with a valid output pointer.
2. `sys_overlay_get_sdk_version(SYS_OVERLAY_ID_INVALID, &ovlm_ver)` (syscall 456)
   — read-only query with an invalid overlay ID and a valid writable buffer.
3. `sys_event_port_connect_ipc(SYS_EVENT_PORT_ID_INVALID, 0)` (syscall 140) —
   invalid port + zero IPC key; must return an error (`EINVAL`/`ESRCH`/`EPERM`/`ENOSYS`).
4. `sys_event_port_connect_ipc(SYS_EVENT_PORT_ID_INVALID, 0x5053335443495043ULL)`
   (syscall 140) — invalid port + nonexistent IPC key; must return an error.

## Calls intentionally not run (`not-run`)

`sys_process_wait_for_child` (2), `sys_process_get_status` (4),
`sys_process_detach_child` (5), `sys_process_kill` (19), and
`sys_process_wait_for_child2` (23) are never invoked at runtime; they are
verified at compile time and via `objdump -d` `r11` inspection by
`tests/sdk/lv2-internal-1-test.sh`.

Prints `LV2_INT1_OK checks=4` on pass, or `LV2_INT1_FAIL <detail>`.
