# hello-lv2-internal-3

Observed runtime probe for Batch 3 of the provisional internal LV2 register
interfaces documented in `docs/sdk/lv2-internal-syscalls.md`.

## Probed call

1. `sys_rsx_memory_free(0xffffffffU)` (syscall 669) — invalid handle probe;
   retail PS3 returns `0x80010002` (`EINVAL`), RPCS3 returns `0x80010004`
   (`ENOMEM`).  `ENOSYS`/`EPERM` reports unavailable; `CELL_OK` or unexpected
   errors fail.

## Calls intentionally not run (`not-run`)

All six `_sys_prx_*` calls (485, 488–490, 498–499) and the remaining eleven
`sys_rsx_*` calls (666–668, 670–677) are verified at compile time and via
`objdump -d` `r11` inspection by `tests/sdk/lv2-internal-3-test.sh`.

## Verdicts

- `LV2_INT3_OK validated=1 unavailable=0` — invalid-handle rejection validated
- `LV2_INT3_UNAVAILABLE validated=0 unavailable=1` — syscall unavailable (`ENOSYS`/`EPERM`)
- `LV2_INT3_FAIL fails=1 ...` — unexpected failure or `CELL_OK` on invalid handle (exit 1)
