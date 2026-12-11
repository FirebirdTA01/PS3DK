# Dynamic loading (`dlfcn.h`)

`#include <dlfcn.h>`, in `librt` (linked by default). PPU only.

On lv2, the unit of dynamic loading is a PRX module (`.sprx`). `dlfcn.h`
gives ported code the usual interface on top of it:

- `dlopen` loads and starts a module;
- `dlsym` finds what it exports, by name;
- `dlclose` stops and unloads it.

## The calls

| Call | What it does |
|---|---|
| `dlopen(path, mode)` | `sys_prx_load_module` then `sys_prx_start_module` (no start arguments). Opening a path already open returns the same handle and raises its count. `dlopen(NULL, ...)` returns a handle that searches every module opened with `dlopen`. |
| `dlsym(handle, name)` | the export called `name`, or NULL. `RTLD_DEFAULT` (NULL) searches every open module. |
| `dlclose(handle)` | lowers the count. At zero it stops (`sys_prx_stop_module`) and unloads the module. Returns 0, or -1 for a handle that is not open. |
| `dlerror()` | the calling thread's last error message, once, then NULL. |

The mode flags (`RTLD_LAZY`, `RTLD_NOW`, `RTLD_GLOBAL`, `RTLD_LOCAL`) are
accepted. Binding always happens at load time, and symbols are always
local to the handle.

## How `dlsym` finds a name

A PRX exports libraries, and each export carries a 32-bit NID instead of a
name. Stub libraries make the NID from the name: the first four bytes of
SHA-1(name followed by a fixed 16-byte suffix), read little-endian. This is
the same rule `tools/nidgen` uses. `dlsym` hashes the name the same way and
looks for that NID among the module's exported functions and variables. It
reads them from the module's version-2 module info (its `libent` tables).

This finds every export whose NID is the hash of its name, which is how
exports are normally made (`exports.yml` with no explicit NID, or an
explicit NID equal to the hash). An export given an arbitrary NID cannot be
found by name.

A function comes back as the module's own descriptor, an 8-byte entry/TOC
pair. Both of this toolchain's ABIs call through 8-byte descriptors, so cast
the result to a function pointer of the right type and call it, under ILP32
or `-mlp64`. A variable comes back as its address.

The main program has no export table, so `dlsym` cannot find the
program's own symbols.

## Costs

- `dlopen` loads and relocates a whole module, and runs its `module_start`.
  Do it once, not per frame.
- Each `dlsym` asks lv2 for the module info and walks its export tables.
  Look a symbol up once and keep the pointer.

## When to use it

Use it for code being ported that loads plug-ins with `dlopen`/`dlsym`, and
for loading a module chosen at run time without linking its stub library.
Native code that knows its modules at build time is simpler with a stub
library (`ps3_prx_stub_library`): the calls are then ordinary function calls.

## Status

Verified on RPCS3. `samples/sprx/module-export` builds `sample-dlfcn-loader`
(ILP32) and `sample-dlfcn-loader-lp64`, which load the sample module and
check the following, printing `DLFCN_OK`:

- calls through `dlsym` results;
- reference counting;
- `RTLD_DEFAULT` and `dlopen(NULL)`;
- the error paths;
- a reload after `dlclose`.

**Not yet verified on the console.** The first console run of the ILP32
loader, on 2026-12-11, hung the PS3 right after the program started. That
run handed `dlopen` the fake-signed `.fake.sprx`. Earlier console runs of
this SDK's modules loaded the real-signed `.sprx` and worked, for example the
VSH plugin sample started and stopped by its loader on 2026-11-25. So the
fake-signed module is the leading suspect, but this is not yet confirmed.
Use the real-signed `.sprx` on a console. The sample now looks only for the
real-signed `.sprx` next to the program, and tries the `.fake.sprx` only
under `/app_home`, which is where an RPCS3 run finds it.
