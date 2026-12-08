# hello-lv2-internal-4

Observed runtime probes for Batch 4 of the provisional internal LV2 register
interfaces documented in `docs/sdk/lv2-internal-syscalls.md`.

## Probed calls

1. `sys_storage_get_device_info(0ULL, info_buf)` (syscall 609) — invalid device
   ID `0` with sentinel-filled 128 B buffer (`0xA5`).  Retail PS3 returns
   `0x80010002` (`EINVAL`) with sentinel intact (validated); RPCS3 returns `0`
   (reported as emulator stub, not functional validation).
2. `sys_storage_report_devices(0, 0, 0, dev_ids)` (syscall 611) — zero-count
   query with sentinel-filled output array (`0x5a5a5a5a5a5a5a5aULL`).  Retail
   PS3 returns `0x80010004` (`ENOMEM`) and RPCS3 returns `0x80010002` (`EINVAL`),
   both leaving the sentinel intact.

## Calls intentionally not run (`not-run`)

The remaining 20 `sys_storage_*` calls, `sys_gamepad_ycon_if` + 10
`_sys_gamepad_ycon_*` packet wrappers (621), and `sys_bdemu_send_command` (699)
are verified at compile time and via `objdump -d` `r11` inspection by
`tests/sdk/lv2-internal-4-test.sh`.

## Verdicts

- `LV2_INT4_OK validated=2 unavailable=0 stub=0` — both rejection probes validated
- `LV2_INT4_UNAVAILABLE validated=<v> unavailable=<u> stub=<s>` — zero failures,
  one or more probes returned unavailable or emulator-stub
- `LV2_INT4_FAIL fails=<f> ...` — unexpected failure or sentinel corruption (exit 1)
