# Tool guides

Every tool the SDK installs, and where its guide is. On Linux the host tools are
in `$PS3DEV/bin` (mirrored to `$PS3DK/bin`); in the Windows release they are
`.exe` files in `%PS3DK%\bin`. The cross-compilers are under `ppu/bin` and
`spu/bin`.

## Compilers, binutils and build integration

| Guide | Covers |
|---|---|
| [toolchain.md](toolchain.md) | PPU and SPU GCC, binutils, PPU GDB, the ILP32 default and `-mlp64`, multilibs, flags, environment variables, `setup.cmd`, the short `ppu-*` / `spu-*` names, the CMake toolchain files, the `ps3-self` helpers (`ps3_add_self`, `ps3_bin2s`, shaders), and building without CMake |
| [../building.md](../building.md) | Building the toolchain and SDK from source, WSL2, and the Windows release cross-build |

## Host tools

| Tool | Guide | What it is for |
|---|---|---|
| `rsx-cg-compiler` and its shader archive packer | [rsx-cg-compiler.md](rsx-cg-compiler.md) | Cg vertex and fragment shader compiler for the RSX (the recommended shader compiler) |
| `sfo`, `sfo-gui` | [sfo.md](sfo.md) | Create, inspect, validate and edit `PARAM.SFO` |
| `pkg`, `make_self_npdrm`, `package_finalize` | [pkg.md](pkg.md) | Installable `.pkg` packages and the `ps3_add_pkg` CMake helper |
| `prx-gen` | [prx-gen.md](prx-gen.md) | Build and check loadable PRX / SPRX modules; `ps3_add_prx` and importers |
| `nidgen` | [nidgen.md](nidgen.md) | NIDs, export lists and import stub archives |
| `sprxlinker` | [sprx-linker.md](sprx-linker.md) | Post-link fix-up of an executable's import tables, before signing |
| `spu-elf-to-ppu-obj` | [spu-elf-to-ppu-obj.md](spu-elf-to-ppu-obj.md) | Wrap an SPU program into a PPU object; `ps3_add_spu_image` |
| `make_sdata` | [make-sdata.md](make-sdata.md) | SDATA files for `cellFsSdataOpen`; `ps3_make_sdata` |
| `psarc` | [psarc.md](psarc.md) | Create, list and extract PSARC archives |
| `vagconv` | [vagconv.md](vagconv.md) | Convert between WAV (PCM 16-bit) and VAG (SPU ADPCM) |
| `vag-gui` | [vag-gui.md](vag-gui.md) | The same in a window: hear the encoded sound and its loop before the export |
| `gtfconv` | [gtfconv.md](gtfconv.md) | Convert between GTF texture files and DDS |
| `pamftool` | [pamftool.md](pamftool.md) | Inspect, extract, create and rebuild PAMF (PlayStation Advanced Media Format) files |
| `pamf-gui` | [pamf-gui.md](pamf-gui.md) | The same in a window: check the inputs of a PAMF and look into one; it cannot write files yet |
| `cellOvisConfigAuto`, `cellOvisMkLdscript` | [ovis.md](ovis.md) | SPU overlay support |
| `abi-verify` | [abi-verify.md](abi-verify.md) | Check PPU objects against the ABI contract |
| `ps3dk-run`, PS3DK Loader | [ps3dk-run.md](ps3dk-run.md) | Run a SELF on a console over the network: loader PKG, pairing, file upload, the run hook and its check, watchdog |
| `coverage-report` | [coverage-report.md](coverage-report.md) | SDK export coverage matrix ([../coverage.md](../coverage.md)) |
| `make_self`, `fself`, `bin2s` | [toolchain.md](toolchain.md#the-ps3-self-helper-module) | SELF signing and data embedding, driven by `ps3_add_self` and `ps3_bin2s` |
| `cgcomp` | [toolchain.md](toolchain.md#shaders) | Legacy PSL1GHT shader compiler, bundled for older Makefiles |

## Profiler

The profiler runtime and its PC tools have their own guide:
[../profiler-guide.md](../profiler-guide.md).

## Deprecated

- **`psgl-shader-builder`** is deprecated in favour of `rsx-cg-compiler`. It is
  kept as a wrapper for one release: it still accepts
  `psgl-shader-builder <rsx-cg-compiler> <state.txt> <shaders.bin> [work-dir]`
  (the work directory is ignored), prints
  `psgl-shader-builder: deprecated, use: rsx-cg-compiler --psgl-ffp-library <state.txt> -o <shaders.bin>`,
  runs that command and exits with its status. Use the replacement directly:

  ```sh
  rsx-cg-compiler --psgl-ffp-library state.txt -o shaders.bin
  ```

  See [rsx-cg-compiler.md](rsx-cg-compiler.md).

- **`tools/psgl/glsl_subset_to_cg.py`** is a sample helper, not a GLSL
  compiler. `glsl_subset_to_cg.py <vertex|fragment> <input.glsl> <output.cg>`
  checks the input for the tokens of one known vertex shader and one known
  fragment shader and writes a fixed Cg equivalent; it does not parse GLSL. Its
  only user is `samples/toolchain/hello-psgl-glsl-object`. Write shaders in Cg
  and compile them with [rsx-cg-compiler](rsx-cg-compiler.md).
