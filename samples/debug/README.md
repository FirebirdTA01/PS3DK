# debug/

| Sample | Validates | Status |
|---|---|---|
| `hello-debug-rpcs3` | a small program to practise GDB on in RPCS3 (the target stops at `accumulate()` for `bt` / `info locals` / `print *p`) |  |
| `hello-control-console` | `libcontrol_console` batch 1: a TTY connection with scripted input, an application command, a recurring task, a batch, removal; prints `CTLCON1_OK` | console |
| `hello-control-console-2` | `libcontrol_console` batch 2: variables of several types in two groups (one namespaced), `print`, `set`, a validator, the numeric validator, `_dump_variables`, removal; prints `CTLCON2_OK` | console |
| `hello-control-console-5` | `libcontrol_console` screenshot plugin with PSGL: `cellConsoleScreenShot` and the `screenshot` command, both files read back and every pixel checked; prints `CTLCON5_OK` | console |
| `hello-control-console-3` | `libcontrol_console` batch 3: frame and memory performance tables published every frame and read by a scripted host (`perf_data_set_list`, `perf_list`, `perf_group_list`, `perf_data`), plus the framed `_dump_commands` and `_compatibility`; prints `CTLCON3_OK` | console |
| `hello-control-console-4` | `libcontrol_console` batch 4: the TCP console server, exercised by the application itself as a loopback client (greeting, a command, `set`/`print`, an unknown command); prints `CTLCON4_OK` | RPCS3 (console pending) |
