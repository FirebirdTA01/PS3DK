# Samples

Minimal programs that check the toolchain, PSL1GHT, and the platform ABI.
One concept per sample; big examples go elsewhere.

Samples are grouped by subsystem.  New subsystems (audio, pad, network,
video, spurs, …) will get their own subdirectory when the first sample
for them lands.

## Categories

| Category | Samples | Scope | Details |
|---|---:|---|---|
| `PSL1GHT` | 21 | Upstream PSL1GHT sample ports | [`PSL1GHT/README.md`](PSL1GHT/README.md) |
| `audio` | 5 | cellAudio mixer + cellAudioOut discovery | [`audio/README.md`](audio/README.md) |
| `codec` | 14 | Codec decode/encode surfaces (pngenc, jpgdec, sail, …) | [`codec/README.md`](codec/README.md) |
| `dbgfont` | 1 | cellDbgFont on-screen text overlay | [`dbgfont/README.md`](dbgfont/README.md) |
| `debug` | 1 | Debugger / GDB practice sample | [`debug/README.md`](debug/README.md) |
| `font` | 2 | System font (cellFont) rendering | [`font/README.md`](font/README.md) |
| `fw` | 4 | Firmware (FW) framework validation samples | [`fw/README.md`](fw/README.md) |
| `gcm` | 42 | RSX / cellGcm graphics (libgcm + libgcm_cmd + librsx) | [`gcm/README.md`](gcm/README.md) |
| `input` | 3 | Keyboard / mouse / GEM / DualShock 3 input | [`input/README.md`](input/README.md) |
| `lv2` | 20 | lv2 syscall primitives (threading, synchronisation) | [`lv2/README.md`](lv2/README.md) |
| `network` | 13 | Networking module load + API validation tests | [`network/README.md`](network/README.md) |
| `profiling` | 10 | Profiler probes + benchmark drivers | [`profiling/README.md`](profiling/README.md) |
| `sprx` | 3 | Relocatable modules (PRX/SPRX) and their loaders | [`sprx/README.md`](sprx/README.md) |
| `spu` | 6 | SPU toolchain + PPU/SPU interop | [`spu/README.md`](spu/README.md) |
| `spurs` | 15 | libspurs sync primitives + Spurs task runtime | [`spurs/README.md`](spurs/README.md) |
| `sysutil` | 41 | sysutil callbacks, dialogs, save/game/system data | [`sysutil/README.md`](sysutil/README.md) |
| `toolchain` | 31 | Toolchain + ABI validation tests | [`toolchain/README.md`](toolchain/README.md) |
| `util` | 1 | Self-contained PPU utility libraries (hash) | [`util/README.md`](util/README.md) |
| `vision` | 1 | Camera (Eye) capture + GCM presentation | [`vision/README.md`](vision/README.md) |

## Status column

The per-subsystem README tables carry a **Status** column.  Its values mean:

- **green** — the sample builds in the sample sweep for its ABIs.  On its own
  this claims no run; read it together with the rest of the row (and the sample's
  own README) to see what was actually executed.
- **RPCS3 runtime-verified** — the sample was run in RPCS3 and its self-check
  passed there.  This names the environment, not a specific run.
- **API-verified** — only the API surface was exercised (for example under
  RPCS3), not the rendered or hardware result.
- A blank cell — no result is claimed yet.

A claim about a **console / hardware** run always names the run: the console
model, the date, and the verdict marker the sample printed (for example
"Measured on a retail PS3 slim (2026-12-05): `CAMERA_EVENTS_OK`").  An
emulator result is not a hardware claim.

## Ideas for growth

Planned additions follow the same per-subsystem pattern.  Representative
near-term candidates:

- **`audio/`** — `cellAudio` port open / mix bus / stop
- **`pad/`** — `cellPad` init + poll + actuator (force-feedback)
- **`net/`** — `cellNetCtl` link check, HTTPS GET via mbedTLS + libcurl
- **`video/`** — `cellVideoOut` mode detection + resolution switch

Each new subsystem gets its own subdirectory; new samples within an
existing subsystem drop into the relevant directory.

## What `toolchain/hello-ppu-abi-check` checks

It is the ABI measurement: if it regresses, our output drifted from the
system loader's expectations.

- **`.sys_proc_param` section size** is 0x24 (36 bytes), 8-byte aligned.
- **Magic** `0x13bcc5f6`.
- **Version** `0x00330000` (firmware 3.30+ layout).  PSL1GHT's historical
  `0x00009000` is rejected by the retail PS3 loader on firmware 3.30+;
  RPCS3 is permissive enough to let either through, so passing on RPCS3
  is necessary but not sufficient.
- **Struct** has 9 fields including the trailing `crash_dump_param_addr`.
- **Allocator** — 8 × 32 KiB blocks through `malloc → _malloc_r → sbrk →
  _sbrk_r (libsysbase) → __syscalls.sbrk_r`, zero-verified `calloc`,
  `realloc` grows.
- **stdio** — every `printf` routes through `_write_r` →
  `__syscalls.write_r` (installed by PSL1GHT crt1).

