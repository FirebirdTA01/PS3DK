# sprx/

Relocatable modules (`ps3_add_prx`) and the programs that load them; see
[docs/tools/prx-gen.md](../../docs/tools/prx-gen.md).

| Sample | Validates | Status |
|---|---|---|
| `module-export` | Module identity and entry points declared in C (`SYS_MODULE_INFO`, `SYS_MODULE_START`, `SYS_MODULE_STOP`), one exported library checked by `ps3_prx_export_roundtrip`, a loader that starts, calls, stops and unloads it, and `sample-dlfcn-loader` / `sample-dlfcn-loader-lp64`, which reach the same module through `dlopen`/`dlsym`/`dlclose` | **green** + RPCS3 runtime-verified (DLFCN_OK for both dlfcn loaders); on the console the first dlfcn run, given the `.fake.sprx`, hung the PS3 (2026-12-11); real-signed `.sprx` modules of this SDK have loaded on the console before (VSH plugin sample, 2026-11-25) |
| [`module-segments`](module-segments/README.md) | The module layout retail Lv-2 needs (issue #137): code and data segments with the SPU permission bits, `0x1c` export records for two libraries plus the management record, and a `module_start`/`module_stop` that write and read back their own `.data` and `.bss`. The loader prints a verdict per step; ILP32 and LP64 | **green** + RPCS3 runtime-verified; console run pending |
| [`source-exports`](source-exports/README.md) | Exports declared in C and C++ source (`SYS_LIB_DECLARE`, `SYS_LIB_EXPORT`, `SYS_LIB_EXPORT_VAR`), import archives made from the built module, and an imported variable that is read and written; ILP32 and LP64 | RPCS3 and console runs pending |
| [`static-objects`](static-objects/README.md) | Static C++ objects in a module (`ps3_add_prx(... RUNTIME)`): constructors before `module_start`, `atexit` functions and destructors after `module_stop`; ILP32 and LP64 | RPCS3: `STATOBJ_ALL_PASS` in both ABIs; not run on the PS3 yet |
| [`vsh-plugin`](vsh-plugin/README.md) | A VSH plugin for webMAN MOD's `/loadprx.ps3` / `/unloadprx.ps3`: `module_start` starts a worker with `sys_ppu_thread_create` and `module_stop` joins it, each ending with the bare exit system call and (stop) the final stop report when the thread has no caller. The worker logs to `/dev_hdd0/tmp` with `fsync` and counts in `.data` and `.bss`. The loader runs the game-process path twice; builds ILP32 and LP64, RPCS3 rows ILP32 | **green** + RPCS3 runtime-verified (loader path); console runs pending |
