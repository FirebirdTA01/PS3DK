# hello-lv2-internal-1

Observed runtime probes for Batch 1 of the provisional internal LV2 register
interfaces documented in `docs/sdk/lv2-internal-syscalls.md`.

## Probed calls

1. `sys_process_get_sdk_version(self_pid, &sdk_ver)` (syscall 25) — invoked
   twice with two distinct initial sentinels (`0x5a5a5a5a`, `0xa5a5a5a5`);
   requires `CELL_OK` and a consistent non-sentinel value written on both calls.
2. `sys_overlay_get_sdk_version(SYS_OVERLAY_ID_INVALID, &ovlm_ver)` (syscall
   456) — invoked with an invalid overlay ID and a sentinel output buffer;
   `ESRCH`/`EINVAL` validates, `ENOSYS`/`EPERM` reports unavailable, and `0`
   with an untouched sentinel (emulator `NULL_FUNC`) reports stub.
3. `sys_event_port_connect_ipc(SYS_EVENT_PORT_ID_INVALID, 0)` (syscall 140) —
   invalid port + zero IPC key; must fail with an error (`EINVAL`/`ESRCH`
   validates; `ENOSYS`/`EPERM` reports unavailable; `CELL_OK` fails).
4. `sys_event_port_connect_ipc(SYS_EVENT_PORT_ID_INVALID, 0x5053335443495043ULL)`
   (syscall 140) — invalid port + nonexistent IPC key.

## Calls intentionally not run (`not-run`)

`sys_process_wait_for_child` (2), `sys_process_get_status` (4),
`sys_process_detach_child` (5), `sys_process_kill` (19), and
`sys_process_wait_for_child2` (23) are never invoked at runtime; they are
verified at compile time and via `objdump -d` `r11` inspection by
`tests/sdk/lv2-internal-1-test.sh`.

## Verdicts

- `LV2_INT1_OK validated=4 unavailable=0 stub=0` — all probes functionally validated
- `LV2_INT1_UNAVAILABLE validated=<v> unavailable=<u> stub=<s>` — zero failures,
  one or more probes returned unavailable or emulator-stub
- `LV2_INT1_FAIL fails=<f> ...` — unexpected failure or missing output write (exit 1)