Run under RPCS3 with `--no-gui`; a passing run ends with `result: PASS`.

Hex dump under `powerpc64-ps3-elf-objdump -s -j .sys_proc_param hello-ppu-abi-check.elf`:

```
 xxxxx 00000024 13bcc5f6 00330000 ffffffff  ...$.....3......
 xxxxx 000003e9 00010000 00100000 00000000  ................
 xxxxx XXXXXXXX                             ....
```

Fields in order: size=36, magic, version=VERSION_330, sdk_version=UNKNOWN,
prio=1001, stacksize=0x10000, malloc_pagesize=1M, ppc_seg=DEFAULT,
crash_dump_param_addr=low 32 bits of `__sys_process_crash_dump_param`'s
OPD address (the sample defines the callback; omitting it leaves this
word at 0, which is the "no callback" value).

## Building

Samples build with **CMake**.  Each sample is a standalone project:

```bash
source ../../../scripts/env.sh     # exports PS3DEV, PS3DK
cd samples/toolchain/hello-ppu-c++17
cmake -S . -B cmake-build -DCMAKE_TOOLCHAIN_FILE=../../../cmake/ps3-ppu-toolchain.cmake -G Ninja
cmake --build cmake-build
```

For runs through the PS3DK loader, add `-DPS3_LOADER_HOOK=ON` to the CMake
configure command. The hook sends output and exit status to the loader.
Keep the default `OFF` for standalone runs and any program you give to others.
Projects that include PSL1GHT's `ppu_rules` can use `make -B PS3_LOADER_HOOK=ON`.
The freestanding kernel payload has no C runtime and cannot use the loader.

When adding a CMake sample, list its programs in
`tests/sdk/loader-hook-samples.txt` in the source repository.

Final artefacts land under the build directory (`cmake-build/` in the example
above), keeping sample source trees completely clean across different ABIs.
To restore the legacy layout where outputs land next to `CMakeLists.txt`, set
`set(PS3_SELF_OUTPUT_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")` in your `CMakeLists.txt`
or pass `OUTPUT_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"` to `ps3_add_self` / `ps3_add_prx`.
An explicit `OUTPUT` path to `ps3_add_prx` takes precedence over those directory
settings. The PNG sample keeps its boot asset beside the selected SELF output.

`scripts/sweep-samples.ps1` retains each complete build in its named run directory.
It refuses older installed helpers that still use source-directory defaults.
Pass that exact run directory to `scripts/boot-sweep.ps1 -sweepDir`; artifact lookup
does not fall back to source files or another run.

Each sample produces three artefacts:

| Artefact | Target | How to launch |
|---|---|---|
| `<sample>.elf` | Stripped PPU ELF | `ps3load` / GDB against RPCS3's gdbstub / `rpcs3 cmake-build/<sample>.elf` |
| `<sample>.self` | CEX-signed SELF | `rpcs3 --no-gui cmake-build/<sample>.self` |
| `<sample>.fake.self` | Fake-signed SELF | `ps3load` over LAN / XMB install on CFW hardware |

- **RPCS3 (quick iteration):** `rpcs3 --no-gui cmake-build/<sample>.self` boots directly (stdout in terminal and `~/.cache/rpcs3/TTY.log`).
- **Hardware via `ps3load`:** `PS3LOADIP=<console IP> ps3load <sample>.fake.self` over LAN on CFW.
- **Hardware via Package Installer:** `ps3_add_pkg(<target> CONTENTID <id>)` builds `.pkg` automatically. See top-level [README.md](../README.md) for manual packaging steps.

## Retest matrix after major rebuilds

After any rebuild of binutils / GCC+newlib / PSL1GHT, the three canonical
green samples must still link and (where possible) run:

1. `toolchain/hello-ppu-c++17` — toolchain validation test.
2. `toolchain/hello-ppu-abi-check` — ABI measurement.
3. PSL1GHT's own `sample/` tree — verifies downstream homebrew still
   compiles against the modernised headers.

A rebuild isn't "done" until all three still pass.

## Contributing a new sample

1. Pick (or create) the right subsystem directory.
2. Create `<subsystem>/<name>/` with `CMakeLists.txt` and `source/main.c` (or `.cpp`).
3. The `CMakeLists.txt` boilerplate is short — `cmake_minimum_required`,
   `project(<name> C [ASM])` (add `ASM` if `bin2s` / shader / SPU
   embedding is involved), `include(ps3-self)`, `add_executable`,
   `target_link_libraries`, then `ps3_add_self(<target>)`.  Copy from a
   neighbouring sample with similar requirements.  For embedded SPU
   code, call `ps3_add_spu_image(<target> NAME <name> SOURCES ...)`
   instead of maintaining a `spu/` subdir.
4. Add a row in the relevant `<subsystem>/README.md` table with what it validates.
5. Keep samples minimal — one concept per sample.  Big examples go elsewhere.
6. If the sample exercises an ABI boundary, document the hex-dump shape
   it expects so future regressions are visible in `objdump -s`.
