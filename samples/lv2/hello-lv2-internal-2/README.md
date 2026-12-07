# hello-lv2-internal-2

Observed runtime probes for Batch 2 of the provisional internal LV2 register
interfaces documented in `docs/sdk/lv2-internal-syscalls.md`.

## Probed calls

1. `sys_io_buffer_allocate(0xffffffffU, &block)` (syscall 626) — invalid pool
   handle with sentinel `block = 0x5a5a5a5aU`; requires rejection (`ESRCH`/`EINVAL`)
   without modifying `block` (`ENOSYS`/`EPERM` reports unavailable; `CELL_OK`,
   `EFAULT`, or overwriting `block` fails).
2. `sys_io_buffer_free(0xffffffffU, 0)` (syscall 627) — invalid pool handle;
   requires rejection (`ESRCH`/`EINVAL`; `ENOSYS`/`EPERM` reports unavailable).

## Calls intentionally not run (`not-run`)

`sys_io_buffer_create` (624), `sys_io_buffer_destroy` (625),
`sys_trace_allocate_buffer` (67), `sys_trace_free_buffer` (68),
`sys_trace_create2` (69), and `sys_trace_create2_in_cbepm` (77) are verified at
compile time and via `objdump -d` `r11` inspection by
`tests/sdk/lv2-internal-2-test.sh`.

## Verdicts

- `LV2_INT2_OK validated=2 unavailable=0` — both invalid-handle probes validated
- `LV2_INT2_UNAVAILABLE validated=<v> unavailable=<u>` — zero failures, one or
  more calls unavailable (`ENOSYS`/`EPERM`)
- `LV2_INT2_FAIL fails=<f> ...` — unexpected failure or sentinel corruption (exit 1)
