# debug/

| Sample | Validates | Status |
|---|---|---|
| `hello-debug-rpcs3` | a small program to practise GDB on in RPCS3 (the target stops at `accumulate()` for `bt` / `info locals` / `print *p`) |  |
| `hello-control-console` | `libcontrol_console` batch 1: a TTY connection with scripted input, an application command, a recurring task, a batch, removal; prints `CTLCON1_OK` | console |
| `hello-control-console-2` | `libcontrol_console` batch 2: variables of several types in two groups (one namespaced), `print`, `set`, a validator, the numeric validator, `_dump_variables`, removal; prints `CTLCON2_OK` | console |
