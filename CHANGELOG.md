# Changelog

All notable changes to this project are documented here.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html)
(pre-1.0: minor bumps may include breaking changes; patch bumps are
backward-compatible fixes within the same minor line).

The version stamped into builds is generated from the most recent
`vMAJOR.MINOR.PATCH` git tag plus commits-since-tag — see
[docs/VERSIONING.md](docs/VERSIONING.md) and `scripts/version.sh`.

## [Unreleased]

### Added

- Enable the loader hook for PPU programs with `-DPS3_LOADER_HOOK=ON` in CMake
  or `make -B PS3_LOADER_HOOK=ON` with PSL1GHT. The default is `OFF`.
  The SDK includes the hook sources and prebuilt ILP32 and LP64 archives.
  Tested on a PS3 with the hook: six samples from this SDK, the PSL1GHT port
  `spudma` and a C program that calls `sys_process_exit(0)` directly all return
  to the loader.

### Changed

- `hook-check.py` now finds the object that defines `main` on the program's link line.
- The SDK now includes `.ps3sdk-version` for version checks outside a checkout
  and `tools/ps3dk-run/` for the loader hook and its checks.

### Fixed

- **`vec_splat` of a `vector float` is one instruction on the PPU.** The compiler
  stored the vector, copied one element through an integer register and loaded
  it again, which waits twice on the Cell. The PPU matrix and quaternion
  functions of `vectormath` get 1.8 to 5.7 times as fast with it on a PS3: a
  4x4 matrix product takes 99 cycles instead of 564. Rebuild code that uses
  them to get this.
  gcc-16.x patch 0110. Test: `tests/host/cell-vec-splat-test.sh`.
- **libPSGL keeps raw vertex and fragment programs active across draws and swaps.**
  The first draw could replace them with fixed-function shaders, turning the
  green triangle in `hello-psgl-shader-interface` white. Invalidate a stage's
  program state to restore it, or use `psglInvalidateStates(PSGL_VALIDATE_ALL)`
  to restore both stages.
- **Two LV2 memory samples expect what a PS3 answers, not only what RPCS3 answers.**
  In `hello-ppu-lv2-mmapper`, four invalid calls accept the PS3 code or the RPCS3
  code and print which one came back. `hello-ppu-lv2-vm` uses a 2 MB memory
  container: with 1 MB a PS3 refuses `sys_vm_lock` with 0x8001000a.
- **`hello-ppu-event-flag` waits for its workers before it ends.** It destroyed
  the event flags while a worker could still wait on them, which then printed
  error 80010005.
- **Ten samples no longer hide errors.** Nine samples went on after a system module
  failed to load; they now name the module and stop. `hello-ppu-adec`, `-celp8enc`,
  `-celpenc` and `-pngenc` say "all tests passed" only when every call succeeded.
  `hello-ppu-atrac3multi` and `-atrac3plus` get no sound data on purpose and now
  check for the error codes a PS3 returns for that. `hello-event-port-spu` calls
  0x8001000a by its right name, EBUSY.
- **`hello-ppu-libm-sysnames` passes at `-O3`.** It compared vectors through
  `uint32_t` pointers, which breaks the C aliasing rule; the compiler then left
  zeros in the reference values and 113 of 822 checks failed. The library was
  never wrong. Code of your own that does this needs `memcpy` or
  `-fno-strict-aliasing`.
- **`hello-spu` and `hello-spurs-getters` no longer write past their result.**
  The SPU wrote 16 bytes into a 4-byte variable and 64 bytes into a 56-byte one.
  Both now have the size of the transfer.
- Loader hook: a program with the hook that runs without the PS3DK loader, for
  example in RPCS3, finds its files under `/app_home`.  Until now the hook
  reported every such file as missing when no host served the data.
- **Debug text no longer mixes frames on the default command buffer.**
  Each draw carries its own vertices, and larger text buffers can hold more
  characters. A custom or recorded buffer with too little room for immediate
  text still needs a finish before the next text draw. Drawing text into a
  full buffer without a callback returns an error instead of stopping the
  program.
- **`rsx-cg-compiler` marks an output that a shader never writes as unused.**
  The parameter list of the compiled shader said every `out` parameter was in
  use. Now a write that can never run, for example in `if (0)`, does not count,
  as in the established compiler. The shader code itself is unchanged.
- **A helper function in a shader no longer overwrites a shader output.** When a
  helper had an `out` or `inout` parameter with a semantic, for example
  `out float a : DEPTH`, `rsx-cg-compiler` wrote that output for real. The
  semantic of a helper parameter now has no effect. Shaders with such a helper
  must be compiled again.
- **`rsx-cg-compiler` accepts `DEPR` for `DEPTH` and `PSIZ` for `PSIZE`.** They were
  refused before. A vertex output `TEX<N>` is now recorded as `TEXCOORD<N>`, so a
  lookup by resource finds it.
- **`rsx-cg-compiler` ignores unknown directives in a switched-off block.** A line
  like `#frob` inside `#if 0` stopped the compiler with an error. In code that is
  compiled, an unknown directive is still an error.
- **`rsx-cg-compiler` reads every number form in `#line 30` and `# 30`.** `0x1e`,
  `030` (octal) and `30u` now count as the established compiler counts them. A
  wrong number such as `08` or `30L` is now an error with file and line, and
  `30.5` or `30f` is ignored. Before, only the leading digits were read.
  After a bare `# 0`, an error on the next line is reported at line 65535, and
  the count goes on at 0.
- **The return value of a shader with `out` parameters is in its parameter list.**
  A fragment program like `float4 main(..., out float d : DEPTH) : COLOR` listed
  only `d`. Depth outputs also have the right type there, and the write of an
  `inout` parameter is no longer listed as a second return value.
- **RSX command buffers handle a missing or unsuccessful refill callback.**
  A full buffer could stop the program, write past the end or leave it
  waiting forever. Checked commands now skip a packet that does not fit.
  If the reference packet cannot be written, `rsxFinish` returns without
  waiting and the GPU may still be busy.
- **SPU: two kinds of `-O3` loops no longer give wrong results.**
  A byte stored in a local array at an index only known at run time could go to
  the start of the array. Negating 64-bit integers two at a time took a borrow
  from one into the other. Both are faults of GCC itself that show on the SPU,
  seen at `-O3` only. Negating two 64-bit integers also takes 6 instructions
  instead of 15. No library or sample of this SDK changes. Rebuild SPU code
  that is compiled with `-O3`.
  gcc-16.x patches spu 0062 to 0064. Tests: `tests/sdk/spu-o3-loops-test.sh`
  and `tests/regression/spu-o3-loops`.
- Packaging the same Windows SDK files from the same commit now produces a byte-identical zip regardless of access times or file creation order.
- **libPSGL keeps each context's viewport and scissor when you call `psglMakeCurrent` again.**
  The first device sets the default size. Switching back to a context also
  restores its drawing settings, including blending and color writes.
  Calling `glViewport` before attaching a device no longer crashes.

## [v0.40.0] — 2026-12-31

### Added

- **The Windows SDK contains GDB for PPU programs**, `ppu/bin/powerpc64-ps3-elf-gdb.exe`.  It needs no other DLLs and works with the RPCS3 workflow in [the debugging guide](docs/debugging-rpcs3.md).
- **`vagconv encode --exact-loop` fits a loop to whole VAG blocks.** It adjusts
  the sample rate and reports any silence added before the sound. See the
  [loop guide](docs/tools/vagconv.md#fit-a-loop-to-whole-blocks).

- **`pamf-gui` opens and saves PAMF projects.** Save the video, optional sound,
  rates and output path as a `.pamfproj` on the Create tab. Open it again in the
  window or run `pamftool build` with the same file. See the
  [project guide](docs/tools/pamf-gui.md#save-a-pamf-project).

- **`pamf-gui`: create, inspect, extract and rebuild PAMF files in a window.**  Opens H.264 video
  and optional WAV/LPCM sound to create a PAMF, inspects and extracts chosen streams from a PAMF,
  and rebuilds a PAMF from a template and replacement streams, using the libraries of `pamftool`
  and `project-file`.  Making and writing run in the background with the window locked; asks before
  replacing existing files (naming every file that would be replaced, checking each file's identity
  again before writing), restores old files if a multi-stream write fails partway, refuses to
  overwrite any input (including through links) or non-regular file, and keeps write errors visible
  until dismissed or a new write is tried.  See `docs/tools/pamf-gui.md`.

- **`vag-gui` opens and saves VAG projects.** Open a WAV, AIFF or AIFF-C
  sound, set the loop and output, and save a `.vagproj` for `vagconv build`.
  The editor shows the source and playback rates when a project overrides
  the rate. It asks before discarding settings and refuses to save a project
  when edits or a changed source would give a different sound. See
  [the project guide](docs/tools/vag-gui.md#save-a-vag-project).
- **`pamftool build`: a PAMF from a project file.**  A `.pamfproj` file beside the sources names the
  video, the sound, the settings and the output of one `create`, with paths that work on Windows and
  Linux.  The sound may be a WAV file (48 kHz, 16 bit, stereo).  An unknown, doubled or wrong entry is
  refused with its line and column.  `create` and `build` write beside the output, so an old file stays
  when something fails.  See `docs/tools/pamftool.md`.

- **Sample `hello-ppu-vag`, and `ps3_add_vag` for CMake.**  The sample loads VAG files, decodes them on
  the PPU and plays them through `cellAudio`, without and with a loop; it compares its samples with
  `vagconv decode` first.  The sound, its generator and the project files are included.
  `ps3_add_vag(<project.vagproj>)` makes the VAG files of a `vagconv` project file in any CMake build,
  and makes them again when the sound or the project changes.  See `docs/tools/vagconv.md`.
  The sample ran on a PS3.

- **Sample `hello-spu-vag`: up to 64 VAG voices on one SPU.**  Each voice has its own pitch, gains and
  loop.  The SPU program and the PPU share the decoder and the mixer; the sample compares both, and the
  SPU with `vagconv decode`, before it plays, and prints how long 1, 16 and 64 voices take.  It ran
  on a PS3.

- **`libmstream`: VAG streams play.**  A stream with the input type `CELL_MS_ADPCM` was accepted and stayed
  silent; now it sounds, decoded on the SPU, with one or two channels.  The samples follow the platform's
  arithmetic, not that of `vagconv decode`.  `cellMSStreamSetInfo` refuses more than two channels and an
  `initialOffset` outside 0 to 511.
  Guide: `docs/sdk/libmstream.md`; sample: `samples/audio/hello-mstream-vag`, with loops, notes that close
  themselves and an echo effect of its own.  It ran on a PS3, and the sound was heard there.

- **Sample `hello-ppu-xmb-icon`: an animated icon on the XMB.**  Its build makes an `ICON1.PAM`
  with `pamftool create` and puts it into the package.  The video and the script that draws it are
  included.  The icon plays on a PS3. The program keeps presenting frames so the
  system can display its message and respond to the OK button.

- **`vag-gui`: VAG sounds in a window.**  Opens a WAV or VAG file, shows its waveform and loop, and plays
  the source, the encoded sound and the join of the loop.  A loop value that is not on a 28-sample block
  is refused with the valid ones beside it.  Exports a mono file or a `_L` / `_R` pair, or all
  samples as one WAV; a VAG can also get only another loop or name, without loss.  Asks before it
  replaces a file, and leaves both old files in place when one of a pair cannot be written.  The `vagconv`
  library has two new parts for it: `vag_info`, and `VagPlayer`, which decodes on through a loop.
  The waveform zooms down to single samples and scrolls; samples are selected with the mouse, keys or
  numbers and played alone, and the loop ends can be dragged.
  Samples can be cut, copied, pasted, deleted, trimmed and replaced by silence, with undo and redo.  The
  loop moves with its samples, and the opened file is never changed.  The window asks before edits or a
  loop that were not exported are lost.  With an opened VAG, edits keep to its 28-sample blocks, so that
  encoding it again loses almost no quality; the window warns when an edit has moved the sound off them.
  Volume, normalize, fades, reverse, mute, invert and removal of a DC offset work on the selection or
  the whole sound; what would clip is refused unless it is allowed.  Stereo becomes mono, and a
  crossfade takes a click out of the loop join.  The sample rate can be changed.
  The export proposes a file name that is not the opened file, and a grey **Export** button says why.
  Guide: `docs/tools/vag-gui.md`.

- **`vagconv encode --channel left|right`: export a single channel of a stereo input.**  In
  single-file mode writes exactly `OUT.vag` (no `_L`/`_R` suffix); with `--out-dir` writes
  `DIR/<stem>_L.vag` or `DIR/<stem>_R.vag` so separate left and right runs build the full pair and
  `--skip-existing` inspects only that one channel.  Bytes match the corresponding file of a full
  stereo run with the same options; mono inputs fail by name with exit status 4 (continuing the
  rest in a batch); the unwritten channel is neither checked nor touched.  See
  `docs/tools/vagconv.md`.

- **`vagconv`: batch `encode` and `decode` with `--out-dir DIR`.**  Convert one or more WAV/AIFF
  or VAG files into an output folder in one command, with `--force` (`-f`) or `--skip-existing`
  controlling existing outputs (refusing the whole batch upfront without either flag, listing the
  first 10 existing paths and the count of any remainder).  Rejects output collisions (naming the
  repeated input when the same input is listed twice for one output, and catching stereo/mono and
  hard-linked outputs) and `--name` before creating `DIR`; honors `--` before dash-prefixed names
  (including `--help`/`--version`); expands `*` and `?` in the last path component on Windows
  (sorted, skipping directories, error on no match); stops if an input's identity cannot be
  verified, refuses non-regular inputs by name, and continues past missing, non-regular, unreadable
  or malformed inputs while keeping every existing input protected, printing a
  `written, skipped, failed` summary with exit status 4 for format-only failures and 1 for I/O or
  path failures.  See `docs/tools/vagconv.md`.

- **`vagconv build`: VAG output from a `.vagproj` project file.**  A `.vagproj` file beside the
  sources names the WAV or AIFF input, output, optional VAG name (up to 16 bytes, no silent cut),
  rate and loop (`"none"`, `"file"`, `"whole"` or `{"start": N, "end": N}`), producing the same
  bytes as `vagconv encode` for mono and stereo.  Unknown, duplicated or malformed entries are
  refused with line and column.  Without `--force` nothing is replaced (not even one file of a
  stereo pair); outputs that refer to the input or project file are always refused, and if putting
  the second file of a pair in its place fails, the message names the file already written.  See
  `docs/tools/vagconv.md`.

- **`vagconv`: AIFF/AIFF-C input, stored loops (`--file-loop`), `--whole-loop`, and `info` on WAV/AIFF.**
  `vagconv encode` and `info` now read 16-bit PCM mono and stereo AIFF and AIFF-C (`NONE` and `sowt`)
  beside WAV, detected by content rather than filename.  `encode --file-loop` takes the forward loop
  from a WAV `smpl` chunk (inclusive end) or AIFF `INST`/`MARK` sustain loop (exclusive marker end);
  `--whole-loop` loops the entire sound; unaligned loops are refused with the nearest valid multiples
  of 28 within the sound, and unsupported loop types (backward, ping-pong, sustain+release, non-zero
  fraction, multiple loops) are refused by name.  Without a loop option, output stays byte-identical
  and a note on stderr mentions any unused stored loop.  See `docs/tools/vagconv.md`.

- **`pamftool create`: a new PAMF from separate streams.**  One progressive H.264 stream and, if
  wanted, one LPCM stream (48 kHz, 16 bit, stereo) become a PAMF without a template: header, times,
  packs and entry points are computed, and `extract` gives the streams back unchanged.  Everything
  else is refused with a message.  Playback on a console has not been tried yet.
  See `docs/tools/pamftool.md`.

- **`libmstream`: a reverb.**  `cellMSFXReverb*` with the effect `reverb`: early reflections and a
  dense tail with settings for the room size, damping, diffusion, pre-delay and the balance of the
  two.  An own design; its loudness over time and its decay are fitted to measurements.
  Heard in part 7 of `samples/audio/hello-mstream-bus-effects`.

- **`rsx-cg-compiler`: more texture functions in fragment programs.**  `texRECTproj`, `tex1Dproj`,
  `tex3Dproj`, `texCUBEproj`; `tex1D`, `tex3D`, `texCUBE` and `texRECT` with `bias` and `lod`; and 100
  typed forms: `x1tex2D` to `x4tex2D` (12-bit fixed point), `f4tex2Dproj`, `h4tex2Dbias` and so on.

- **`rsx-cg-compiler`: sampler arrays in vertex programs.**  `uniform sampler2D s[2]` with
  `tex2D(s[1], uv)` was refused.  The elements that are read take the four vertex texture units in the
  order of their first use, as on the established compiler; the index must be a constant.

- **`rsx-cg-compiler`: structs as `out` and `inout` parameters.**  `void fill(out VertexOut o, ...)` was
  refused for every struct, and so was an `out` array.  The function now works on its own copy, and
  the members go back to the caller's variable when it ends, the arguments from left to right.  The
  argument can be a local or `static` struct, a struct member, the shader's own output or input struct
  or a file-scope uniform, also as an element of an array.  Still refused with a message: a uniform
  struct parameter of `main`, and file-scope uniforms that are arrays or have array members.

- **`rsx-cg-compiler`: local arrays of structs.**  `Light l[2]; l[1].color = c;` was refused in every
  form.  Elements can be read, written, copied, initialized with `{{...}, {...}}` and passed to a
  function, alone or as the whole array.  The index must be known while compiling, as on the
  established compiler: a constant or the counter of an expanded loop.  Still refused with a message:
  an index that the same statement changes, `static` arrays of structs, and arrays of structs with two
  dimensions or as a member of another struct.

- **`rsx-cg-compiler`: `s = Pair(x, y);` on whole structs** works in fragment programs, on a parameter
  of a function and on a `static` struct too.  Before, only a vertex program could do it, on a local
  struct or an output of `main`, and could not return the struct by its name afterwards.

- **`rsx-cg-compiler`: uniform structs copied as a whole.**  `P w = h[1];` from an array of uniform
  structs, `S t = g;` for a struct with an array, and both as function arguments and return values.
  Braces and constructors also fill structs with arrays, `S t = {{a, b}, 2};`.  An array member of a
  uniform struct that one function writes can be read in another.

- **`libmstream`: auxiliary sends and returns.**  `cellMSFXAuxSend*` and `cellMSFXAuxReturn*` with
  the effects `aux_send` and `aux_return`: many sounds can share one effect on another bus.
  Sample for this and the next two: `samples/audio/hello-mstream-bus-effects`.
- **`libmstream`: a compressor for the channels of a bus.**  `cellMSFXMultiCompressor*` with the
  effects `multi_compressor` (on bands) and `multi_compressor_TD` (on samples).  Each channel has
  its own settings and follows the average or the loudest of the channels it listens to.
- **`libmstream`: parametric equaliser, graphic equaliser and level meter.**  Three more
  ready-made effects with their calls: `cellMSFXParaEQ*` (four filters in a row for each
  channel, and the steep low-pass for a bass speaker), `cellMSFXEQ*` (a gain for each of the
  512 bands) and `cellMSFXMeterInit`.
- **`rsx-cg-compiler`: `-DNAME` / `-DNAME=VALUE`.**  A macro can be defined on the command line
  before the source is preprocessed, the way the C compilers take it.  `-DNAME` defines the name to
  `1`, `-DNAME=VALUE` defines it to `VALUE` (the value may be empty), and the separated form
  `-D NAME` is accepted too.  A name that is not a valid identifier is refused with a message and
  exit 1; giving the same name twice keeps the last value and prints a note, and a `#define` of the
  same name written in the source wins over `-D`.  Guide: `docs/tools/rsx-cg-compiler.md`.
- **`libmstream`: six ready-made effects.**  Distortion, soft clip, ring modulator,
  filter (12 kinds), a delay with four taps and a compressor, with their
  `cellMSFX*` calls.  They are installed under `ppu/lib/pic/multistream` as objects to link and as files to
  load.  Guide: `docs/sdk/libmstream.md`; sample:
  `samples/audio/hello-mstream-ready-effects`.
- **`<cell/mstream_effect.h>`: `CellMSEffectInfo` has the fields `half_blocks` and
  `samples`.**  Effects built for the platform read the number of samples from there.
- **`libmstream`: loaded effects run.**  Effects in the slots of streams and buses
  are now part of the sound, on an SPU thread and as a SPURS task, for effects that
  work on samples or on frequencies, with the channel masks of buses and echoes
  that go on after a stream's data.  They get 64 KB of work memory, because effects
  made for the platform use more than the documented 40 KB.
  `<cell/mstream_effect.h>` is the SPU header for writing one.  The larger worker
  starts only when the configuration asks for effect pages.
  Guide: `docs/sdk/libmstream.md`; sample: `samples/audio/hello-mstream-effects`.
- **libmstream: the equaliser of streams, sub-buses and the master bus.**
  `cellMSCoreSetEQ`, `GetEQ`, `SetEQEnable` and `GetEQEnable`, and the ten
  `cellMSEQ*` calls that calculate a curve.  The factors of everything on the way
  to the output multiply.
  Guide: `docs/sdk/libmstream.md`.

- **libmstream: the 13 `cellMSSulpha*` calls**, so that a title that starts the
  Sulpha audio debugger builds and runs.  The library has no link to the PC
  program: the debug link stays unconnected and recording to a file is refused.

- **`gtfconv`: convert between GTF texture files and DDS.**  The GTF layout was
  measured from existing files; the DDS layout is Microsoft's public
  documentation.  Formats: L8, A1R5G5B5, A4R4G4B4, R5G6B5, A8R8G8B8, X8R8G8B8,
  A8L8, DXT1, DXT3, DXT5, G16R16F, A16B16G16R16F, R32F and A32B32G32R32F; 2D
  textures, mipmapped chains, cubes and volumes.  A DDS pixel format is matched
  to its GCM constant by bits **and** masks, never by bits alone.  The GTF
  layout (swizzled or linear) is the caller's choice: by default power-of-two
  sides get the swizzled tight layout and anything else the linear padded one,
  which is what the existing files do, and `--linear` forces the linear one.
  Guide: `docs/tools/gtfconv.md`.
- **`pamftool`: inspect, extract and rebuild PAMF (PlayStation Advanced Media
  Format) files.**  `pamftool info` prints the header, the stream table (type,
  channel, parameters), the presentation times, the mux rate and the entry-point
  tables.  The measured AVC and MPEG-2 bit fields are printed with their names
  (frameMbsOnlyFlag, videoSignalInfoFlag, frame rate code,
  entropyCodingModeFlag, deblockingFilterFlag, minNumSlicePerPictureIdc, nfwIdc,
  maxMeanBitrate, sarWidth/sarHeight with aspect code 255, frame crop offsets,
  colour fields with the videoSignalInfoFlag).  `pamftool extract` writes each
  elementary stream to its own file;
  `pamftool mux --like TEMPLATE.pam OUT.pam STREAM...` rebuilds a PAMF from
  elementary streams, taking the fields that are not established from the
  template.  An existing output file is refused unless `--force` is given.  The
  header layout was measured from existing files; the fields whose meaning is
  not established are printed raw, never guessed.  Guide:
  `docs/tools/pamftool.md`.

### Changed

- **Both compilers are now GCC 16.2.1, branch commit c918cc469; rebuild programs and libraries built with an earlier package.**
  The PPU and SPU compilers are built from one fixed commit of GCC's own 16 release branch
  (c918cc469, 2026-12-31) in place of 16.1.0.  It is not an official GCC release: it is 16.2.0 plus
  the repairs the GCC project has made on that branch since, among them repairs for code that
  16.1.0 could compile with a wrong result at `-O1` and above.  Such code is rare and the
  SDK's own tests did not show it, but the fault gives no message, so the move is made for every
  program.  Two further repairs from the GCC main line that the branch does not have yet (GCC PR 128322
  and PR 128482) are carried as patches.  The compilers print `16.2.1 20261231`.  Objects and libraries from an earlier package
  must be rebuilt: a few internal libstdc++ names used by `std::format` and by the `<chrono>`
  leap second tables are gone, so an old object that uses them no longer links.  Speed against
  16.1.0, measured on a PS3: of 18 PPU loops one is slower (inflate, 1.6 %); of 8 SPU loops two are
  slower (1.7 % and 1.0 %) and one is faster (0.8 %); the others are level.  The reasons are in
  [docs/design/gcc-transition.md](docs/design/gcc-transition.md#the-compiler-version-gcc-1621-branch-commit-c918cc469).
- **A thread that may throw a C++ exception needs at least 16 KiB of stack.**  With `-mlp64` the first
  throw uses about 9 KiB; this is so with the earlier compiler too.  The `pthread` default is 64 KiB.

- **`rsx-cg-compiler` does less work to compile large shaders and emits the same programs.**  Dead code
  elimination indexes the definitions once and removes unused instructions in one pass per block.
  Compiling one large fragment shader took 16.53 billion host instructions, down from 31.34 billion;
  small shaders take about as many as before.

- **`gtfconv`: `--help` prints to standard output and ends with 0**, as the other tools do.

- **`libmstream` mixes several times faster on the PS3.**  Sixteen mono 16-bit streams at 44100 Hz take
  0.70 ms of a 10.67 ms period, down from 3.73 ms in v0.39.0; eight stereo streams take 0.52 ms, down from
  3.39 ms.  With volumes that change in every period they take 0.82 ms and 0.66 ms (v0.39.0: 3.73 and
  3.39).  Times per period: `docs/sdk/libmstream.md`.

- **`rsx-cg-compiler`: what `-O0` and `-O4` do is described as it is.**  The documentation and
  `--help` called `-O4` the level for optimisations that are not safe by default.  It is kept for
  searches that cost compile time and gives the default program today; the documentation says when
  to pass it.  It also said that `-O0` changes the scalar packing only; `-O0` leaves out further
  steps of the fragment back end, and the measured difference is given.  No program changes.

- **`rsx-cg-compiler`: vector constructors take less work to compile.**  To find the one instruction that
  made a value, the compiler built a table of all values in the function each time; now it searches backwards
  from the end.  One large shader takes 48 % fewer host instructions to compile, two others 2 % and 3 %, small
  ones as many as before.  The programs are the same.

- **`rsx-cg-compiler` and `libcgb`: arrays and structs in compact CGB containers.**  Uniform arrays
  were missing from the parameter list of a vertex program, and `a[1]` or `s.x` were flat names that
  PSGL does not find.  The list is a tree now, as on the established compiler, and has only parameters
  the program reads.  `cellCgbMapLookup` and `cellCgbMapGetName` use full names such as `a[1].y`.
  Vertex arrays that are read completely with ascending registers are one entry, `a`: look up `a` and
  add the index.

- **`rsx-cg-compiler`: taking out copies takes less work.**  The step that removes copies between registers
  analysed the whole fragment program again even when the pass before had changed nothing.  It keeps the
  analysis in that case.  Two large shaders take 39 % and 43 % fewer host instructions to compile, small ones
  about as many as before.  The programs are the same.

- **`rsx-cg-compiler`: uniform arrays of `int`, `unsigned int` and `bool`.**  They were refused, with
  or without a default.  They now have the registers and the parameter records of a `float` array, as
  on the established compiler.

- **`rsx-cg-compiler`: partly written uniform arrays as arguments.**  After `u[0] = a;`, passing the
  file-scope array `u` to a function was refused.  The function now gets the written element, and the
  uniform's values for the others.  Also, after a function had written to such an array in a
  run-time `if` while a local variable hid its name, later writes to its other elements were lost.

- **`rsx-cg-compiler`: uniform arrays of one name.**  When a parameter of `main` and a file-scope
  array had the same name, a vertex program listed elements of both as used if either was, and gave
  them registers.  Each now has only its own.

- **`rsx-cg-compiler`: defaults for uniform array parameters.**  `uniform float4 v[2] = {{1, 2, 3, 4},
  {5, 6, 7, 8}}` as a parameter of `main` was refused.  Each element now has its default in the
  parameter table and in the program, as on the established compiler.

- **`rsx-cg-compiler`: folding copies and inlining functions take less work.**  After it folded a copy in a
  fragment program the compiler searched again from the start; now it goes back only as far as something can
  have changed.  Inlining a function no longer copies a table of all swizzles.  Three large shaders take 19 %,
  10 % and 2 % fewer host instructions to compile, small ones as many as before.  The programs are the same.

- **`rsx-cg-compiler`: assignments of whole arrays.**  `r = s;` and `q[0] = q[1];` had no effect,
  without a message.  They now copy the elements, as does `float r[2] = s;`, which was refused.  The
  arrays need the same sizes and element type.

- **`rsx-cg-compiler`: writes to an array parameter that is given a uniform array.**  In a function
  other than `main` they were lost without a message, and the function went on reading the uniform.
  They now change the parameter; the uniform keeps its values.

- **`rsx-cg-compiler`: local arrays of arrays take any constant index.**  `q[i - 1][0]` and
  `q[i++][0]` were refused, as were local arrays of three or more dimensions.  Three dimensions
  are still refused if a row is used as a value, for example as an argument.

- **`rsx-cg-compiler`: initializers for arrays of arrays.**  `float q[2][2] = {{1, 2}, {3, 4}};`
  and the flat list `{1, 2, 3, 4}` are accepted for local arrays, `static const` arrays and
  file-scope uniforms with a default, as on the established compiler.  A list that mixes rows
  with values is refused, and so is a list of single values with too few or too many of them.  A
  list with vectors in it is not checked as strictly as on the established compiler:
  `float q[2] = {float2(1, 2)}` is accepted.

- **`rsx-cg-compiler`: arrays of arrays as inputs and uniforms.**  With `float4 v[2][2]` as an
  input or a uniform, `v[1][0]` silently read one lane of `v[1]`.  It now reads that element, and the
  parameter table has an entry for each `v[i][j]`, as on the established compiler.  Using a whole row,
  or such an array inside a struct, is refused by name.

- **`rsx-cg-compiler`: square roots behind `&&` and `||` take less work to compile.**  The check whether such a
  root may be computed ahead built a set of visited values for each search; it marks them in an array now.  One
  large fragment shader takes 10 % fewer host instructions to compile, others as many as before.  The programs
  are the same.

- **`rsx-cg-compiler`: input arrays share no slot with other inputs.**  `float4 v[2], float4 b`
  without semantics could give `b` or a second array the slot of an element of `v`, and the program
  read a wrong value.  Every element that is read now has a slot of its own, as on the established
  compiler; elements that are not read have none.  Vertex programs that bind such arrays by a fixed
  attribute number must look the number up again.  The same holds next to an `inout` position
  in vertex programs, and a read input beyond the last slot is refused.

- **`rsx-cg-compiler`: parameter qualifiers in any order.**  `const in`, `in uniform`,
  `uniform const` and `in out` (the same as `inout`) are accepted, before or after the type.  They
  were syntax errors.  `const` with `out` or `inout` is refused (C1039).  A `const` input of the
  entry function (`const float4 a : TEXCOORD0`) works; it was refused.

- **`rsx-cg-compiler`: small shaders and vertex programs take less work to compile.**  The table of keywords
  and the patterns of the preprocessor were built again for each use; they are built once now.  Two small
  fragment shaders take 40 % and 39 % fewer host instructions to compile, a large vertex program 58 %, three
  large fragment shaders 3 % to 7 %.  The programs are the same.

- **`rsx-cg-compiler`: the entry function may have a prototype.**  `float4 main(float4 a : TEXCOORD0)
  : COLOR;` before or after the definition was refused as a second definition.  A semantic on a
  prototype's parameter is ignored, with a warning (C7007).  The semantic of the result is taken from
  the first declaration.

- **`rsx-cg-compiler`: all declarations of a function must match.**  A prototype and a definition
  that differ in `in`, `out`, `inout` or `uniform` (C1106) or in the return type (C1107) are refused;
  they were accepted without a message.  For `const` this was so already.

- **`rsx-cg-compiler`: a float matrix works with every scalar type.**  `m * i`, `m += h` and
  `float2x2 m = b` were refused for most `int` values and for `unsigned int`, `half` and `bool`,
  also `m * i` with a parameter `i` of a helper function.

- **`ps3_add_self` says when it ignores `TITLE`, `APPID` or `CONTENTID`.**  They have no effect there and
  were dropped without a word; they belong to `ps3_add_pkg`.  There is one warning now that names them.  They
  stay accepted, so no build breaks.

- **`rsx-cg-compiler`: a builtin takes a longer vector and reads its first components.**
  `min(v.xyz, uv)` is a `float2`, with warning C7011; it was refused.  `cross(float4, float4)` and
  `reflect(float4, half4)` stay ambiguous: write `.xyz`.

- **`rsx-cg-compiler`: a longer vector is cut wherever a shorter one is needed, with warning C7011.**
  `r = v`, `return v` and `v3 + v2` work now for a shorter `r`, result or operand; they were refused.
  The warning also comes where the cut worked silently: initialisers, `+=` and function arguments.

- **`rsx-cg-compiler`: assigning registers in large fragment shaders takes less work.**  The compiler keeps
  the register lanes in use as bits and visits only those, not all 512 at every instruction.  Two large
  shaders take 18 % and 23 % fewer host instructions to compile, small ones 1 to 2 %.  The programs are the
  same.

- **`rsx-cg-compiler`: a texture read that is written twice is made once** in
  fragment programs: same sampler, same kind of read, same coordinate value and
  level, and the first read made on every path to the second.
  `tex2D(s, uv).r` and `tex2D(s, uv).g` are one read.  The merged program is
  taken when it is not longer and needs no more registers.  24 of 1767 test
  programs change; on the PS3 the 17 different ones that were shorter take
  15.6 percent less time in the mean (up to 52 percent) and none is slower, and
  four that keep their length take 0 to 12 percent less.  Reads in a loop that
  stays a loop, in the two arms of an `if`, and in a program with
  `#pragma alphakill` stay as they are.  `-O0` and `RSX_FP_TEX_MERGE=0`
  leave the step out; `docs/tools/rsx-cg-compiler.md` names what was measured.
- **PPU GCC: a branch on one vector lane stays in the vector unit.**  Reading
  one lane of a vector (`vec_extract (v, i)` or `v[i]`) goes through a store to
  the stack and a load, which stalls the Cell PPU.  When optimizing, a lane that
  is only compared with a constant for a branch is now compared with an AltiVec
  record-form compare, and the branch tests its result.  Integer lanes of 8, 16
  and 32 bits, signed and unsigned, every comparison operator.  A branch on the
  result of any vector compare also stays a branch.  On a retail PS3, loops with
  one such test take 5 to 38% less time.  On by default
  as `-mlane-compare`; `-mno-lane-compare` turns both off (see `docs/building.md`).
  gcc-16.x patch 0102.  Test: `tests/host/cell-lane-compare-test.sh`.
- **libmstream: a call that succeeds clears the last error**, as on the platform.
  An error used to stay until the next call that failed.  `cellMSCoreGetVolume1`
  and `cellMSStreamSetPriorityBankMaxLimit` leave it as it was.
- **libmstream: `cellMSStreamSetSub` refuses a bus of the other kind**
  (`CELL_MS_ERROR_BUSMISMATCH`), as the routing calls do and as on the platform: a
  stream set up for a bus that works on frequencies stays with such buses.
- **libmstream: a stream has one pending callback, the newest**, as on the
  platform.  Call `cellMSSystemGenerateCallbacks` after every period; the end of
  a stream can no longer be lost when nobody collects the callbacks.
- **libmstream: planning a period takes less PPU time.**  A stream's input is
  consumed in one step instead of frame by frame: with 64 playing streams the
  planning takes about a sixth of the time it took (12.6 instead of 70
  microseconds on a PC).  On a PS3 a whole period takes 15 to 35 percent less time
  than before these changes, in six cases with 1 to 64 streams.
- **Shader compiler: three more steps on finished fragment programs.**  An
  instruction limits or scales its own result, `a * (1 - b)` is one `MAD`, and a
  product with a reciprocal is one division.  143 of 1767 test programs change, by
  782 instructions together, none is longer.  On the PS3 the 119 different ones
  take about 3 percent less time in the mean; seven are slower with at least one
  kind of texture, by 0.2 to 1.1 percent.  The last bit of a quotient can differ
  from older versions: where a quotient is a texture coordinate and the texture
  is noise that repeats often, single pixels change (two of five such programs,
  see `docs/tools/rsx-cg-compiler.md`).
- **Shader compiler: arithmetic on fixed numbers is done at build time** in
  fragment programs.  A sum of filter weights is one number, not one instruction
  for each weight.  10 of 1767 test programs are shorter, by 66 instructions
  together; on the PS3 they take 5 to 23 percent less time.  The sum is rounded
  once now, so single pixels of such a filter can differ by one step.
- **Shader compiler: a load of 0 into a register part that nothing wrote is
  left out** of fragment programs.  On the PS3 such a part reads as 0, also
  directly after another program wrote other values into every register;
  RPCS3 gives the same.  The step runs in programs without a branch or a loop
  that have at most 12 registers.  The load stays for a part that is written
  under a condition, for an output, for everything in `R0`, and where the 0 goes
  into a texture read that is given its level.  41 of 1767 test programs are
  shorter, by 72 instructions together; on the PS3 they take 2.1 percent less
  time in the mean and none is slower.  `docs/tools/rsx-cg-compiler.md` names
  what was measured.
- **`rsx-cg-compiler`: `&&`, `||` and `!` with an operand known at compile time**
  (a macro, a `static const`, a comparison of constants) are decided at
  compile time. `false && x` and `true || x` write no instruction for the
  condition, `true && x` and `false || x` are `x`, a branch the result rules
  out is left out, and a `discard` it rules out is removed. A helper called
  in the other operand still runs, as before. Shaders that switch features
  with such conditions get shorter; of 1767 measured fragment programs 5
  change (up to 17 instructions and 3 texture reads fewer).

### Fixed

- **PSGL drew old vertices on a PS3 in some draws.**  The RSX keeps vertices it has fetched, and the
  library wrote new ones to an address it had used before without telling it.  A draw from client
  arrays showed the vertices of an earlier draw: wrong colours, positions or texture coordinates in
  single draws.  A buffer object that is changed between two draws could do the same; that case is
  not measured.  RPCS3 does not show the fault.  Every draw now drops the fetched vertices first, at
  8 command words (32 bytes) more per draw.  The library never sent that command: all releases with
  PSGL, v0.11.0 to v0.39.0, are affected.  Link programs that use PSGL again.
- **SPU: `x = a.fetch_add(x)` and the other atomic operations that return the old value no longer compute with the old value twice.**
  When the result of `fetch_add`, `fetch_sub`, `fetch_and`, `fetch_or`, `fetch_xor` or `fetch_nand`
  (`std::atomic`, `<stdatomic.h>`, the `__atomic_` and `__sync_` builtins) went back into the variable
  that was also the value operand, the SPU compiler stored old + old where old + x is right, at `-O1`
  and above, in every size.  Packages up to v0.39.0 have the fault; rebuild SPU code that uses this
  form (GCC patch spu 0061).
- **PPU: the same form with an 8-byte value, and with `-mlp64` an atomic whose result is assigned to the pointer it was called through.**
  `x = a.fetch_add(x)` with a 64-bit `x` computed old + old in both data models, and with 64-bit
  pointers `p = (T *)__atomic_fetch_add(p, 1, ...)` (every operation, exchange and compare-and-swap)
  stored through the value it had just loaded.  Wrong code at `-O1` and above; packages up to
  v0.39.0 have the fault.  Atomics without such an overlap compile to the same instructions as
  before (GCC patch ppu 0109).
- **A program that fills a vertex buffer by struct assignment or `memcpy` no longer stops on a PS3.**
  The PPU compiler joined such writes into 8-byte stores at addresses that are not a multiple of 8,
  and one of those into RSX memory stops the program on hardware (RPCS3 draws it).  It now makes an
  8-byte integer load or store by itself only where the address is known to be aligned to 8 bytes
  (GCC patch 0105).  `-mdword-access=any` gives the earlier code for a file that never touches such
  memory.  The rule has a price, measured on a PS3: decompressors are 2 to 6 % slower, a loop that
  does nothing but copy 20 bytes or more through places of 4-byte alignment is up to 59 % slower,
  and a draw call sequence is 15 % faster.  Rebuild programs and libraries built with an earlier release.  See
  [known issues](docs/known-issues.md#an-8-byte-store-the-compiler-makes-into-rsx-memory-stops-the-program-on-hardware).
- **A loop whose `unsigned char` or `unsigned short` counter steps down no longer gets a wrong constant at `-O2` and `-O3`.**
  The PPU and SPU compilers of earlier packages (GCC 16.1.0) could replace a value computed from such a counter, for example
  `byte >> bits` with `bits` going 6, 4, 2, 0, by its first value.  The program then gave wrong results
  without a message.  This is the upstream repair of GCC PR 125291; the compiler source of this release contains it.
  Rebuild programs and libraries built with an earlier release.
- **`ps3dk-run`: a program that calls `sys_process_exit` directly reports its exit code and returns to the loader.**
  Before, the run ended without a report.  Rebuild the program with the updated hook.
- **The Linux GDB no longer needs the Python library of the machine that built it.**  The packaged one did not start without `libpython3.14`.
- **`ps3dk-prof-viewer`, `sfo-gui` and `xmb-media` of the Linux package start on Ubuntu 24.04 again.**  They needed a newer glibc, and so did GDB.  The libraries the Linux packages need are in [docs/building.md](docs/building.md#running-the-linux-packages-of-a-release).
- **Cg vector constructors can use part of the final argument.** For example,
  `float3(a.xy, b.zw)` keeps `a.xy` and `b.z` and warns with C7541.
  A whole extra argument remains an error.

- **PSGL loads shaders from files without an extra link option.** Both `cgCreateProgramFromFile`
  and `psglLoadShaderLibrary` use LV2 directly. Programs that call `cellFs` functions themselves
  still link with `-lfs_stub`.

- **`-zgenprx -zgenstub` now builds a module that exports no library.** The driver reports that
  it made no stub and names an old archive matching the output name if one exists. `-zgenstub`
  alone still requires a library.

- **SPU programs can link with `-ldaisy`.** The SDK now ships an empty archive for this link option.
  The implementation is in the [Daisy headers](docs/sdk/libdaisy.md).

- **`libmstream`: `cellMSStreamPlay` and `cellMSStreamSetFirstRead` on a stream that is playing** work as on
  the platform.  `Play` had no effect but a fade-in; now it starts the buffer again.  `SetFirstRead` started
  the new buffer at its beginning with a hard cut, which could be heard as a click; now it goes on at the
  same byte and the two sounds cross over.  **A program that wants the new buffer from its beginning calls
  `Play` after `SetFirstRead`.**  The room for the old sounds makes a program that links the library about
  35 KB larger.  Guide: `docs/sdk/libmstream.md`.
- **`libmstream`: calls may come from any thread, also during `cellMSSystemSignalSPU`,** as on the platform.
  Two threads that opened a stream at the same time could get the same number, and the library could still read
  the old buffer after `cellMSStreamSetFirstRead` had returned, when the program had already freed it.  A close,
  a play or a pause from another thread could also be lost.  The few exceptions are in the guide,
  `docs/sdk/libmstream.md`.
- **`libmstream`: `cellMSStreamPlay` ends a pause and takes back a stop** that no period has carried out yet, as
  on the platform.  A paused stream stayed silent, and a stream that was stopped and played again before the next
  period ended all the same.  After a stop `Play` starts the buffer from its beginning; it went on where the
  stream had stopped.
- **`libmstream`: a release takes the whole `ReleaseRate`, as on the platform.**  After `cellMSCoreStop` with
  `CELL_MS_KEYOFF` a note at half level faded out in half the time.  Now the release is a factor on the
  envelope, which goes on under it.
- **`libmstream`: `cellMSStreamPlay` starts the envelope from its beginning and ends a release,** also on a
  stream that is playing.  The envelope ran on, and a note that was struck again during its release died away
  all the same.
- **`libmstream`: a change of the envelope no longer clicks.**  `cellMSEnvSetup`, `CELL_MS_KEYOFF` and
  `cellMSStreamSetEnvBypass` on a stream that is playing went to the new level at once; now the old envelope
  falls while the new one rises, within one period, as on the platform.  A new envelope without a `ReleaseRate`
  during a release cut the sound; now it fades out.  `CELL_MS_KEYOFF` while the envelope is bypassed stops the
  stream at once; it played on at full level for the time of the release and then broke off.
  `cellMSStreamGetCurrentEnv` reads 0 after a stop; after one that is carried out in a pause, and when the data
  runs out, the last value stays.  It also reads a closed stream, without an error.
- **`libmstream`: an echo in a stream that is stopped sounds one period longer, as on the platform.**  What the
  effects of a stream made in the period of `cellMSCoreStop` was dropped, so the sound was one period short.
- **`libmstream`: `initialOffset` of `CellMSInfo` has another meaning now, the platform's.**  It is a delay of 0
  to 511 output samples before the sound of each `Play`; it was a start inside the buffer, in bytes.  **A program
  that used it to start inside a buffer passes a later address and a smaller size instead.**
- **`sprxlinker`: no file is an error, and `--help` works.**  Without a file
  argument (and with `--lp64` alone) it printed the usage on stdout and exited
  0, so a Makefile variable that expanded to nothing (`sprxlinker $(ELF)`)
  looked like success and the program was not fixed up.  It now prints the
  usage on stderr and exits 1.  `-h` and `--help` print the usage on stdout and
  exit 0; an argument that begins with `-` and is not known is refused by name
  (`unknown option: <arg>`, exit 1) instead of being taken as a file name.  A
  path that begins with `./-` is still a path.

- **`rsx-cg-compiler` accepts empty headers.**  An empty `#include` still
  appears in the dependency file. A header containing only a byte order mark
  works the same way with the matching extension enabled.

- **NMake build folders.** The SPU and shader helpers that use depfiles now
  warn once per configure if a short Windows path can hide changes to included files.

- **`ps3_add_spu_image` notices a changed header.** A change in a header that an SPU source includes,
  directly or not, builds the object and the image again; before, the old SPU program stayed in the
  SELF until its source changed or the build folder was new. Holds for C, C++ and `.S` sources, with
  Ninja and Makefiles.

- **Windows shader include paths.** The MinGW build of `rsx-cg-compiler`
  now finds headers under names such as `Müller` when the Windows code page
  supports the name. Previously the compiler could fail during path conversion.
- **Shader includes now trigger a rebuild.** `ps3_add_cg_shader_rsxcgc` uses
  `rsx-cg-compiler --depfile` to track direct and nested includes. Older
  compilers still build. See [Tracking includes](docs/tools/rsx-cg-compiler.md#tracking-includes)
  for the manual dependencies needed with those versions and with cgcomp.
  On Unix the new option refuses file names ending in a backslash or containing
  a backslash immediately before `#` because Make and Ninja read them differently.

- **Samples `hello-mstream-1` and `hello-mstream-2`: `MSTREAM_SPURS` can be changed in a build folder that
  exists.**  The folder went on with the first `libmstream` archive, and the link failed.  An old build
  folder is put right as well; an archive named with `MSTREAM_ARCHIVE` still wins.

- **`pamftool mux --force` and `extract --force` no longer write over their own input.**  With the
  template or a stream as the output of `mux`, or an input in the output folder that has the name of a
  stream, the source was lost without a message.  All commands now refuse an output that is one of
  their inputs, also when it is a hard link to it.  `extract` also checks every output path again
  after creating the output folder, and non-regular inputs such as named pipes are skipped when
  comparing against existing outputs.

- **VAG loops can play more cleanly at the join.**  `vagconv` checks the first play and two repeats and
  chooses the first block of the loop for both.  Rebuilding a VAG from a WAV can change the sound data from the
  loop start on.  Files without loops keep their bytes.  In `vag-gui`, saving a VAG with its original
  samples and loop preserves its sound blocks, even after a rename.
- **`vagconv` no longer writes over its own input.**  `vagconv encode a.wav a.wav` replaced the sound
  with the VAG, also through a link and for one file of a stereo pair.  It is refused now, before
  anything is written.  Each file takes its place when it is complete; if the second rename of a
  stereo pair fails, the left file is already the new one.

- **`rsx-cg-compiler`: wrong values in fragment loops with a write under a condition.**  In a fragment
  program with a loop whose bound is known only at run time, a variable written under a condition
  inside the loop could be read too early or too late: the step that takes copies out joined two
  instructions, or moved a read, across that write.  The result was a wrong colour, with no message.
  Affected is v0.39.0, the first release with that step; there `RSX_FP_COPIES=0` in the environment
  of the compiler avoids it.

- **Desktop tools: a click no longer scrolls the page.**  In `sfo-gui`, `vag-gui` and the others that
  use the shared page, a click with a moving pointer could throw the page away from under it.  Pages
  scroll with the wheel and the scroll bar.

- **`rsx-cg-compiler`: structs with a value at file scope.**  `static const S g = {3, {1, 2, 3, 4}};`
  was refused.  A static struct starts with its value, also when it is a call or another struct, and a
  static struct may contain an array.  One that is not static is a uniform: `S g = {..};` gives each
  member its default in the container.  A parameter of the entry function that has the name of a uniform
  struct is read again; the members of the uniform were read in its place.
- **`rsx-cg-compiler`: the semantic names of samplers and uniforms in the container.**  They are recorded as
  written, also with brackets: `WORLDVIEWPROJECTION`, `TEXUNIT[2]`, `C[5]`, `C1[5]`.  Most of them were empty
  before.  In fragment programs `C[5]` and `C` no longer name a register, a uniform the program does not use
  records none, and a used `register(C1024)` or higher is refused.  `sampler2D tex : C[3];` in a uniform
  struct sampled the wrong texture.
- **`rsx-cg-compiler`: the names of shader inputs and outputs in the container.**  They are recorded in
  capitals and with their bracket: `texcoord1` gives `TEXCOORD1`, `TEXCOORD[01]` gives `TEXCOORD[1]`.  A vertex
  input without a semantic has an empty name, no longer `ATTR0`.  Registers and microcode are the same.
- **`rsx-cg-compiler`: `uniform S p : C5;` and `register(c5)` on a struct.**  The register was dropped without a
  message: the members got automatic registers, and a sampler in it used unit 0.  They count up from the given number now.
  A member keeps its own (`float4 b : C9;`), and names like `TEXUNIT2` reach the samplers.  `TEXUNIT` on a struct with
  numbers in it is refused.

- **`rsx-cg-compiler`: one output semantic used twice through a struct is refused (C5121).**  Two members with
  `POSITION`, or a member and an `out` parameter, compiled without a message, and one of the values was lost.
- **`rsx-cg-compiler`: `out S a, out S b` with a struct inside `S`.**  Members without a semantic got the same
  output in both, and one of the values was lost.
- **`rsx-cg-compiler`: `return (int)x;` from a vertex program fills all four components.**  Only the first
  one had the number.
- **`rsx-cg-compiler`: lost writes to a `static` variable.**  With a parameter or a local of the same name
  in `main`, a write two function calls deep was lost for the functions that read the variable later.
- **`rsx-cg-compiler`: array members of a returned struct.**  `f(x).q[1]` works, and so does `f(x).q` as
  a value to copy or as an argument.  Both were refused.
- **`rsx-cg-compiler`: arrays of structs with values at file scope.**  `static P g[2] = {{..}, {..}};` was
  refused, and so was every use of a static array of structs.  For a uniform one each member gets its
  default in the container.  Arrays of such arrays are still refused.
- **`rsx-cg-compiler`: more start values at file scope.**  In the default of a uniform struct one number
  fills a vector member, `uniform P g = {3, 2};`.  Struct values work with `unsigned int` members, a
  `static const` can start as a member of a static struct (`static const float m = g.k;`), as a call or from a uniform,
  a static array of structs can start as a copy of a uniform one, and a start value that is not a plain
  constant is converted to the declared type, `static int n = g.k;`.  All of these were refused.
- **`rsx-cg-compiler`: constant vectors between `int` and `unsigned int`.**  `unsigned int2 k = f();`
  kept -1 as -1 instead of 4294967295 when `f` returns constants, and the other way round.
  Constants beyond 2^24 are rounded to float where the established compiler does it, so `1e20` for an
  `unsigned int` gives the same number.
- **`rsx-cg-compiler`: constants of the `short` and `char` types are cut to 16 and 8 bits.**
  `short k = 70000;` is 4464 and `(unsigned char)300` is 44, as on the established compiler; both kept
  the whole number.  `+ - * / %`, minus and `~` keep the type: `(unsigned char)200 + (unsigned char)100`
  is 44, and `-(unsigned short)5` is 65531.  Two of these types meet in the wider one, or in the unsigned one
  of the same width: `(short)-9 / (unsigned short)2` is 32763; next to an `int` each counts as an `int`,
  also in loops and array indices.  Struct initializers accept members of these types.
- **`rsx-cg-compiler`: struct definitions wherever a type can stand.**  `static struct V { .. } g;`,
  `struct { .. } g;`, a struct inside a function or inside another struct, and one for a parameter or a
  function result were refused.  A tag from a block or a struct is known only there.

- **`rsx-cg-compiler`: `&=`, `|=`, `^=`, `<<=` and `>>=`.**  They were a syntax error.  They work on numbers
  that are known when the program is compiled, like `&`, `|`, `^`, `<<` and `>>`; a number of the running
  program is refused with C5508, as on the established compiler.  `&`, `|` and `^` take a `bool` now.
  `-8 >> 1u` gave 2147483648; a shift has the type of its left side, so it is -4.  A count with a
  fraction is cut: `3 << 1.9` is 6.

- **`rsx-cg-compiler`: a whole number in a `float` constant.**  `(int)(float)16777217` was 16777216, and
  after `half f = 5u;` the value `-f` was infinity.  Such a number keeps its digits now when it becomes
  an `int` again, `-f` is -5, and minus a `float` zero is -0.0, as on the established compiler.

- **`rsx-cg-compiler`: whole numbers beyond 2^24.**  `int2(16777217, 3) * 3` lost its last digits, and
  `v.x > 16777216` could be wrong for such a number when another component of `v` was written on its own.
  Numbers that are known when the program is compiled keep all digits now; only the result is a float.

- **`rsx-cg-compiler`: two members of one name in a struct are refused.**  `struct S { float4 p; float4 p; };`
  was accepted.  It is an error now that names the member.

- **`rsx-cg-compiler`: functions that return a struct.**  `S f(S s) { s.x += 1; return s; }` was refused,
  as were `return other(s);`, `return s.inner;`, a result passed on, `g(f(s))`, and `s = f(s);` for a
  struct with an array.  A result that depends on a run-time `return` in a branch is still refused.

- **`rsx-cg-compiler`: qualifiers in any order, and `struct S` as a type.**  `float static const k`,
  `uniform const float k`, `typedef const float T`, `struct S f(struct S s)` and
  `struct S { ... } a, b;` were refused.  `const float k;` and `extern float k;` at file scope are
  parameters like `float k;`.  Refused now, as the established compiler does: a local `uniform`,
  an `extern` variable with a value, and `static` or `extern` in a typedef.
  A struct that contains itself is an error; it could crash the compiler.  After `float static T = 2;`
  with a type `T`, `(T)-1` is the variable minus one, no longer a cast.

- **`rsx-cg-compiler`: an unknown semantic on the entry function is refused.**  `SV_POSITION`, `SV_TARGET` or a
  misspelt name on a parameter or the result of `main` was accepted without a message.  It is an error now,
  `unknown semantic 'SV_POSITION' on 'pos'`, also in a struct and for a parameter that is not used.  A known
  one in the wrong place, like `DIFFUSE` for an output, is an error as well, and so is one with a number that
  is too large for its place, like `TEXCOORD8` for a vertex input.

- **`rsx-cg-compiler`: `#line`, `# 30` and `#` alone.**  After `#line 30` without a file name an error in the
  next line named line 30, the established compiler names 29; with a file name both say 30.  `# 30` and
  `# 30 "file.cg"` are accepted as line markers, and `#` alone, `# !!` and `#(x)` are ignored instead of
  refused.
  A file name in a marker no longer changes where `#include "x.cg"` is searched: that is next to the file that
  is read.  An include after a `#line` with a name in another folder took a file from that folder.

- **`rsx-cg-compiler`: a vector filled by index.**  `float2 t; t[0] = 5; t[1] = v.y;` and
  `t[0] = v.x; t.y = v.y;` were refused, and so was `t[0]` stored in both branches of an `if`.  They work
  like `t.x = 5;` now.  A known whole number in a component, `int2 t; t.x = -1;`, stays known: `t.x < 1u`
  gave true, and `q[t.x]` was refused.  Arrays of vectors filled by index are still refused.

- **`rsx-cg-compiler`: local half matrices.**  `half2x2 m; m[0] = v.xy;` was refused unless the matrix
  had a start value, and so were `if (c) m._11 = x;` and reading `m._11`.  They work like float
  matrices now, and storing one element costs no conversion: 1 instruction instead of 5 for
  `m._11 = v.w;` in the simplest fragment program.

- **`rsx-cg-compiler`: a write to a component in an array of uniform structs was lost.**
  `lights[1].color.x = a.x;` left the uniform's value, without a message, in vertex and fragment
  programs; v0.39.0 has the fault too.  Whole members and elements, `lights[1].color = a;` and
  `lights[1] = lights[0];`, were refused and work now.  The index must be known while compiling.
  `if (c) u = a;` on a uniform that nothing used before was refused as well.
  So was a loop with a run-time count on `float4 x = s.ambient;` from a uniform struct, or on a
  file-scope variable.

- **`rsx-cg-compiler`: `x = s.color;` from a uniform struct was refused** when `x` was declared
  before and as wide as the member, or a vector set from a single number.  v0.39.0 refuses it too;
  `float4 x = s.color;` always worked.  A whole number in braces, `Pair s = {a.xy, 2};`, no longer
  costs an extra instruction in fragment programs.

- **`rsx-cg-compiler`: a wrong value in fragment programs that share registers.**  Single numbers share
  a register; when the last of them was never read, its write could overwrite another value that was
  still needed.  A program with several conditions returned a wrong colour component without a message.
  v0.39.0 has the fault too.  A select that nothing reads is now left out as well.

- **`rsx-cg-compiler`: integer literals.**  `0xFF`, `0xFFFFFFFF` and `1u` were refused.  A literal above
  2147483647 is an `unsigned int` now: `float f = 4294967295;` stored -1 without a message.  One above
  4294967295 is an error instead of 0, as are `08` and `0x`.  An array size of `010` is 8; it was 10.
- **`rsx-cg-compiler`: constants of `int` and `unsigned int` mixed.**  The result is an `unsigned int`
  in either order, for `+ - * / %`, `?:` and overloads, and constant vectors wrap too.  Array indices
  and sizes wrap at 32 bits in every step: `q[(2147483647 + 2) % 2 + 1]` read the wrong element.
  Loops like `for (int i = 0; i < 3u; i++)` are expanded.
- **`rsx-cg-compiler`: `#if` computes with 32-bit numbers.**  `#if 0xffffffff == -1` was false and
  is true.  Anything that is not one whole expression is an error now: `#if 08`, `#if 1.0`, `#if 1 +`
  and `#if 1 / 0` were accepted with some value, `#if 0 x10` and `#if 1++2` too.
- **`rsx-cg-compiler`: a comment stands for a space.**  `float4/**/main(...)` was refused, and
  `ye/**/s` was read as `yes`.  A comment over several lines in a `#define` no longer ends it.
- **`rsx-cg-compiler`: `fixed` literals and constants.**  `1.5x` was refused.  `+ - * /`, `-` and `++`
  of constants of type `fixed` give a `fixed`: `(fixed)1.5 + 1` was 2.5 and is 1.99902, the largest
  one.  `fixed` with `half` is a `half`.
- **`rsx-cg-compiler`: `int(b)` of a run-time `bool` in vertex programs** was refused.
- **`rsx-cg-compiler`: `int(k)` of an `unsigned int`, and `unsigned int(i)` of an `int`,** are accepted
  like the casts `(int)k` and `(unsigned int)i`.
- **`rsx-cg-compiler`: `b++` and `b--` of a `bool` are errors,** as on the established compiler.
- **`rsx-cg-compiler`: some fragment programs lost their whole calculation.**  When a vector was
  copied to a wider type, changed by component and returned together with the original, as in
  `half2 h = a.xy; h.y = 3; float2 w = h; w.x += a.z; return float4(w, h);`, the result was a register
  that nothing wrote.  There was no message.  v0.39.0 has this fault: compile fragment programs again.
- **PPU and SPU compiler: wrong code for some loops at `-O3`.**  A loop that read
  a few neighbouring elements, skipped some and went on, such as
  `a[4*i+0..3] = b[16*i+1..4]`, could take elements from the wrong place.  A loop
  that reads what its earlier turns wrote, such as
  `a[4*i+8..10] = b[4*i+4..6] - a[4*i+3..5]`, could read the old values.  The SPU
  compiler had two more: one element written to a whole group (fixed for the PPU
  in patch 0082), and stores between two loads of the same vector.  Two loops
  went wrong on both when their arrays overlapped by a few elements and nothing
  in the source said so: one that handles one whole vector in each turn, such as
  `a[4*i+0..3] = b[4*i+0..3] + 1`, and one over every second element, such as
  `a[2*i] = b[2*i] + 1`.  Build SPU and PPU code that uses `-O3` or
  `-ftree-vectorize` again.
- **`rsx-cg-compiler`: `inline` after the type of a function,** as in `float inline h(float v)` or
  `float static inline h(float v)`, was refused.  `inline` on a variable is one error now, not several.
- **`rsx-cg-compiler`: `clamp` of constants whose lower bound is above the upper one** gives the
  lower bound, as it does at run time: `clamp(0.5, 1.0, 0.0)` is 1.  It was 0, and refused as the
  initialiser of a `static const float`.
- **`rsx-cg-compiler`: `-b` of a `bool` is an `int`.**  `bool s = -b;` stored -1 instead of 1, a
  call with `-b` chose the `bool` overload, and `-true < k` with an `unsigned int k` was true.
- **`rsx-cg-compiler`: a constant int vector divided by another gives whole numbers.**
  `int4(7, -7, 5, -5) / int4(2, 2, 3, 3)` gave 3.5, -3.5, 1.67, -1.67 without a message, in vertex
  and fragment programs.
- **`rsx-cg-compiler`: `min` and `max` of ints are floats.**  `min(5, 7) / 2` is 2.5; it was 2 without
  a message.  An array index like `t[min(1, 2)]` is accepted now.  Assign to an int to keep whole
  numbers.
- **`rsx-cg-compiler`: `reflect` of a scalar and a four-component vector gives three components.**
  `reflect(float, float4)` used the fourth component too.  `reflect(float2, float)` and
  `reflect(float4, half)` are refused now; two vectors of 2 or 4 components still compile.
- **`cellGcmSetFragmentProgramParameter` and `cellGcmSetFragmentProgramParameterUnsafe` accept a
  local offset of 0.**  A guard that treated the offset as a presence flag dropped the patch when
  the caller passed 0, a valid RSX local-memory address; the SPU writer's `SetFragmentProgramParameter`
  did the same.

- **`rsx-cg-compiler`: a number without a suffix takes the type of the other operand.**  With a `half`
  or `fixed` value, `h * 0.3` and `x + 1.0` were calculated as `float`; they are `half` and `fixed` now, as
  on the established compiler.  The number is rounded to that type as well: for a `fixed x`, `x * 3` is
  `x * 1.99902`.  Write `3.0f` or `3h` for the wider type.  Shaders with `half` values get shorter: of
  1,662 test programs 282 changed, with 387 instructions less in total.

- **`rsx-cg-compiler`: constants of type `half` are rounded in every operation.**  `1.0h + 0.0005h`
  kept more digits than a `half` has, and `1000h * 1000h` was 1000000; it is infinite, as on the
  established compiler.
  An assignment to a `half` rounds a constant too: after `half y = 0.1;` the variable kept 0.1
  exactly, now it is 0.09998.
  A whole number that is known at compile time follows as well: with `const int k = 3` and a
  `fixed x`, `x * k` is `x * 1.99902`, and `x * (c ? 3 : 1)` is at most `x * 2`.
  The rounds of a loop with a `half` counter are calculated from start, bound and step as
  there: `for (half i = 0.2; i < 1; i += 0.1)` has 9.  In a
  fragment program copying `v.rgb` into a half register takes one instruction instead of three.
- **`rsx-cg-compiler`: numbers in a `half` matrix are rounded to `half`.**  `half2x2(0.1, 0.2, 0.3, 0.4)`
  and `half2x2 m = {...}` kept the digits of a `float`, 0.1 instead of 0.0999755859375.  A single number
  now fills a `half` matrix too, `half2x2 m = 0.1;` was refused, and an array of `half` matrices can have
  an initializer.
- **`rsx-cg-compiler`: a number in a nested `?:` takes the type of the other operand too.**  With a
  `fixed` `x`, `x * (a ? 3 : (b ? 4.0 : 1.0))` was calculated as `float` and gave 3 or 4; it is a `fixed`
  now and gives 2.  Write `4.0f` for the wider type.
- **`rsx-cg-compiler`: a constant read from a constructor is rounded.**  `half x = float2(0.1, a.y).x`
  kept 0.1; it is 0.0999755859375 now, and a `fixed` likewise.  The component of a named vector keeps
  its digits, as on the established compiler.
- **`rsx-cg-compiler`: known numbers chosen for a `fixed` are limited to 2.**  `fixed y = c ? 3.0 : 5.0`
  gave 3 or 5.  With a run-time value among them they stay as they are, and so
  do a `float` variable that was given such a choice before and a single component of a vector.
- **`rsx-cg-compiler`: one number beside a vector in a `?:` with a known condition is repeated.**
  `float2 w = true ? v.x : v.xy;` lost its width: `length(w)` was wrong and `float4(w, 0, 1)` refused.
- **`rsx-cg-compiler`: members of a file-scope `uniform` struct have their own width.**  `length`, `dot`
  and `normalize` of a `float4` or `float2` member used three components, and `float4(s.v, 0, 1)` was refused.
- **`rsx-cg-compiler`: array members of a `uniform` struct.**  `s.q[1]` and `s.i.q[k]` are read like a
  plain uniform array, for a file-scope struct and a struct parameter of `main`, and `z[1].q[0]` for a
  file-scope array of structs; they were refused.
- **`rsx-cg-compiler`: writes to a uniform array parameter of `main`.**  `q[1] = a;` starts from the
  uniform's elements, also for an array member of a uniform struct parameter; it was refused.  The
  index of a write has to be known at compile time.
- **`rsx-cg-compiler`: stores to single matrix elements.**  `m[1].y = x`, `m[1].zx = v`, `m._m01 = x`
  and `m._12_21 = v` work, and a new matrix can be filled element by element, also in the arms of an
  `if`; they were refused.

- **`rsx-cg-compiler`: an `inout` parameter of `main` starts with its input.**  `a.xy = float2(3, 4);`
  on an `inout float4 a : POSITION` left `z` and `w` unwritten, without a message, and `a = a * 2;`
  was refused.  Arrays and matrices are unchanged.  Reading an `inout` without a semantic is refused.
- **`rsx-cg-compiler`: two outputs of `main` with the same semantic are an error (C5121).**  The last
  write won, without a message.  An `inout` with a semantic that is not both an input and an output of
  the stage is refused too (C5109, C5102), and so are the vertex outputs `COLOR2` and `POSITION1` and up.
- **`rsx-cg-compiler`: a `return` ends a vertex program's `main`.**  After `if (true) return a;`,
  a return in an unrolled loop or `{ return a; }`, the code behind it still ran, and its output
  replaced the returned one, without a message.  Fragment programs were right.
- **`rsx-cg-compiler`: a `float` set from a whole number divides as a float.**  `float k = 5; k / 2`
  gave 2 and gives 2.5, also for `half`, for arguments and for return values.  It affected divisions
  where both values are known at compile time.
- **`rsx-cg-compiler`: a call through a prototype runs the right overload.**  With two functions of
  the same name and number of parameters, the body that came first ran, whatever its types.
- **`rsx-cg-compiler`: a scalar given to a vector parameter fills all its components.**  In
  `f(a.x)` with a `float2 x`, `dot(x, x)` added three components, without a message, and `return x`
  was refused.  The same goes for a scalar default (`float2 x = 1.75`).
- **`rsx-cg-compiler`: every part of a constructor is converted.**  `int2(2.7, a.x)` kept the fraction
  of `a.x`, `fixed2(5, a.x)` kept 5, and `bool q[2] = {2, a.x}` kept both numbers, without a message.
- **`rsx-cg-compiler`: `out` values are copied back left to right.**  After `h(v, v)` with two `out`
  parameters, `v` has the last one's value; it had the first one's, without a message.  An array
  element, as in `h(q[0], q[i])`, can be an `out` or `inout` argument too.  A helper can
  also use `s[i] += 1` on its own array parameter.
- **`rsx-cg-compiler`: a helper function can choose an array element, a vector component or a matrix row
  with its parameter**, when every call gives it a constant.  An element of `float q[2] = {1, 2}` can be
  an index too.  A loop can end at `q[i]`.  A component outside its vector, as in `v[i]` with `i` at 2
  for a `float2`, is an error; in a loop it gave another component.
- **`rsx-cg-compiler`: `sinh`, `cosh`, `tanh`, `ldexp`, `frexp` and `sincos`** are available in vertex
  and fragment programs, for `float` and `half` numbers and vectors.  `modf` also takes an `int`, and
  a `half` with a `float` for the whole part.  A component written twice, as in
  `v.xx = a.xy`, is an error.
- **`rsx-cg-compiler`: a constant `int` compares as unsigned next to an `unsigned int`.**  `-1 < k`
  was true for `unsigned int k = 1` and is false now, as in C, also in loop conditions.  Casts between
  `int` and `unsigned int` are accepted; a run-time value keeps its number.
- **`rsx-cg-compiler`: more loops with a constant number of rounds are accepted.**  `while` and `do`
  loops, `half` counters, steps such as `i = i + 2`, a `for` without a start or step, two counters
  in one `for`, and conditions with `&&`, `||` and `!`, all up to 64 rounds.  Loops of these forms
  with `break` or `continue` are still refused.
- **`rsx-cg-compiler`: a sum of constant bools keeps its number.**  `true + true` gave 1 and gives 2
  now, and `false - true` gives -1.  `!` of such a sum gives 0, and `||` and `any` give 0 or 1, also
  when the sum is only known at run time.  The value of a `static const bool` is unchanged.
- **`rsx-cg-compiler`: `+=`, `-=`, `*=` and `/=` on a `bool` store 0 or 1.**  `q += a` with a number
  `a` stored the sum itself, so `q` used as a number gave 2.5, for example.  `q %= i` with an int
  works too; it was refused.
- **`rsx-cg-compiler`: a number returned from a `bool` function becomes 0 or 1.**
  `bool g(float v){return v;}` used as a number gave `v`.
- **`rsx-cg-compiler`: the default of a prototype's `int` or `bool` parameter is converted.**
  `int2 f(int2 x = float2(1.75, 0));`, called as `f()` before the definition, crashed the compiler,
  and a `bool` parameter got the raw number.

- **`rsx-cg-compiler`: a loop whose bound is arithmetic on constants, with a
  `break` or `continue` in it.**  `for (i = 0; i < RECORDS - 3; ++i)` with
  `#define RECORDS (4 + K)` was refused when the body had a `break` or a
  `continue` ("unproven for-loop" in a helper, "control flow has a back-edge"
  in the entry function); with the number written out it compiled.  A start or
  bound may now be a sum, difference or product of whole-number constants.
- **`rsx-cg-compiler`: a `discard` after a loop that has both a `break` and a
  `continue`.**  It was refused ("merge block ... is not a complementary pair
  of arms of one branch").  The program is now accepted, and the pixels it
  discards are tested by value.
- **ps3dk-run: the loader sets the rights of its `state` folder at every start.**
  A program that runs without the loader's rights could not read its run key and
  ended without a report.  Programs may now pass through the folder; they cannot
  list it or read the pairing key.
- **`rsx-cg-compiler`: a member read directly off a helper that returns a struct.**
  `return helper(uv).colour;` was refused with "no member named"; it now compiles
  to the same program as assigning the call to a local first, in fragment and
  vertex programs, also with a swizzle, a matrix member, a member of a struct
  inside it, or as the argument of another call.  A helper that returns one of two
  struct locals is refused at the member access with a message naming it.
- **libmstream: a period goes into the next pair of audio blocks, always in order.**
  It went to the blocks after the one being played, so a call that came a little
  early or late repeated or skipped a period, and a program that read the mix
  through the returned address could read past the end of the ring.
  `cellMSSystemSignalSPU` now waits while its pair is being played: start the audio
  port before the first call.
- **libmstream: volume changes, mutes and the dry bypass no longer click.**  They
  cross over within one period, as starts and stops already did.
- **libmstream: `cellMSCoreSetRouting` took a time that doubled with every further
  bus when many sub-buses fed each other.**
- **libmstream: a stream without volume on any way to the output takes no mixer
  time.**
- **libmstream: a stream that was paused and stopped before the next period kept
  playing after a resume.**
- **libmstream: `cellMSSystemConfigureLibAudio` refuses a port without a read index
  or with fewer than 4 or an odd number of blocks.**
- **libmstream: with more than 64 streams playing, a stream could lose its stop
  request or its fade.**
- **`libmstream`: the two buffers of a stream take turns.**  Until now a stream
  went silent after its second buffer unless the program set another one, so a
  program that refills its buffers in place, or lets two buffers repeat, lost its
  sound.  Now the finished buffer is queued again, as on the platform's library.
  A stream without a second buffer ends with `CELL_MS_CALLBACK_FINISHSTREAM` (it
  raised `MOREDATA` and stayed on), stopping an `AUTOCLOSE` stream raises
  `CELL_MS_CALLBACK_CLOSESTREAM` and closes it, both callbacks carry the queued
  buffer, and `cellMSStreamPlay` after the end starts the buffer again.
- **libmstream: `cellMSStreamSetInfo` is accepted once for each opened stream.**  A
  second call now fails with `CELL_MS_ERROR_BADMODE` and changes nothing, as on the
  platform's library; change a running stream with the read, pitch and routing
  calls, or close and open it.  `cellMSStreamGetInfo` reports the buffers as they
  are now and returns 1 while the stream plays.
- **Profiler: zones in SPURS jobs.**  SPURS keeps an SPU event enabled that the
  writer must normally not touch, so every job but the first was refused with
  `EBUSY`.  Attach with the new flag `PS3DK_PROF_SPU_SPURS_JOB` in the body of a
  SPURS job.  Guide: `docs/profiler-api.md`.
- **The `spurs-job-zones` sample builds.**  Its linker augmentation placed the
  profiler's SPU descriptor table (`ps3dkprof_spudesc`) in the code segment, so
  the job binary's code segment became writable next to the data one and
  `spu-elf-to-ppu-obj` refused it with "a SPURS job has one writable segment at
  most".  The table now goes in the data segment, next to `.data`, 16-byte
  aligned, keeping the `__start_`/`__stop_` symbols and the `KEEP`; the
  augmentation anchors on the one text that closes `.data` in
  `sdk/libspurs_job/scripts/spurs_job.ld` and refuses when that anchor is not
  there exactly once.  The linker script and the tool are unchanged.
- **A program that links `-lc_stub` and calls a file function such as `fsync` or
  `opendir` no longer ends before its first instruction on a PS3.**  `libc_stub.a`
  also offered `fsync`, `mkdir`, `rmdir`, `opendir`, `readdir`, `closedir`, `chmod`,
  `utime`, `truncate` and `ftruncate`.  If it stood before the C library, they were
  imported from a firmware module that is not loaded when a program starts.  RPCS3
  ran such programs.  These ten now always come from the toolchain's C library.
- **`rsx-cg-compiler` configures on a Windows host where the WSL `bash.exe` comes
  first on `PATH`.**  CMake took that one, it could not open `scripts/version.sh`
  under its Windows path, and configure stopped with "rc=127".  The bash of Git
  for Windows is used now; `-D_bash_exe=<path>` still selects another one.
- **SPU `libsync`, `libsync2` and `libsheap` leave the caller's DMA tag mask
  alone.**  A call that moved data (`cellSyncQueuePush`, `cellSyncQueuePop`,
  `cellSyncRwmReadBegin`, `cellSyncLFQueuePushEnd` and others) returned with its
  own tag selected.  A program that had selected its tags once and then waited
  again waited for the wrong transfer, and could read local store before its
  data was there.  RPCS3 finishes transfers at once and does not show the fault.
  Every wait now puts the caller's mask back.

## [v0.39.0] — 2026-12-17

### Added

- **`vagconv`: convert between WAV (PCM 16-bit) and VAG (SPU ADPCM).**  The
  encoder picks the best shift and filter per 28-sample block and carries the
  decoder's own filter history across blocks; the decoder follows the same rules
  as the SDK's `libsn` VAG decoder.  A VAG file holds one channel, so a stereo
  WAV is written as two files, `OUT_L.vag` and `OUT_R.vag`.  Guide:
  `docs/tools/vagconv.md`.

- **The `ps3dk-run` loader shows a progress bar** while it receives a program:
  file name, received and total MB, percent, speed and the time left.  Install
  the new loader package to get it.

- **`rsx-cg-compiler --simplify-all`** removes every operation of a fragment
  program that does nothing (`x + 0`, `x * 1`), not only a limited number.  Off
  by default, and the default programs are unchanged.  Measured on the PS3 with
  199 programs and four kinds of texture: 2 to 3 percent faster in the mean, up
  to 24 percent faster and up to 28 percent slower for a single program.  When to
  use it, the table and how to measure: "Which setting is faster for my shader"
  in `docs/tools/rsx-cg-compiler.md`.
- **`ps3_add_cg_shader_rsxcgc`: `FLAGS` and `NAME`.**  Compiler options for one
  shader, and another name for its output, so that a program can hold the same
  shader built in two ways.

- **SPURS tasks linked like ordinary SPU programs.**  The SPU `libspurs.a` has
  the `main` that calls the task's `cellSpursMain`, so `-Ttext 0x3000` with
  `-lspurs` makes a task without `-mspurs-task`.  Sample:
  `samples/spurs/task-plain-link`.

- **Compression on the SPUs: `libedgezlib`, `libedgelzma`, `libedgelzo`.**
  Segments of up to 64 KB on SPURS tasks (`<edge/zlib/edgezlib_ppu.h>` and the
  like) or in an SPU program (`<edge/zlib/edgezlib_spu.h>`): deflate and LZO1X
  in both directions, LZMA decompression only.  Guide:
  `docs/edge-compression.md`; samples: `samples/spurs/edge-zlib-queue`,
  `edge-lz-queue`.

- **Texture blocks on the SPU: `libedgedxt`.**  DXT1 (with and without
  transparent pixels), DXT3 and DXT5, compression and decompression in local
  store (`<edge/dxt/edgedxt.h>`).  Guide: `docs/edge-dxt.md`; sample:
  `samples/spu/hello-edge-dxt`.

- **Geometry on the SPU: `libedgegeom`.**  Unpacks vertexes, adds blend shapes,
  skins, drops triangles that cannot be seen, packs the rest and writes the
  commands that draw them (`<edge/geom/edgegeom.h>`).  Guide:
  `docs/edge-geometry.md`; sample: `samples/spu/hello-edge-geom`.

- **Models for `libedgegeom`: `libedgegeomtool`.**  Cuts a model into parts that fit into
  local store, with a good order of the triangles, and packs vertexes, indexes, weights and
  blend shapes as the SPU reads them.  For the PPU (`-ledgegeomtool`), and as sources for
  tools with any C++17 compiler in `share/edgegeomtool`.  "Models from a tool" in
  `docs/edge-geometry.md`; sample `samples/spu/hello-edge-geomtool`.

- **Animation on the SPU: `libedgeanim`.**  Evaluates compressed animations, blends
  and mirrors poses in a tree, and makes world matrices of them
  (`<edge/anim/edgeanim_spu.h>`); the PPU can evaluate single joints
  (`<edge/anim/edgeanim_ppu.h>`).  Guide: `docs/edge-animation.md`; sample:
  `samples/spu/hello-edge-anim`.

- **Files for `libedgeanim`: `libedgeanimtool`.**  Writes and reads skeletons and
  animations: leaves out keys that are not needed, packs the rest with the error that
  you allow, makes additive animations.  For the PPU (`-ledgeanimtool`), and as sources
  for tools with any C++17 compiler in `share/edgeanimtool`.  "Files from a tool" in
  `docs/edge-animation.md`; sample `samples/spu/hello-edge-animtool`.

- **Picture filters on the SPU: `libedgepost`.**  Over 70 functions for rows of
  pixels (formats, half and double size, blending, Gauss, bloom, tone mapping,
  depth of field, motion blur, lens effects; `<edge/post/edgepost_spu.h>`), and a
  framework that cuts pictures in tiles and shares the work between SPUs
  (`<edge/post/edgepost_ppu.h>`, `<edge/post/edgepost_framework_spu.h>`).  Guide:
  `docs/edge-post.md`; sample: `samples/spu/hello-edge-post`.

- **Tiled RSX memory in `libedgepost`.**  SPUs can filter a picture in a tiled region
  of the RSX: `edgePostMakeRsxTiledImage` on the PPU, and
  `edgePostSetTileConfiguration` and `edgePostLinearToTileAddress` on the SPU for
  own transfers.  Sample `samples/spu/hello-edge-tiled`, guide `docs/edge-post.md`.
- **Antialiasing on the SPUs: MLAA in `libedgepost`.**  SPURS tasks smooth the
  outlines of a finished picture, without work for the RSX
  (`<edge/post/edgepost_mlaa_handler_ppu.h>`).  Guide: `docs/edge-post.md`;
  sample: `samples/spurs/hello-edge-mlaa`.

- **The SPU software cache (`<cell/swcache.h>`) works.**  Until now its headers
  only declared the names: programs compiled, but the classes fetched and wrote
  nothing.  `Pointer`, `PatchObject`, `Variable`, `DefaultCache`, `DefaultHeap`
  and `ClassIdTabHeader` (virtual functions of PPU objects on the SPU) are now
  implemented, as headers only.  Description: `docs/spu-software-cache.md`;
  sample: `samples/spu/software-cache`; test:
  `tests/sdk/spu-software-cache-test.sh`.

- **`libdaisy`: the rest of the interface.**  `Glue`, `ScatterPipe` and
  `GatherPipe` with `TaggedData` and `AtomicInterlock`, `Buffer::StrideRemote`
  (list DMA), and the `PrivateMemory` and `SharedMemory` readers and writers.
  The `Atomic` queue control now compiles as C++98, and `<cell/daisy.h>`
  brings `spu_printf` and `assert`.  New sample
  `samples/spu/hello-daisy-dataflow`.

- **`psarc`: create, list and extract PSARC archives (`tools/psarc`).** A host
  tool for the PS3 filesystem's data container. `psarc create` packs files or
  folders (a folder is walked recursively, its files sorted by name) into a
  zlib-compressed archive; the output is repeatable, so two runs on the same input
  give the same bytes. `psarc list` prints an archive's header and its files;
  `psarc extract` unpacks one, refusing names that climb out of the target folder
  (`..`, absolute, drive letters), checking every size and offset before reading,
  and overwriting nothing without `--force`. It writes zlib only and reads zlib and
  plain blocks; an lzma archive is refused with a clear message. The format is a
  public format description, checked against archives made from own test files.
  Guide: [docs/tools/psarc.md](docs/tools/psarc.md).

- **`spu-elf-to-ppu-obj to-bin` writes a SPURS job binary as a plain file.**
  `to-bin [--format jobbin2|binary] [--verbose] INPUT.elf [OUTPUT.bin]` writes
  the bytes that `wrap` embeds in its PPU object's `.spu_image` section.
  `--format binary` is the flat local-store image, `--format jobbin2` (the
  default) the image with its header.  `OUTPUT` defaults to `INPUT` with
  `.bin` instead of `.elf`; an ELF that is not a SPURS job is refused.
  Test: `tests/host/spu-elf-to-bin-test.sh`.

- **341 header names from the 2026-12-16 missing-name sweep.**  Error codes,
  constants and key values that programs compiled against the platform SDK use
  but this SDK did not define: adec type codes, the https error family, the
  vpost/csc/ent/ipc/vsc error families, the lv2 dbg and deci3 debug
  error codes, the NP clans/commerce2/trophy names, the mic key bases, the
  socket address families, the savedata, subdisplay and music2 names, the
  trophy flag names, `S_IFWHT`, and the auth-oauth request-id maximum.  Every
  name is pinned to its value by `tests/sdk/header-names-test.sh` (C99,
  C++98, C++17; ILP32 and LP64).

- **235 more header names from the second 2026-12-16 sweep.**  The GCM
  method-address and method-data constants, the GCM error and GPAD status
  codes (new `<cell/gcm/gcm_error.h>` and `<cell/gcm/gcm_gpad.h>`), the
  MP3 decoder result codes (new `<cell/msmp3dec_SPURS.h>`), the MSELF file
  header constants (new `<sys/mself_header.h>`), the PRX loader error codes
  (new `<sys/prx_error.h>`), the keyboard and mouse code names, the adec
  base error codes and decoder switches, the cellSail repeat modes, the
  MultiStream (`<cell/mstream.h>`) system, surround, Sulpha, FX and
  equaliser constants, the `SUCCEEDED` return code, and the SPURS hash
  buffer-queue sizes.  Two headers that did not compile alone were fixed:
  `<cell/codec/adec_base.h>` dropped its unused PPU-only sys includes, and
  `<cell/spurs/task.h>` guards its C++ class wrappers the same way its
  class declarations are guarded.  Every name is pinned by
  `tests/sdk/header-names-test.sh`.

- **Forwarding headers for the Cell OS include paths programs expect.**
  `<cell/spurs/{barrier,event_flag,lfqueue,policy_module,queue,semaphore,
  task_exit_code,workload}_types.h>`, `<cell/spurs/{exception_common_types,
  types_cpp,task_types_cpp,task1_types_cpp,job_chain_types_cpp,
  job_context_types}.h>` and `<cell/sync/{barrier,lfqueue,mutex,queue,
  rwm}_types.h>` now exist; each is a five-line forwarder to the header
  that carries the types, installed for PPU and SPU.  Pinned by
  `tests/sdk/forwarding-headers-test.sh`.

### Changed

- **Shader compiler: needless copies are taken out of fragment programs.**  A
  last step also joins equal operations and reads fixed values where they are
  used.  229 of 1767 test programs are shorter, by 3340 instructions together, none
  is longer.  A program for which measurements on the PS3 give no gain stays as
  it was.
- **Programs and PRX modules import only the functions that they call.**  Until
  now one call into a library imported all of its functions.  A module with two
  calls into `cellFs` and `cellSysutil` had 234 imports and 11.1 KB; it has 2
  and 2.7 KB now.
  `gcc -mprx` links with `--gc-sections` for this, as the CMake files already
  do for programs and modules; add `-Wl,--gc-sections` to a Makefile of your
  own.  `-Wl,--no-gc-sections` keeps everything.  Variables are still imported
  as a whole: a program that uses one variable of a library imports all of them,
  and that library's first function.
- **`rsx-cg-compiler`: fragment programs above 17 registers are faster.**  Such a
  program is also built in an order that keeps fewer values at once, and that
  build is taken when its estimated time is at least 5 percent better.  It can be
  a little longer.  Of 1767 test programs 118 change; 88 instead of 137 still have
  more than 17 registers.  Measured on the PS3 with 106 of them and four kinds of
  texture: 23 to 24 percent less time in the mean, none slower, the same pictures.

- **Shader compiler: equal matrix rows share one dot product.**  In a fragment
  program `mul(float4x3(e, e, e, e), v)` calculated the same dot product once
  per row.  64 of 1767 test programs are 3 instructions shorter,
  none is longer and none uses more registers.

- **Smaller SPU programs.**  `libspurs_task`, `libspurs` and `libsync` have one
  section for each function, so `--gc-sections` drops what a program does not
  use: 9 KB of 27 KB in a task with a lock-free queue and an event flag.

- **Shader compiler: large fragment programs need fewer registers.** A last step
  gives the values of a finished program new registers, so a `float` can use the
  free component of a register that holds a `float3`. The result is taken only
  where the old count, by the part above 17 registers alone, makes the program at
  least 15 percent slower.  What up to 17 registers cost in small programs is not
  settled.  26 of 1767 test programs change, none is longer;
  all 26 were measured on the PS3 and are faster.  `-O0` leaves the step out.

- **`rsx-cg-compiler`: the product of two constant `float` matrices is calculated
  at compile time.**  The values are rounded in the order of the instructions
  this replaces.  Six of 1767 test programs change, from 101 to 107
  instructions and 6 registers to 47 and 3; no other program changes.

- **Release builds: more download servers for pixman, cairo, freetype, libzip,
  GMP and GNU make.**  Two or three further servers for each, with the same
  checksum, so one server that does not answer no longer stops a build.
- **Linux release archives have fixed timestamps, file order and owner**, so
  two builds of one commit give the same archive.

### Fixed

- **A SPURS barrier can be used more than once.**  After its first release
  `cellSpursBarrierNotify` failed with `CELL_SPURS_TASK_ERROR_STAT` and
  `cellSpursBarrierWait` returned at once, so tasks that met in a loop ran on
  without each other.  Programs that use one must be linked again.

- **The run hook links a C++ main that has no return.** A program whose main ends
  without a return statement crashed at its end on the PS3. The hook's entry point
  no longer renames the sample's main; the linker wraps it instead.

- **SPU compiler: wrong code for small copies at `-O2` and `-O3`.**  Two to
  eight bytes of neighbouring elements, read through a pointer whose alignment
  the compiler does not know, could come from another place:
  `w[0] = s->x[2]; w[1] = s->x[3];` gave `x[0]` and `x[1]`.  There was no
  warning.  **Rebuild SPU code that was built with `-O2` or `-O3`.**  `-O1` and
  `-Os` did not show the fault.  Of the released SPU libraries, `stat` and
  `fstat` and some functions of libstdc++ (files, time zones, reading of times)
  were built with it and are corrected.
- **A program with a `pthread_mutex_lock` of its own crashed at the start of
  the network.**  PSL1GHT has no pthreads, so larger ports bring the few
  functions they need, over their own types.  `libnet` then called the
  program's function with a mutex of `librt`.  `librt` now defines its POSIX
  threads under reserved names, the public names are weak and give way to the
  program's, and `libnet` and the profiler use the reserved ones.
- A project that passes `-L$(PSL1GHT)/ppu/lib` itself, without `ppu_rules`,
  linked against the ILP32 libraries and failed with "uses the ILP32 data
  model".  An LP64 link now searches the `lp64` folder of every `-L` directory
  before the directory itself.
- `<sys/memory.h>` and `<sys/socket.h>` have their PSL1GHT names again:
  `sysMemoryAllocate`, `sysMemoryFree`, `sysMemAllocateFromContainer`,
  `sysMMapperAllocateAddress`, `sysMMapperFreeAddress`,
  `sysMMapperSearchAndMap`, and the twelve `sysNet*` system calls.
- SPU compiler: comparisons of vectors (`a < b`, `a < b ? c : d`) were taken
  apart into their elements, 22 to 135 instructions in place of 1 to 4, and
  loops with a condition were not vectorised.  Such loops run 2 to 12 times
  faster on the PS3.  Code with `spu_cmpgt` and `spu_sel` does not change.
  Rebuild SPU code that uses the operators.
- **Shader compiler: the same program from every build of the compiler.**  The
  simplification took its order from a hash table of the C++ library, so a
  compiler built with another library than the release builds (MSVC, for
  example) gave other programs for 40 of 1767 test shaders.  The order of the
  release builds is now part of the source.  Programs of the released Windows
  and Linux compilers do not change.

- **SPU compiler: `v[i] = x` with a variable index stopped with an internal
  error** ("unrecognizable insn", `extract_insn`) when the vector was in a
  register, at `-O1` and above (SPU GCC patch 0053).  It is now three
  instructions, without a way through memory.  Programs that compiled before do
  not change.  Test: `tests/sdk/spu-vector-element-index-test.sh`.

- **Shader compiler: `v / v` and `pow(v, 0)` gave a wrong vector in fragment
  programs.**  Only the first component was 1 and the others were 0, without a
  diagnostic; the same for a matrix divided by itself.  Vertex programs were
  right.  `(v / v) * s` and `(v - v) + s` with a scalar `s` were refused in both
  and compile now.  None of 1767 test programs changes.

- **The first `malloc` of a program could return NULL with an empty heap.**
  newlib dropped the alignment of the heap start when alignment and page
  padding added up to exactly one page.  On the SPU this hit about 1 of 256
  program layouts, and an unrelated change of the code size could start or
  stop it.  The 32-bit PPU ABI has the same code.  Regression row
  `first-malloc`.
- **`mallinfo()` gave wrong numbers in `-mlp64` programs.** The allocator filled
  in 32-bit fields, the caller read 64-bit ones.
- `build-psl1ght.sh` no longer leaves PSL1GHT's old `sprxlinker` in
  `$PS3DEV/bin` when the PS3DK fork was not built in the tree (host tools
  from a release, then `build-sdk.sh --no-host-tools`): every SELF then
  failed at `make_self` with "elf does not have a prx parameter section."
  `build-runtime-lv2.sh` now builds the fork if it can, or restores the
  copy that was installed before PSL1GHT's install, and warns if neither is
  possible.

- **`cell::Spurs::Spurs`, `Spurs2` and `SpursAttribute` are declared for the
  SPU** (types and sizes), so shared headers that name them compile there.

- **`<cell/resc.h>`: the policy, mode and format members are `uint32_t`.**  C++
  code can assign combined flags and surface formats without a cast.

- **Source forms that did not compile.**  `exitspawn` takes `main`'s `char **argv`
  as well as `const char **`.  `<cell/gcm.h>` no longer breaks when the program
  has macros named `BLOCK_SIZE`, `MAX_LINES` and the like.  `<cell/resc.h>` and
  `<PSGL/psgl.h>` declare the sysutil callback functions, and the PPU
  `<cell/spurs.h>` the `vec_uint4` family.  On the SPU, `std::memalign` works
  after `<cstdlib>`.  The PPU assembler accepts `.TOC.@tocbase32` in hand-written
  descriptors.  Test: `tests/sdk/source-forms-test.sh`.

- **A header brings in the headers that programs expect from it.**  74 more
  headers include their documented partners: the sysutil headers the callback
  functions, the error headers the error macros, `<cell/spurs/task.h>` and
  `<cell/sync.h>` their parts, `<cell/pad.h>`, `<cell/mouse.h>` and
  `<cell/keyboard.h>` their codes.

- **`spu_printf` in SPURS tasks and jobs printed nothing.**  Our PPU print
  service was not registered with the system, so
  `cellSpursAttributeEnableSpuPrintfIfAvailable` had nothing to connect to.
  New sample `samples/spurs/task-clean-start`.

- **A program may define functions named like our short library names.**
  The import libraries also define older short names (`vdecOpen`,
  `audioInit`, ...).  They are weak now, so a program that has its own
  `vdecOpen` links; the `cell...` names are unchanged.

- **Headers include what the established headers include.**  The codec headers
  and `<cell/vpost.h>` include `<cell/spurs.h>`, `<cell/spurs.h>` includes
  `<sys/ppu_thread.h>`, `<cell/audio.h>` includes `<sys/event.h>`, the music
  headers include the SPURS types, `<cell/dbgfont.h>` includes `<cell/gcm.h>`,
  `<cell/sail.h>` includes the codec and video post-processing headers.
  New macro: `CELL_GCM_MEMCPY`.

- **Structure members have their documented names.**  Layouts are unchanged;
  a program that uses an old name must use the new one: the PNG chunk types
  (`red`, `green`, `blue`, `alpha`, `year`, ...), `CellMicInputFormatI`
  (`bNrChannels`, `bSubframeSize`, `bBitResolution`, `bDataType`,
  `uiSampRate`), `SceNpClansSearchableProfile.numMembersSearchOp`,
  `SceNpTrophyFlagArray.flag_bits`, `CgBinaryProgram.binaryFormatRevision`,
  `sys_process_param_t.primary_prio` and `.primary_stacksize`, and `reserved`
  in the video output types.

- **SPU: `__SPU_GUID` in every program, libraries under `spu/lib/pic`.**
  A thread program or policy module that reads `__SPU_GUID` and links
  `-lspurs` gets the symbol; the linker fills it as it does for jobs.
  `spu/lib/pic` has `libdma.a` built with `-fpic` and `job_start.o`, for
  makefiles that name these paths.

- **SPURS jobs start with fresh static data.** A job built with
  `-mspurs-job-initialize` that changed an initialised static variable left the
  changed value to the next job of the same image.  The jobbin2 image now names
  its writable data, and the job manager restores it for each job.

- **jobbin2 images no longer carry zero memory.** `spu-elf-to-ppu-obj` stored
  `.bss` in the image, so it was loaded with every job.  Its size is now in the
  image and in the upper word of `eaBinary` in the job header template (16-byte
  units).  Programs add the address of the image to `header.eaBinary`; a program
  that assigns the field, or compares the whole field with a size, has to use
  the low word only.

- **Job chain images (`JOBBIN`) include zero memory.** The flat image left
  `.bss` out, so the job used local store that `sizeBinary` did not claim.

- **Two programs in one CMakeLists.txt may embed SPU images (`ps3_add_spu_image`) or files (`ps3_bin2s`) with the same name.**  Before, configure failed.

- **`malloc_stats`, `malloc_stats_fast`, `reallocalign` and
  `malloc_usable_size` in `<stdlib.h>`**, with `struct malloc_managed_size`.
  newlib's own `malloc_stats(void)`, which prints, has the same name and is no
  longer declared by `<malloc.h>`: use `mallinfo()`. New sample:
  `samples/lv2/hello-ppu-malloc-stats`.

- **The `mspace` functions did not work.** They were stubs for a firmware
  module that nothing loads for a program, so `mspace_create` returned NULL in
  RPCS3. They are now in `librt`, which every program is linked with: heaps in
  an area of the program, where the time of `mspace_malloc` and `mspace_free`
  does not grow with the number of blocks. `struct malloc_managed_size` also
  had its first and last field exchanged.

- **Static C++ constructors run in SPU thread programs.**  The linker moved
  them to a table that the SPU startup code does not read, so none ran and
  such objects kept their zeros.  SPURS jobs and SPURS tasks linked with
  `-mspurs-task` were right.

- **An SPU thread ends when its program returns from `main`** or calls
  `exit`, with that value as the exit status.  It stopped with a code that the
  system does not know, and joining its thread group never returned.  A Raw SPU
  program (`-mraw`) stops with code 0.

- **SPU linker: `-Ttext ADDR` moves the whole program.**  Only the section
  `.text` moved; `.interrupt` and `.init` stayed at address 0.  A SPURS task
  linked with `-Ttext 0x3000` now starts there, as established makefiles
  expect.  Programs linked without the option are unchanged.

- **`<stdint.h>` defines `size_t`** on the PPU and the SPU, as the established
  headers do.

- **`spu_printf` from a raw SPU.**  A program linked with `-mraw` did not link
  (`_spu_call_event_va_arg` undefined); it now gets the call from the new
  `libspuraw.a`.  On the PPU, `raw_spu_printf` was a stub for a system module
  that is not loaded; it is our own function now, declared in `<spu_printf.h>`.
  New sample `samples/lv2/hello-raw-spu-printf`.

- **`gcc -mprx` links a PRX module in one step.**  The compiler driver runs the
  new `prx-gen link`, which links, builds and checks the module.  `-zgenstub`
  also writes a stub archive per exported library, or only the archives when
  `-zgenprx` is not given.  Test: `tests/sdk/prx-driver-test.sh`.
- **Static C++ objects in PRX modules.**  `ps3_add_prx(... RUNTIME)` and
  `gcc -mprx-with-runtime` run constructors before `module_start`, and `atexit`
  functions and destructors after `module_stop`, unless that refuses the stop.
  Use it only for modules that
  have such objects; it adds code.  Exceptions, iostreams and the heap still do
  not work in a module.  Sample: `samples/sprx/static-objects`.

## [v0.38.70] — 2026-12-16

### Added

- **Shader compiler built-in overload grid tool (`tools/builtin-grid/sweep.py`).**
  Compares two builds of `rsx-cg-compiler` (`--old` vs `--new`) across built-in
  functions with mixed argument widths (`1..4`) and scalar types (`float`,
  `half`, `fixed`, `int`, and `bool` for `any`/`all`) on both fragment and
  vertex profiles without an external compiler, reporting newly refused calls,
  newly accepted calls, changed and undefined values, crashes, and timeouts with an eleven-class
  sum-check (`docs/builtin-grid.md`).  Self-controls:
  `tests/shader-compiler/builtin-grid-control-test.sh`.

- **Optional per-row RPCS3 settings in `scripts/run-regression-rpcs3.ps1`.**
  `tests/regression/manifest.txt` accepts an optional `rpcs3_settings` column
  (`Section.Key=Value`, separated by `;`).  For rows that set it, the runner
  writes a private per-row copy of RPCS3's `config/config.yml` with only the
  named keys changed and passes it via `--config`, leaving the shared config
  file untouched; rows without the column run unchanged.  Unknown setting names
  or invalid values stop the run before RPCS3 starts, and `regression-rpcs3.csv`
  records the settings used.  Set `Video.Driver Recovery Timeout=5000000` on
  the ten `psgl-teardown` rows and `Video.Write Color Buffers=true` on the two
  `psgl-readpixels-fullsize` rows.  Test:
  `tests/regression/rpcs3-row-settings-test.ps1`.
- **PRX modules can declare their exports in C or C++ source.**
  `<sys/moduleexport.h>` has `SYS_LIB_DECLARE`, `SYS_LIB_EXPORT` and
  `SYS_LIB_EXPORT_VAR`; `prx-gen build` computes the NIDs, so such a module
  needs no `exports.S` or `exports.yml`.  `ps3_prx_stub_library(... MODULE
  <target> LIBRARY <name>)` makes the import archive from the built module, and
  `prx-gen exports` also writes variables.  Sample:
  `samples/sprx/source-exports`.  Test: `tests/sdk/prx-source-exports-test.sh`.

### Changed

- **Profiler timeline: 16 zone colours.**  There were ten, some hard to tell
  apart, and the white labels were hard to read on them.  White text now has a
  contrast of at least 4.5:1 on every colour, and every colour at least 3:1
  against the dark and the light background.

- **`<sys/stat.h>` keeps the POSIX `st_atime`, `st_mtime` and `st_ctime`
  macros**, which POSIX.1-2008 and later require, so portable code such as
  `sb.st_mtime` compiles again.  `CellFsStat`, `sysFSStat`,
  `CellSaveDataDirStat` and `CellSaveDataFileStat` declare each time member
  in an anonymous union with an `st_atim.tv_sec` spelling of the same bytes,
  so `st.st_mtime` reads the right field on them with or without the macros;
  their layouts are unchanged.  Define `PS3DK_NO_POSIX_STAT_TIME_MACROS` for
  the old behaviour (`patches/psl1ght/0003`,
  `tests/sdk/stat-time-macros-test.sh`).

### Fixed

- **Save data: three `reCreateMode` values were wrong.**
  `CELL_SAVEDATA_RECREATE_NO_NOBROKEN` ("keep the save data") had the number
  that the system reads as "delete the save data and reset its owner", so a
  program that uses it could lose a save. `CELL_SAVEDATA_RECREATE_YES` and
  `CELL_SAVEDATA_RECREATE_YES_RESET_OWNER` are corrected too.
  `CELL_SAVEDATA_RECREATE_NO` was right. Rebuild programs that use the other
  three. Test: `tests/sdk/gcm-constants-test.sh`.
- **`<cell/l10n.h>`: the first 32 `L10nCode` values were wrong**, so
  `l10n_get_converter` and `L10nConvertStr` got another character set than the
  one named. Rebuild programs that use them.
- **GCM: `CELL_GCM_SCULL_SFUNC_EQUAL`, the `LESS_OR_EQUAL`, `GREATER_OR_EQUAL`,
  `GREATER_THAN` and `NOT_EQUAL` forms, and
  `CELL_GCM_TEXTURE_UNSIGNED_REMAP_BIASED`** had wrong values.
- **`cellGcmSetTransferImage` and `rsxSetTransferImage`: colour formats.** A
  copy with 4 bytes per pixel set the alpha of every pixel to 255 on the PS3,
  and a copy with 2 bytes per pixel used a 5:5:5 format in place of 5:6:5.
  RPCS3 does not show the first fault. Both copies keep all bits now.
- **Shader compiler: casts between `float` and `half` in a vertex shader.**
  They failed with `half precision is fragment-only`.  Vertex registers always
  hold 32 bits, so the value does not change.
  Test: `tests/shader-compiler/vp-half-cast-test.sh`.
- **Shader compiler: `atan` and `atan2` in a vertex shader.**  They were refused.
  They take one to four components, and a scalar beside a vector.
  Test: `tests/shader-compiler/vp-atan-test.sh`.
- **Shader compiler: `smoothstep`, `distance` and `faceforward` in a vertex
  shader.**  They were refused.  They take one to four components, and a scalar
  beside a vector.  Test: `tests/shader-compiler/vp-geometric-builtins-test.sh`.
- **Shader compiler: more calls of built-in functions compile.** `normalize`
  and `refract` take scalars, `refract` works with two and four components in
  a fragment shader, `determinant` takes `half` matrices and `half`, `fixed`
  and `int` scalars and vectors, `texRECT` takes three coordinates, and
  `tex2D`, `tex2Dproj` and their typed forms take one scalar coordinate.  As
  with the established compiler, `refract` of three `half` or three `fixed`
  scalars gives three components.
  Test: `tests/shader-compiler/builtin-zero-warning-gaps-test.sh`.
- **Shader compiler: `: C<n>` on a sampler names its texture unit.**
  `uniform sampler2D s : C9;` and `: register(C9)` took the lowest free unit, so
  a texture bound to unit 9 was not the one the shader read. They take unit 9
  now, like `: TEXUNIT9`, in fragment and vertex shaders. A fragment sampler on
  `C16` or above, or a vertex sampler on `C4` or above, is refused when it is
  used.
- **Shader compiler: a vertex shader can write matrix outputs.**  A matrix of
  `float` or `half` with two to four rows works as a member of a returned
  struct, in an `out` struct parameter and as an `out` parameter.  Each row takes
  one slot, in order, and outputs without a semantic are placed around them.
- **Shader compiler: a matrix input takes one slot per row.**  A fragment shader
  read every row from the first slot, and a vertex shader refused such an input.
  Inputs without a semantic are placed around the matrix, and the program file
  names each row.
- **Shader compiler: a vector with a half-precision part lost components.**
  `float4((half3)a, x)` wrote its first three components to a half register and
  the last one to the full register that overlaps it, so part of the vector was
  lost, in a result as well as in a calculation. All components now go to one
  register.
- **Shader compiler: the colour could be read from the wrong register.**
  `return float4(step(a, b), 0.5);` with `float3` operands wrote the colour to
  `R0`, but the container named `H0`. The last write to the colour decides now.
- **Shader compiler: `dot(float2, float2)` in a vertex shader added the third
  components.** It was compiled as a dot product of three components.
- **`rsx-cg-compiler`: writing some components of a struct input takes effect.**
  `i.pos.w = 1.0;` on a struct parameter of the entry function was dropped
  without a message when the shader had not read `i.pos` before, so later
  reads used the unchanged attribute. Vertex and fragment shaders, members of
  nested structs, writes inside `if`, and file-scope uniform structs are fixed.
  A component of selected components (`v.wz.x = s;`) is stored too; it was lost
  for every variable.
- **Shader compiler: a vertex program that reads only the components a write left
  alone is shorter.** `v.w = 1.0; c = v.xxyy;` took two more instructions than
  the same shader without the write, for local variables and inputs.
- **Shader compiler: a vertex output without a semantic was never written.**
  An `out` parameter of a vertex shader's entry function, or a member of an
  `out` struct parameter, that names no semantic now takes the lowest free
  `TEXCOORD` index in declaration order. Before this, the shader compiled and
  the fragment shader read a value that nothing had written. An output that the
  shader never assigns takes no index. A matrix takes one index per row. An array,
  an `inout` parameter without a semantic, and an eleventh output are refused
  with an error.
- **Shader compiler: assigning a whole struct to a declared variable did
  nothing.** `m = l;` and `m = f(x);` now give `m` every member, for local
  structs, struct members and `out` struct parameters. `K l = i.k;` copies a
  member of a nested struct, and a component written to a copy of an input
  struct is kept. A helper's write to a member of a `static` struct now reaches
  its caller.
- **Shader compiler: an `out` struct parameter lost writes.** A member written
  one component at a time, or only inside an `if`, lost components or the value
  of the other branch. Each member is now stored once, with the value it has
  where the function ends.
- **Shader compiler: several fragment outputs without a semantic all went to
  `COLOR0`.** Only the last one written was kept. Each `out` parameter without
  a semantic now takes the lowest free `COLOR` index in declaration order,
  after the return value and the outputs that name one. A fifth output is
  refused with an error. An `out` struct parameter of a fragment shader works
  now; it was refused, or its members were lost beside another output.
- **Shader compiler: `dot` of two fragment inputs.** `dot(u.xyz, t.yzw)`
  with two different inputs dropped the component selection of the second
  one and calculated `dot(u.xyz, t.xyz)`, without a message. The same
  happened in `faceforward` and in `mul` with a matrix of inputs.
- **Shader compiler: built-in functions that lost components.** In a vertex
  shader `length` and `normalize` of three components ignored a selection
  (`length(t.yzw)` was `length(t.xyz)`), and `log` and `log10` of a vector
  gave the first component everywhere. In a fragment shader
  `pow(max(dot(a, b), k.y), e)` with a uniform limit used `k.x`, and
  `x % d.y` used `d.x` for the last step.
- **Shader compiler: `step`, `atan` and `atan2` as the whole colour.** A
  fragment shader with a `float4` colour that returned the scalar result
  directly (`return step(a, b);`) wrote only red. All four components are
  written now. A scalar `smoothstep` added to a vector
  (`t + smoothstep(0, 1, t.x)`) was right in the first component only.
- **Shader compiler: a float stored in an `int` loses its fraction.**
  `int k = t.x;` kept the fraction; only an explicit cast removed it.
  Initializers, assignments, arguments, returned values, struct members and
  array elements now cut toward zero. A vertex shader accepts `(int)x`
  as well, and `arr[i + 1]` costs no instruction for the sum.
  This includes a wider vector (`int2 k; k = v4;`), a scalar given to an
  integer vector parameter and an `inout int` parameter.
- **Shader compiler: the overload a call takes.** `clamp(h, 0, 1)` with a
  `half` took the `half` overload; it takes the `float` one, like the
  established compiler. The same holds for a function with a `float` and a
  `half` version called with an `int` or a `bool`, and for `half` beside
  `fixed` with a `float`. Some calls that were ambiguous are accepted, and
  some that were accepted are ambiguous (`f(fixed)` beside `f(float)` and
  `f(half)`).
- **Shader compiler: `tex2Dbias` took its bias from the wrong place.** In a
  fragment shader the fetch read the bias from the first component of register
  `R0`, whatever that held, and not from the coordinate's fourth component.
- **Shader compiler: `tex2D(s, uv, dx, dy)` ignored its derivatives.** In a
  fragment shader it was a plain `tex2D(s, uv)`. It now emits the fetch with
  derivatives (`TXD`). A vertex shader has no such fetch: the derivatives still
  have no effect there, now with a warning, and the next minor release refuses
  the call.
- **Shader compiler: a warning for an `out` or `inout` argument of another
  type.** `void f(inout int x)` called with a `float` variable is an error in
  the established compiler (C1113). It still compiles here, now with a warning;
  the next minor release refuses it. Use a variable of the parameter's type.
- **C++: `<stdio.h>`, `<string.h>` and nine more C headers also declare their
  names in `std`.**  A program that included `<stdio.h>` and called
  `std::printf` failed with "'printf' is not a member of 'std'".  The same for
  `<ctype.h>`, `<inttypes.h>`, `<locale.h>`, `<setjmp.h>`, `<stddef.h>`,
  `<stdint.h>`, `<time.h>`, `<wchar.h>` and `<wctype.h>`, on PPU and SPU (PPU
  GCC patch 0098, SPU GCC patch 0050; rebuild the toolchains).  Test:
  `tests/sdk/cxx-c-header-std-names-test.sh`.
- **PPU: `<utime.h>` compiles on its own.**  It failed with "unknown type name
  'time_t'".  Test: `tests/sdk/header-std-names-test.sh`.
- **Shader compiler: `/` and `%` on integers give whole numbers.** The quotient
  is cut toward zero, and the remainder is `x - z * (x / z)`, so it has the sign
  of `x`, as in C and in the compiler's own constant folding. Vertex shaders
  accept `%` now. These shaders get longer; float division is unchanged.

### Known issues

- **Shader compiler: `reflect` with four components in a fragment shader.**
  `reflect(i, n)` with a `float4` calculates with all four components.  The
  established compiler has three-component forms only and uses `xyz`.  Write
  `reflect(i.xyz, n.xyz)`.
- **Shader compiler: a longer vector for a shorter parameter is refused.**
  `min(v3, v2)` with a `float3` and a `float2` is an error here; the
  established compiler shortens the `float3` with a warning.  Write the
  components: `min(v3.xy, v2)`.

## [v0.38.31] — 2026-12-15

### Added

- **`<cell/gcm.h>`: eighteen `cellGcm*` system getter and control declarations.**
  `cellGcmDumpGraphicsError`, `cellGcmGetCurrentDisplayBufferId`,
  `cellGcmGetCurrentField`, `cellGcmGetDefaultCommandWordSize`,
  `cellGcmGetDefaultSegmentWordSize`, `cellGcmGetDisplayBufferByFlipIndex`,
  `cellGcmGetDisplayInfo`, `cellGcmGetReport`, `cellGcmGetTimeStampLocation`,
  `cellGcmGetVBlankCount`, `cellGcmReserveIoMapSize`,
  `cellGcmUnreserveIoMapSize`,
  `cellGcmSetDefaultCommandBufferAndSegmentWordSize`,
  `cellGcmSetDefaultFifoSize`, `cellGcmSetInvalidateTile`,
  `cellGcmSetSecondVFrequency`, `cellGcmSetVBlankFrequency`, and
  `cellGcmSortRemapEaIoAddress` are now declared in `<cell/gcm.h>` (and
  brought into `cell::Gcm` in C++), matching the symbols already exported by
  `libgcm_sys.a`.  Fixed `gcm_legacy_wrappers.c`'s internal
  `cellGcmGetVBlankCount` extern from `uint32_t` to `uint64_t` so
  `gcmGetVBlankCount` no longer truncates the upper 32 bits.  Test:
  `tests/sdk/gcm-getters-test.sh`.  Sample:
  `samples/gcm/hello-ppu-gcm-getters`.

- **`<cell/gcm/gcm_enum.h>` and `<cell/gcm/gcm_methods.h>`: 321 `CELL_GCM_*`
  constants.**  Added context DMA and 2D object handles, API mode selectors,
  display/IO/notify/report address and sizing limits, and hardware/shader/
  texture/query limits to `<cell/gcm/gcm_enum.h>` (`CELL_GCM_DISPLAY_MAXID`
  guarded with `#ifndef` to match `<gcm_tool.h>`).  Added a dedicated
  `<cell/gcm/gcm_methods.h>` header (included from `<cell/gcm/gcm_enum.h>`
  and shared with SPU builds) defining the command-buffer method-header
  flags, driver method offsets, and NV0039/NV3062/NV3089/NV308A/NV309E/
  NV406E/NV4097 hardware method offsets.  Test:
  `tests/sdk/gcm-constants-test.sh`.

- **SDK headers: sys/memory, sys/ppu_thread, sysutil, NP, cell/http, cell/pad debug, and netinet/tcp gaps.**
  - `<sys/memory.h>`: added `SYS_MEMORY_ID_INVALID`, `SYS_MEMORY_CONTAINER_DELETE_CRAN_FORCE`, the seven `SYS_MEMORY_PAGE_FAULT_*` constants, and the eight LV2 memory syscall number macros (`SYS_MEMORY_CONTAINER_CREATE` through `SYS_MEMORY_GET_USER_MEMORY_SIZE`).
  - `<sys/ppu_thread.h>`: marked `sys_ppu_thread_exit` `noreturn`, added the ten LV2 PPU-thread syscall number macros (`SYS_PPU_THREAD_YIELD` through `SYS_PPU_THREAD_GET_PAGE_FAULT_CONTEXT`), and added `struct sys_ppu_thread_init` (pinned in `tests/sdk/struct-layout-table.tsv`).
  - `<sysutil/sysutil_common.h>`, `<cell/sysutil.h>`, and `<cell/sysutil_sysparam.h>`: `<cell/sysutil.h>` and `<cell/sysutil_sysparam.h>` now include `<sysutil/sysutil_common.h>` so `CELL_SYSUTIL_ERROR_BUSY` and the rest of `CELL_SYSUTIL_ERROR_*` are visible from `<cell/sysutil.h>` alone; added the 19 missing `CELL_SYSUTIL_ERROR_BASE_*` macros, corrected `CELL_SYSUTIL_ERROR_BASE_{GAMEDATA,HDDGAME,DISCGAME}`, moved 27 existing constants from `<cell/sysutil_sysparam.h>` to `<sysutil/sysutil_common.h>` (`CELL_SYSUTIL_LANG_*`, `CELL_SYSUTIL_ENTER_BUTTON_ASSIGN_*`, `CELL_SYSUTIL_DATE_FMT_*`, `CELL_SYSUTIL_TIME_FMT_*`), and added 31 new system-parameter value constants (`CELL_SYSUTIL_GAME_PARENTAL_*`, `CELL_SYSUTIL_INTERNET_BROWSER_START_RESTRICT_*`, `CELL_SYSUTIL_CAMERA_PLFREQ_*`, `CELL_SYSUTIL_PAD_*`, `CELL_SYSUTIL_MAGNETOMETER_*`, `CELL_SYSUTIL_KEYBOARD_ENTRY_METHOD_*`).
  - `<cell/msg_dialog.h>` / `<sysutil/sysutil_msgdialog.h>`: added `CellMsgDialogType` (with `CELL_MSGDIALOG_BUTTON_TYPE_NONE`, `CELL_MSGDIALOG_BUTTON_TYPE_YESNO`, `CELL_MSGDIALOG_DEFAULT_CURSOR_{YES,NO}`, `CELL_MSGDIALOG_DIALOG_TYPE_{ERROR,NORMAL}`), `CellMsgDialogButtonType`, `CellMsgDialogProgressBarIndex`, `CELL_MSGDIALOG_ERROR_PARAM`, `CELL_MSGDIALOG_ERROR_DIALOG_NOT_OPENED`, and `CELL_MSGDIALOG_STRING_SIZE`.
  - `<cell/sysutil_music.h>` / `<sysutil/sysutil_music.h>`: included `<sysutil/sysutil_music_playback_common.h>` so `CellMusicSelectionContext` (and `CellMusicSelectionContext2`) is a complete 2048-byte struct with `CELL_MUSIC_SELECTION_CONTEXT_SIZE`, pinned in `tests/sdk/struct-layout-table.tsv`.
  - `<cell/np.h>` and `<cell/np/common.h>`: included `<cell/np/error.h>` so `SCE_NP_BASIC_ERROR_*`, `SCE_NP_COMMUNITY_SERVER_ERROR_*`, and the rest of the NP error codes are visible from `<np.h>` and the NP sub-headers.
  - `<cell/http/error.h>`, `<cell/http/util.h>`, and `<cell/http/response.h>`: added the 948 `CELL_HTTP_ERROR_NET_*` codes, `CELL_HTTP_NET_ERROR_MASK`, `CELL_HTTP_NET_ERROR_TYPE_MASK`, 31 disk-cache `CELL_HTTP_ERROR_*` codes, 10 `CELL_HTTP_UTIL_ERROR_*` codes, and 48 `CELL_HTTP_STATUS_CODE_*` constants.
  - `<cell/pad.h>` and `<cell/pad/libpad_dbg.h>`: declared `cellPadDbgLddRegisterController`, `cellPadDbgLddSetDataInsertMode`, `cellPadDbgPeriphRegisterDevice`, and `cellPadDbgGetData` along with `CELL_PAD_LDD_INSERT_DATA_INTO_GAME_MODE_{OFF,ON}`.
  - `<netinet/tcp.h>`: defined `TCP_NODELAY`, `TCP_MAXSEG`, and `TCP_MSS_TO_ADVERTISE`.

- **`libm_sysnames`: the 32 no-underscore scalar fast math names.**  The
  system C maths library exports `f_acosf` … `f_tanf` (32 names: `f_acosf`,
  `f_asinf`, `f_atan2f`, `f_atanf`, `f_ceilf`, `f_copysignf`, `f_cosf`,
  `f_exp2f`, `f_expf`, `f_fdimf`, `f_floorf`, `f_fmaf`, `f_fmaxf`, `f_fminf`,
  `f_fmodf`, `f_frexpf`, `f_hypotf`, `f_ldexpf`, `f_llrintf`, `f_llroundf`,
  `f_log10f`, `f_log1pf`, `f_log2f`, `f_logf`, `f_lrintf`, `f_lroundf`,
  `f_nearbyintf`, `f_powf`, `f_rintf`, `f_sinf`, `f_sqrtf`, `f_tanf`) as
  distinct system symbols, separate from the `_f_`-prefixed names Phase A
  added.  Each is an out-of-line symbol in `libm_sysnames.a` that calls the
  accurate newlib function of the same base name, declared in
  `<libm_sysnames.h>`; 21 of the 32 have an `_f_` twin with a different NID
  and 11 have none.  `libm_stub` coverage moves from 391 to 423 of 503
  (77.7% to 84.1%; the missing list drops from 112 to 80).  Sample:
  `samples/math/hello-ppu-libm-sysnames`.

- **`libpadfilter`: the library behind `<cell/padfilter.h>`.**  The SDK shipped
  the header but no library, so a program linked with `-lpadfilter` failed.
  `cellPadFilterIIRInit` and `cellPadFilterIIRFilter` smooth the pad's motion
  sensor values with a second-order low-pass filter at three cutoffs.  PPU,
  ILP32 and LP64.  Test: `tests/sdk/padfilter-test.sh`; sample:
  `samples/input/hello-ppu-padfilter`; guide: `docs/sdk/libpadfilter.md`.

- **`<np.h>`: 219 matching library constants.**  Event numbers, event causes,
  options, flags, attribute IDs, size limits and server errors were missing, so
  a matching program could not tell its events apart.  The member
  `SceNpMatching2PresenceOptionData.length` is now `len`.  Test:
  `tests/sdk/np-matching2-constants-test.sh`.

### Changed

- **`<cell/keyboard.h>`: `CellKbData.led` and `CellKbData.mkey` are now `uint32_t` bitmasks.**
  Removed the non-platform `CellKbLed` and `CellKbMkey` record typedefs and
  changed `CellKbData.led` and `CellKbData.mkey` to `uint32_t` directly,
  matching `cellKbCnvRawCode` and `CELL_KB_MKEY_*` / `CELL_KB_LED_*` bitmask
  usage while keeping the `CellKbData` layout (`sizeof == 136`, `led@0`,
  `mkey@4`) unchanged.  Code that wrote `data.led.leds` or `data.mkey.mkeys`
  must update to `data.led` and `data.mkey` (PSL1GHT's `<io/kb.h>` is
  unchanged); updated `samples/sysutil/hello-ppu-keyboard`.

- **Small SPU C++ programs no longer link the whole exception runtime.**  One
  function-local static object or one `new` cost about 150 KB of the 256 KB
  local store.  Now a small program with a static is about 3 KB, with `new`
  24 KB and with `std::string` 93 KB.  `-ffunction-sections -fdata-sections
  -Wl,--gc-sections` brings the `std::string` program down to 24 KB.
  - Function-local statics have no thread-safe guard (an SPU program has one
    thread; `-fthreadsafe-statics` turns it on; SPU GCC patch 0049).
  - `std::terminate` no longer prints the type of the exception.
  - There is no emergency memory for exceptions: a `throw` when memory has run
    out calls `std::terminate`.

- **`rsx-cg-compiler`: fragment programs lose more copies and dead writes.**
  A texture fetch, a broadcast scalar or a lane-wise result that was computed
  into a temporary and then copied into its destination (also lane group by
  lane group) is now written there directly, and a write that no later
  instruction reads is dropped lane by lane: a covered `c = tex;` before
  `c.rgb = v; c.a = 1;` leaves no copy, and a wider instruction is narrowed
  to the lanes that are read.  On the 477 fragment programs of our
  measurement corpus the default level goes from 9378 to 9264 instructions
  and from 1643 to 1639 registers; on 543 community fragment programs from
  78268 to 77183 instructions and from 6174 to 6139 registers.  No program
  gets longer or wider, and vertex programs are unchanged.  An output lane
  the source never assigns is undefined, and may now hold a different value
  than before.  Tests: `tests/shader-compiler/fp-dead-lane-test.sh`,
  `tests/shader-compiler/fp-copy-forwarding-test.sh`.

- **`rsx-cg-compiler`: fragment selects that test one condition load it
  once.**  `if (c) { a = x; b = y; }` loaded the condition register again
  for every assignment; the load is now repeated only when something wrote
  the condition register or the condition in between, and the comparison
  itself then usually writes the condition register.  On the 477 fragment
  programs of our measurement corpus the default level goes from 9264 to
  9008 instructions and from 1639 to 1625 registers; on 543 community
  fragment programs from 77183 to 76126 instructions and from 6139 to 6138
  registers.  No program gets longer or wider, and vertex programs are
  unchanged.  Test: `tests/shader-compiler/fp-condition-reload-test.sh`.

- **`rsx-cg-compiler`: a half-precision select no longer copies an else value
  that is not read again.**  The select now takes that value's register over,
  as a full-precision select already did.  On the 477 fragment programs of
  our measurement corpus the default level goes from 9008 to 8877
  instructions, and on 543 community fragment programs from 76126 to 76109;
  register counts and vertex programs are unchanged, and no program gets
  longer.  Test: `tests/shader-compiler/fp-half-select-in-place-test.sh`.

- **The Linux release packages carry no CI build path.**  The native PPU and
  SPU toolchain jobs now compile in the same neutral `/ps3dev/ppu` or
  `/ps3dev/spu` prefix the Windows cross build has used since #466, install
  through `DESTDIR`, and pass `-ffile-prefix-map` for the build tree and the
  repo checkout, so the shipped `ps3dev-ppu` / `ps3dev-spu` tarballs name no
  runner path.  The Linux Rust host tools get the same `--remap-path-prefix`
  treatment as the Windows ones (cargo registry to `/cargo/registry`, checkout
  to `/ps3dk-src`).  `release.yml` now runs `scripts/leakscan.py` on the
  extracted Linux tools tarball and both toolchain tarballs before uploading,
  with the same prefixes as the Windows step plus the cargo registry.

### Fixed

- **`<np.h>` and `<cell/sysutil_avc.h>` can be included together.**  Both
  defined `SceNpId` and `SceNpRoomId`.

- **`spu_sel` takes a `vec_uchar16` mask for every vector type**, not only for
  bytes (SPU GCC patch 0048).  Test: `tests/sdk/spu-sel-byte-mask-test.sh`.

- **SPU C++ programs link again.**  Two faults came with the SPU move to
  GCC 16 in v0.36.0:
  - `new`, `throw`, a function-local static object, `std::string` and
    `<random>` failed with "undefined reference to `getentropy`".  The SPU has
    no such function;
    `std::random_device` uses the software generator there again, so seed it
    with a value from the PPU if you need real randomness;
  - the compiler left out the label of inheritance thunks, so a class with
    several or virtual bases failed with undefined "thunk to" symbols (always
    at `-O0`, in some cases at `-O1`, `-Os` and `-O2`).

  Rebuild SPU objects that use such classes.

- **Programs that use the Cg or PSGL runtime no longer have to link `libfs`**,
  unless they call `cgCreateProgramFromFile` or `psglLoadShaderLibrary`.
  Test: `tests/sdk/psgl-file-access-test.sh`.

- **SPU `<cell/dma.h>`: the local-store argument may be an integer.**
  `cellDmaGet`, `cellDmaPut`, the list and the lock-line calls took only a
  non-const pointer; they now take an integer address or any pointer, as the
  small, large and unaligned transfers did.  Test:
  `tests/sdk/spu-celldma-api-test.sh`.

- **C++: 49 more GCM commands can be called without the context**, among them
  `cellGcmSetAlphaFunc`, `cellGcmInlineTransfer`, `cellGcmSetRestartIndexEnable`
  and `cellGcmSetWaitForIdle`.  `cellGcmSetupContextData` and
  `cellGcmSetUserCallback` accept a callback that takes a
  `CellGcmContextData *`.  Test:
  `tests/sdk/gcm-contextless-overloads-test.sh`.

- **47 SDK headers were changed so they bring in the C library names programs
  expect (83 are tested).**  A program that includes `<np.h>`,
  `<sys/process.h>` or `<cell/audio.h>` and uses `EAGAIN`, `memset` or `printf`
  failed with "was not declared".  Test: `tests/sdk/header-std-names-test.sh`.

- **`<sys/prx.h>` provides the module macros.**  `SYS_MODULE_INFO`,
  `SYS_MODULE_START` and `SYS_MODULE_STOP` needed `<sys/moduleexport.h>`, and
  did not compile in C++98.  Test: `tests/sdk/module-export-test.sh`.

- **PPU GCC: the AltiVec data-stream touch builtins compile under ILP32.**
  `vec_dst`, `vec_dstt`, `vec_dstst` and `vec_dststt` (and their
  `__builtin_altivec_` forms) stopped the compiler with an internal error in
  `copy_to_mode_reg` under the default 32-bit pointer model, at every
  optimisation level; `-mlp64` was not affected.  The pointer argument is now
  extended to a 64-bit address as the vector load and store builtins do
  (gcc-16.x patch 0095).  Test: `tests/host/cell-altivec-dst-test.sh`.

- **PPU GCC: taking the address of a GNU C nested function is an error.**
  A CellOS Lv-2 function pointer addresses a compact descriptor, and an
  indirect call loads no static chain, so a nested function reached through a
  pointer cannot see its enclosing frame.  The default 32-bit pointer model
  stopped with an internal compiler error; `-mlp64` compiled code that faulted
  when the function ran.  Both now report "taking the address of nested
  function ... is not supported on CellOS Lv-2", also when the address is
  taken only on a path the optimiser later removes.  `-ftrampoline-impl=heap`,
  which would need a runtime the platform does not have, is refused too.
  Nested functions that are only called directly still work (gcc-16.x patch
  0096).  Test: `tests/host/cell-nested-fn-address-test.sh`.

- **PPU GCC: the `__int128` AltiVec select, permute and shift builtins are an
  error without VSX.**  `vec_sel`, `vec_perm` and `vec_sld` on a
  `vector __int128` stopped the compiler with an internal error in
  `copy_to_mode_reg`: Cell has AltiVec but not VSX, and a `vector __int128`
  has no AltiVec register mode, so the argument could not be forced into a
  register that does not exist.  Both data models and every optimisation level
  now report "requires the '-mvsx' option", as the other `__int128` vector
  builtins already did (gcc-16.x patch 0097).  Test:
  `tests/host/cell-vsel-int128-test.sh`.

- **Six release-gate tests that CI never ran now run and pass.** The
  GCM vertex-program upload, lwmutex synchronization, SPU CELLDMA API,
  SPU parenthesised vector C++, TOC linked-check and librt heap-capacity
  link tests had stale expectations or a racy exports check; they are
  refreshed against the v0.38.0 archives (the lwmutex layout follows the
  LP64 ABI correction, the SPU CELLDMA list is `aligned(16)`, the TOC
  pins are regenerated, and the librt exports check no longer pipes `nm`
  into `grep`, which reported 141 under `pipefail`).

- **rsx-cg-compiler now warns for `#pragma texformat` instead of ignoring it
  silently.**  The directive is accepted, has no effect, and the compiler
  prints `<file>: warning: #pragma texformat is not supported and has no
  effect`; the emitted container is unchanged.  Test:
  `tests/shader-compiler/pragma-texformat-warning-test.sh`.

- **The Windows release zip no longer carries CI build paths.**  The
  Windows-hosted GCC, binutils and GDB are configured with a neutral
  `/ps3dev/ppu` or `/ps3dev/spu` prefix and installed through `DESTDIR`, so
  their compiled-in default directories, linker-script `SEARCH_DIR` lines and
  `gcc -v` configure line no longer name the CI checkout or build tree.  The
  OpenSSL inside `make_self`, `make_self_npdrm`, `make_sprx` and
  `package_finalize` is configured with neutral directories too.  The tools
  find their files relative to their own `.exe`, as before.  `release.yml`
  now runs `scripts/leakscan.py` on the extracted zip before uploading it.

- **The linker removes the `.opd` descriptors of functions that are not
  linked.**  Descriptors of functions dropped by `--gc-sections`, and of C++
  inline functions whose COMDAT copy came from another object, stayed in
  `.opd` with an entry address of 0 (2,247 of 4,114 in a small C++ program).
  RPCS3 rejects such an `.opd` and then finds functions only by scanning:
  the program took 2-2.6 times the memory and 2.3 times longer to boot, and
  with 4 LLVM threads could exceed a 4 GB container.  The same program now
  links with 1,867 descriptors, none zero, and RPCS3 finds 1,747 functions
  instead of 321 (`patches/ppu/binutils-2.42/0010`,
  `tests/sdk/opd-unused-descriptors-test.sh`; relink to pick it up).
  Post-link workarounds that fill zero descriptors are no longer needed.
  A reference to a removed function's descriptor (a pointer in data, debug
  information, a `.cfi_personality`) resolves to 0 and keeps no relocation,
  also through `ld -r`, where it would otherwise name the next function.

- `netSetSockOpt` and `netGetSockOpt` (the PSL1GHT raw socket family)
  convert `SO_RCVTIMEO` / `SO_SNDTIMEO` between `struct timeval` and the
  `{s64 sec; s64 usec}` that lv2 reads, as `setsockopt`, `getsockopt`,
  `select` and `netSelect` already did.  Under ILP32 `tv_usec` is 4 bytes
  followed by 4 bytes of padding, so lv2 took `tv_usec << 32` plus the
  padding: silently wrong timeouts on hardware, and RPCS3 killed the thread
  with a narrowing error (`tests/regression/libnet` now covers it).

- **`netSetSockOpt` and `netGetSockOpt` check timeout arguments as
  `setsockopt` and `getsockopt` do.**  For `SO_RCVTIMEO` and `SO_SNDTIMEO`, a
  length other than `sizeof(struct timeval)`, a negative `tv_sec`, or a
  `tv_usec` outside 0 to 999999 now fails with `NET_EINVAL`, and a null value
  with `NET_EFAULT`, instead of reaching lv2 unconverted.  Reading a timeout
  into a buffer shorter than a `struct timeval` fails with `NET_EINVAL`.

- newlib's `libc.a`, `libg.a` and `libm.a` (PPU and SPU) get the same
  member order on every build host.  newlib's `AWK_UNIQUE_OBJS` printed the
  object list with `for (i in objs)`, whose order differs between gawk,
  mawk and the BSD awk of macOS, so linked programs placed the same
  functions at different addresses on each host
  (`patches/ppu/newlib-4.x/0023`, `patches/spu/newlib-4.x/0006`; rebuild
  the toolchain to pick it up).

- **`<cell/sail.h>` and `<cell/sail_rec.h>` declare what the firmware takes.**
  Thirty player, recorder and composer functions had wrong parameter lists, so
  a program compiled, linked and passed the wrong values.  Change the calls and
  rebuild.  Also in these headers:
  - about 50 functions, 40 types and 230 constants that were missing: stream
    start, stop and pause, descriptors, adapters and renderers, parameters,
    the composer callbacks, AVI headers and wave formats;
  - `CELL_SAIL_4CC` had its characters in the wrong order, so every
    `CELL_SAIL_MP4_*` type code was wrong;
  - 42 functions that no library exports are removed, with
    `<cell/sail/source_check.h>` and `CellSailComposerCommand`; programs that
    used them could not link;
  - `cellSailComposerGetEsUserAu`, `cellSailComposerTryGetEsUserAu`,
    `cellSailComposerGetEsUserParameter`, `cellSailComposerGetStreamParameter`
    and `CellSailComposerUserAuInfo` are removed although the library exports
    the functions: their parameters are not confirmed, and the old
    declarations had the form that was wrong for audio and video.

  `hello-ppu-sail` now boots a player and `hello-ppu-sail-rec` a recorder, in
  ILP32 and LP64.  See `docs/sdk/libsail.md`.

- **Ten firmware functions were declared with the wrong parameters.**  A
  program written for these declarations compiled and linked, then passed
  wrong arguments to the firmware.  Change the calls and rebuild:
  - `cellVpostExec` takes the input and output picture buffers;
  - `cellAtracMultiSetDataAndGetMemSize` also takes the number of output
    channels and the track array, `cellAtracMultiResetPlayPosition` the track
    array;
  - `cellMusicInitialize2` and `cellMusicInitialize2SystemWorkload` take no
    memory container;
  - `sceNpClansInit` takes the pool size by value;
  - `sceNpUtilGetPlatformType` takes a player ID and returns the platform, and
    `sceNpUtilSetPlatformType` takes the player ID first;
  - `cellMusicSetSelectionContext2` and `cellMusicGetSelectionContext2` take a
    `CellMusicSelectionContext`, as the version 1 calls do.

  `cellAtracMultiGetChannelType`, which no module exports, is gone;
  `cellAtracMultiGetTrackArray`, `CellMusic2Callback` and the `CELL_MUSIC2_*`
  codes are new.  Test: `tests/sdk/firmware-prototypes-test.sh`.

- **`prx-gen` refuses a module that uses TLS.**  The PRX loader accepts only
  `PT_LOAD` and the relocation segment, with no thread-local handling, so a
  module with a non-empty `.tdata`/`.tbss` (or a `PT_TLS` segment) is broken on
  hardware.  `prx-gen build` now refuses such an input with a message naming the
  offending section(s) and sizes, instead of emitting a module that only loads in
  the emulator or fails obscurely on the console.  The message points at the
  workaround: use ordinary statics, or pass thread-local state through the
  module's API.  An empty `.tdata`/`.tbss` — what `lv2-prx.ld` leaves as
  placeholders — is not TLS use and still builds.

- With `$PS3DK/ppu/include/net` on the include path (as PSL1GHT-era
  Makefiles have it), `<errno.h>`, `<netdb.h>` and `<poll.h>` resolved to
  the `net/` wrappers and declared nothing: `errno`, `EINTR`, `struct pollfd`
  were undeclared.  `net/errno.h` now includes `<sys/errno.h>` (and defines
  `error_t`) under newlib's `__ERRNO_H__` guard so it works in any include-path
  order, and `net/netdb.h` / `net/poll.h` include `../netdb.h` and `../poll.h`
  by relative path (`tests/sdk/net-include-dir-test.sh`).

## [v0.38.0] — 2026-12-14

### Added

- **`libm_sysnames`** (`<libm_sysnames.h>`): the system C maths library's
  remaining export names that newlib libm does not provide — the 21 vector
  float4 fast forms and their 21 underscore twins, the 39 underscore accurate
  vector twins, and the 21 underscore scalar fast forms (102 names, PPU ILP32 +
  LP64).  `libm_stub.a`'s linker script is now `GROUP(-lm_sysnames -lm)`, so a
  reference Makefile's `-lm_stub` resolves them without naming the addon.  Clean
  room: the bodies are our own libsimdmath inlines and newlib's public `<math.h>`
  functions.  Sample: `samples/math/hello-ppu-libm-sysnames`.

- **`libcontrol_console` TCP server** (`cellConsoleNetworkInitialize`,
  `cellConsoleNetworkServerInit`): hosts connect to the console's port (1713 by
  default) and get an ordinary console connection; `cellConsolePoll` accepts
  clients, runs their lines and drops those that hang up, without blocking.
  Sample: `samples/debug/hello-control-console-4`.

- **`libcontrol_console` screenshot plugin**
  (`<cell/console/plugins/screen_shot.h>`): `cellConsoleScreenShot` saves a
  region of the PSGL frame buffer as a 32-bit `.tga`, and
  `cellConsoleScreenShotPluginInit` adds a `screenshot <file> <width>
  <height>` console command.  GL is linked weakly, so applications without
  PSGL do not pull it in.  Sample `hello-control-console-5`.

### Changed

- **PPU executables link with `--gc-sections` by default.**  Both PPU
  toolchain files (`ps3-ppu-toolchain.cmake` and its LP64 twin) now pass
  `-Wl,--gc-sections`, so functions and data nothing reaches are left out of
  the image.  Every SDK sample builds and boots with the same output as
  before, and the SELFs are 43% smaller in total (median sample 0.56x the
  old size).  Configure with `-DPS3_NO_GC_SECTIONS=ON` to link without it,
  for example to rule the flag out when a function or data looks missing at
  run time.  PRX modules built with `ps3_add_prx` follow the same setting.

- **Faster SPU word copies at `-O2`**: the SPU compiler now counts the extra
  add a sub-quadword load needs when an array access has a misaligned base
  and a misaligned index (patch 0043), and picks pointer loads and stores
  for such loops.  On the SPU code-generation benchmark `copy_words` at
  `-O2` is 9.1% faster; `lz_decode` at `-O3` is 0.09% slower (one cycle
  each time a literal run starts); the other kernels compile to the same
  code.  Each changed function grows or shrinks by -16 to +96 bytes; with
  section alignment a program's `.text` moves by -128 to +128 bytes.

- **Faster SPU short loops over misaligned rows at `-O2`**: a loop with
  a small constant trip count that walks a row not aligned to 16 bytes now
  uses pointer loads and stores instead of paying an add per access
  (patch 0045).  On the SPU code-generation benchmark `particles` at `-O2`
  is 3.8% faster; the other kernels compile to the same code, and `-O3`
  and `-Os` output of the benchmark does not change.

- **Faster SPU byte tests**: the SPU compiler no longer compares a loaded
  byte against a character constant with a byte compare, which needed an
  extra `xsbh` before each branch; it compares the zero-extended word, as
  GCC 9.5 did (patch 0044).  On the SPU code-generation benchmark
  `state_machine` is 2.9% faster at `-O2` and `-O3`; the other kernels
  compile to the same code, and `-Os` output does not change.

- **`rsx-cg-compiler`: shorter fragment programs with fewer registers.**
  `normalize` reads its operand in place instead of copying it first; a
  comparison that only feeds a conditional write sets the condition code
  itself; `c.y = expr` and similar element writes go straight into the
  vector's lane instead of through a temporary and a `MOV`; an add fuses with
  a product it reads through a swizzle; and of the two instruction orders the
  compiler tries, the one with fewer registers is kept.
- **`rsx-cg-compiler`: scalar packing is part of the default level.**  A
  fragment program is also built with its scalar temporaries packed four to
  a register (until now only at `-O4`), and the build with the fewest
  registers, then the fewest instructions, is kept.  Measured on the console
  with the same sources built both ways, the build with fewer registers was
  the faster one in every case, also where it is a few instructions longer.
  `-O0` keeps the unpacked build where the program fits without packing;
  `-O4` now gives the default program.
  Together with the entry above, on a 477-program fragment corpus the
  default level emits 7.6% fewer instructions and 11.7% fewer registers than
  before the two changes, and no program uses more registers.
- **`rsx-cg-compiler`: `normalize` of a `half3` is one instruction.**  A
  fragment program that normalizes a half-precision 3-vector (a `half3`
  input, uniform or expression; not a half value held in a `float3`) now uses the hardware's `NRM` instruction, as
  the established compiler does, instead of a dot product and a
  divide-by-square-root.  The result is computed at half precision, so its
  last bits can differ from before.  `float3` operands and 2- or 4-wide
  vectors are compiled as before.  150 fewer instructions on the 477-program
  fragment corpus.

### Fixed

- **`rsx-cg-compiler`: an entry point that returns a helper's struct result
  writes its outputs.**  `return shade(v);` from an entry point with a struct
  return type stored no output.  When the helper contained an `if` or a loop
  the program still compiled, with exit status 0, and never wrote its colour;
  without control flow it was refused.  The call's result is now stored as if
  it had been assigned to a local first, and the two forms compile to the same
  container.  A struct-valued return expression the compiler cannot hand over
  (a cast, a helper that itself forwards another helper's struct) is refused
  with `entry-struct-return` instead.  Fragment and vertex programs.

## [v0.37.8] — 2026-12-12

### Added

- **SPU code-generation benchmark** (`samples/spu/hello-spu-codegen-bench`):
  eleven plain-C kernels (short copy loops, a tokenizer state machine,
  CRC32, insertion sort, ray-box slabs, particle bounces, LZ decode, a 4x4
  transform, a run-time-length record copy, flag-driven entity updates and
  1 KB to 8 KB copy and clear loops)
  run on one SPU thread, timed with the SPU decrementer
  (best of five) and checked by checksum.  Build it with two SPU compilers
  or two `-O` levels (`-DSPU_CGBENCH_OPT=-Os`) and compare the tick lines.

### Changed

- **Faster SPU copy and clear loops at `-O3`**: the SPU compiler no longer
  turns copy and clear loops into `memcpy` and `memset` calls at `-O3`
  (it already did not at `-O2` and `-Os`).  On the console the vectorized
  loops are faster than the calls: a 1 KB to 8 KB copy and clear runs 51%
  faster and a short variable-length record copy 14% faster; the other
  nine benchmark kernels compile to the same code.  The loops take more
  space than the calls: four measured SPU programs grow 7.1% at `-O3`
  (293504 to 314480 bytes of code).  `-ftree-loop-distribute-patterns`
  turns the calls back on.

- **Smaller SPU code at `-Os`**: the SPU compiler no longer pads `-Os` code
  with nops for dual issue.  Four measured SPU programs shrink by 3.5%
  (138928 to 134008 bytes of code).  `-Os` trades speed for size: on the
  SPU code-generation benchmark the change is between 3.3% faster and 1.8%
  slower per kernel.  `-O1`, `-O2` and `-O3` output is unchanged byte for
  byte, and `-mdual-nops=N` still sets the padding at any level.

- **Faster SPU code at `-O3` (and wherever loads and stores to different
  arrays interleave)**: the SPU compiler can again move a load above a store
  to another object, as SPU GCC 9.5 did.  On the SPU code-generation
  benchmark `copy_words` at `-O3` is 19.4% faster and `particles` at `-O3`
  2.9% faster; the other kernels compile to the same code.  New warning
  `-Wsub-quadword-align`: a writable static SPU variable with an `aligned`
  attribute below 16 bytes can share a 16-byte quadword with another object, and
  stores to the two may be reordered; give SPU data `aligned(16)` or more
  (`docs/design/spu-gcc16-port.md`, section 5).

### Fixed

- **PSL1GHT keyboard LED and modifier names**: `io/kb.h` takes both
  spellings of the `KbLed` and `KbMkey` members again.  The flat names
  (`led.num_lock`, `mkey.mkeys`) still work, and the header's own names
  (`led._KbLedU._KbLedS.num_lock`, `mkey._KbMkeyU.mkeys`) compile again;
  both name the same 4 bytes.

## [v0.37.0] — 2026-12-12

### Added

- **Portlibs for both data models**: `build-portlibs.sh` builds every
  portlib for ILP32 (`portlibs/ppu/lib`) and LP64 (`portlibs/ppu/lib/lp64`),
  so PSL1GHT-mode programs link zlib, libpng, freetype, pixman, cairo, libzip
  and the others too.
- **libspumars for both data models**: `libspumars`, `libspumarsjq` and
  `libspumarstask` are built for LP64 too (`ppu/lib/lp64`), so PSL1GHT-mode
  programs link them; the `libPSGLFX` stub is installed for both models.
- **`cgcomp` works without NVIDIA's Cg runtime.**  The bundled PSL1GHT
  shader compiler used to stop with "Unable to load Cg" wherever that runtime
  is not installed (Windows by default).  It now compiles the shader with
  `rsx-cg-compiler` and writes its usual `.vpo`/`.fpo` layout, so PSL1GHT
  Makefiles and `ps3_add_cg_shader` build unchanged; with the runtime
  installed it still uses NVIDIA's compiler (`CGCOMP_RSXCG=1` picks
  `rsx-cg-compiler` anyway).  Upstream PSL1GHT's `rsxtest` and `rsxtest_spu`
  build and render this way
  ([docs/tools/rsx-cg-compiler.md](docs/tools/rsx-cg-compiler.md#cgcomp-compatibility)).
- **Extra link inputs for PSL1GHT Makefile builds**: `PS3DK_PPU_LINK_EXTRA`
  and `PS3DK_SPU_LINK_EXTRA` on the make command line are added to every PPU
  or SPU link made through `ppu_rules` / `spu_rules`, with no Makefile edits.
  `tools/ps3dk-run/build-make-hook.sh` uses it to link the `ps3dk-run` hook
  into an unmodified PSL1GHT project (`-Wl,--wrap=main`), so it can run
  under the loader ([docs/tools/ps3dk-run.md](docs/tools/ps3dk-run.md)).
- **`libmstream` batch 2**: per-stream bus routing
  (`cellMSStreamSetRouting` / `Dry` / `Wet`, `ClearRouting`, `GetRouting`,
  `GetRoutingMask`, `GetRoutingWetDry`, `SetWetInGains`, `SetSub`),
  `cellMSStreamSetPitch`, the read skips, volume envelopes (`cellMSEnvSetup`,
  envelope bypass, `cellMSStreamGetCurrentEnv`, release through
  `cellMSCoreStop(CELL_MS_KEYOFF)`) and priority banks
  (`cellMSStreamSetPriorityLevel` / `Bank` / `BankThreshold` /
  `BankMaxLimit` and their getters).
- **The PSL1GHT build mode, `-mpsl1ght`**, builds PSL1GHT code the way
  PSL1GHT's own toolchain did: the LP64 data model (64-bit pointers and
  `long`; `-mno-lp64` keeps ILP32), GCC 7-era C accepted with warnings
  (`-fpermissive`: implicit declarations and int/pointer conversions are
  errors in GCC 14 and later), and libm in the default link, so math
  functions resolve whatever the library order.  The PSL1GHT tool names
  (`ppu-gcc`, `ppu-g++`, `ppu-c++`, `ppu-cpp`) imply it, so PSL1GHT
  Makefiles build unchanged; `-mno-psl1ght` turns it off.
  `powerpc64-ps3-elf-gcc` and the CMake files keep the platform defaults
  (ILP32, strict C).  Objects built with `ppu-gcc` by an earlier release are
  ILP32 and do not link with new LP64 ones: rebuild them, or build with
  `-mno-psl1ght`.  The mode also defines `__PS3DK_PSL1GHT__`, under which the
  SDK headers behave as PSL1GHT's toolchain did: `<sys/types.h>` declares no
  pthread types until `<pthread.h>` is included (code with its own pthread
  shim compiles), and `<sys/stat.h>` keeps `st_atime`, `st_mtime` and
  `st_ctime`.
- **`<sys/ipc.h>` and `<sys/shm.h>`** (in `librt`), so code written for
  System V IPC builds: lv2 has none, so `shmget`, `shmat`, `shmdt` and
  `shmctl` fail with `ENOSYS`, which ported code can test for.  `ftok`
  works, keyed on the path and id
  ([docs/sdk/posix-ipc-shm.md](docs/sdk/posix-ipc-shm.md)).  Sample:
  `samples/lv2/hello-ppu-shm`.
- **`<dlfcn.h>`, dynamic loading over PRX modules** (in `librt`):
  `dlopen` loads and starts a PRX, `dlsym` finds an export by name (through
  the same name hash the stub libraries use), `dlclose` stops and unloads
  it, and `dlerror` reports per thread.  Works in both ILP32 and `-mlp64`
  ([docs/sdk/posix-dlfcn.md](docs/sdk/posix-dlfcn.md)).  Samples:
  `samples/sprx/module-export` (`sample-dlfcn-loader`,
  `sample-dlfcn-loader-lp64`).
- **`<sys/mman.h>`, POSIX memory mapping** (in `librt`): anonymous `mmap`
  and `munmap` over lv2 user memory in 64 KiB pages, zero-filled, plus
  `mprotect`, `msync`, `madvise`, `posix_madvise`, `mlock`, `munlock`,
  `mlockall` and `munlockall`.  lv2 cannot map files or protect pages, so
  file mappings (`ENODEV`), `MAP_FIXED`, `PROT_NONE`, `PROT_EXEC` and
  read-only protection (`ENOTSUP`) are refused rather than ignored
  ([docs/sdk/posix-mman.md](docs/sdk/posix-mman.md)).  Sample:
  `samples/lv2/hello-ppu-mman`.
- **`<net/if.h>`, `<ifaddrs.h>` and `<sys/ioctl.h>`** (in `libnet`, with
  `-lnetctl_stub`): `getifaddrs`/`freeifaddrs`, `if_nametoindex`,
  `if_indextoname`, `if_nameindex`/`if_freenameindex`, and `ioctl` on sockets
  with `FIONBIO`, `FIONREAD`, `SIOCGIFCONF`, `SIOCGIFADDR`, `SIOCGIFNETMASK`,
  `SIOCGIFBRDADDR`, `SIOCGIFFLAGS` and `SIOCGIFMTU`.  The interfaces are
  `lo0` and the network device (`eth0` or `wlan0`), whose state and address
  come from netctl ([docs/sdk/posix-net-if.md](docs/sdk/posix-net-if.md)).
  Sample: `samples/network/hello-ppu-netif`.

### Changed

- **`libmstream` mixing**: streams reach the output through sub-buses and bus
  volumes (`cellMSCoreSetVolume*` on a bus); every bus volume, the master's
  included, starts at 0, so set the master volume before anything is heard.
  Resampling is linear up to half the output rate and Catmull-Rom above it;
  streams fade in over their first period after play and resume, and fade out
  over one period after pause or `CELL_MS_STOP`.
- **`libmstream` internal symbols** now use the reserved `__ps3dk_ms_` prefix,
  so they cannot collide with application names.

### Fixed

- **PSL1GHT Makefiles link against the LP64 libraries in the PSL1GHT build
  mode.**  Their own `-L$(PSL1GHT)/ppu/lib` came first, so an LP64 program
  found the ILP32 archives and the link failed ("uses the ILP32 data model
  ... cannot be linked together").  When the compiler builds LP64,
  `ppu_rules` now puts `ppu/lib/lp64` and `portlibs/ppu/lib/lp64` first;
  `PS3DK_PPU_MULTIDIR=` on the make command line overrides the detection.
- **`ps3dk-run`: quitting a hooked application from the XMB** no longer
  hangs the console on "Please wait" and reboots it.  The hook relaunched the
  loader on every exit, also inside the system's own quit-to-XMB sequence; it
  now notices the system's quit request (its own sysutil callback) and then
  exits to the XMB without relaunching the loader.
- **`<simdmath.h>` under PSL1GHT's include path** no longer recurses until
  the include depth limit: PSL1GHT's `ppu_rules` put `include/simdmath` on
  the search path, and with `PSL1GHT` set to the SDK the umbrella header's
  directory is a system directory that GCC searches after it, so
  `simdmath/simdmath.h` included itself.  It now names the umbrella header
  relative to itself.  Upstream PSL1GHT's `rsxtest` samples (through
  `vectormath`) failed this way.
- **A toolchain built from a fresh checkout makes SELFs from PSL1GHT
  Makefiles.**  `build-psl1ght.sh` now builds the `sprxlinker` from
  `tools/sprx-linker` when it is missing, so PSL1GHT's older one, which
  rejected the 64-byte process parameter section with "elf does not have a
  prx parameter section", is no longer left installed.
- **The PPU malloc heap grows on demand** (#431).  It used to commit one
  fixed 64 MiB arena before `main`: `malloc` failed once that was used, even
  with most user memory free, and the arena was taken whether a program used
  it or not.  The heap now reserves address space at start and takes memory
  in pages of the process's malloc page size (`SYS_PROCESS_PARAM`; 1 MiB by
  default) as it grows, up to the user memory available (208 MiB in a test
  program on the console and the emulator, against 48 MiB before).  Freed memory stays with
  the heap for reuse.  `PS3TC_HEAP_SIZE` now sets an upper limit instead of
  a fixed commitment, and `__ps3tc_heap_capacity()` returns that limit
  ([docs/abi/newlib-heap.md](docs/abi/newlib-heap.md)).

## [v0.36.0] — 2026-12-10

### Added

- **`libcontrol_console`, the control console** (`<cell/control_console.h>`,
  `-lcontrol_console_ppu`): 57 calls giving an application a command line
  that hosts drive over connections the application supplies (write,
  read-line and flush callbacks).  Application commands with multi-line
  continuation, built-in `help`, `pause`, `step`, `resume`,
  `_compatibility` and `_dump_commands`, recurring tasks run once per
  `cellConsolePoll`, command batches, and a custom allocator; typed variables
  (`<cell/console/plugins/variable_tracker.h>`: 8- to 64-bit integers,
  float, double, bool, string) in groups with optional namespaces, shown with
  `print` and `_dump_variables` and changed with `set`, with validators and
  a ready-made range/multiple validator; and performance tables
  (`<cell/console/plugins/performance_data.h>`: uint32, uint64 or double
  columns, optionally grouped, published once per frame) that hosts read with
  `perf_data_set_list`, `perf_data_set`, `perf_list`, `perf_group_list` and
  `perf_data`.  Tools get framed `_dump_commands`/`_dump_variables` output
  with optional delimiters and a hexadecimal `_compatibility` level.  The TCP
  and DECI3 servers and screenshots follow
  ([docs/sdk/libcontrol_console.md](docs/sdk/libcontrol_console.md)).
  Samples: `samples/debug/hello-control-console`,
  `samples/debug/hello-control-console-2`,
  `samples/debug/hello-control-console-3`.

- **`xmb-media`, a host tool for the XMB image assets**: `check` validates
  that `ICON0.PNG`, `PIC0.PNG`, `PIC1.PNG` and `PIC2.PNG` are PNG files of
  the documented XMB sizes and reports their colour type, bit depth and
  alpha; `convert` turns a
  PNG, JPEG or BMP into an exact-size PNG for one of them; `layout` places
  them in the package root next to `PARAM.SFO` without overwriting unless
  asked ([tools/xmb-media/README.md](tools/xmb-media/README.md)).

- **`libmstream`, the MultiStream audio mixer** (`<cell/mstream.h>`): the
  53 system, stream and core calls, mixing up to 512 streams into an
  8-channel `cellAudio` port on an SPU, either on an SPU thread group of its
  own (`cellMSSystemInitSPUThread`, `-lmstreamThreadAT3` / `-lmstreamThreadMP3`)
  or as a task on the application's SPURS instance (`cellMSSystemInitSPURS`,
  `-lmstreamSPURSAT3` / `-lmstreamSPURSMP3`), in both PPU ABIs.  PCM input
  (16-bit either byte order, or float) with per-stream 8 x 8 volume
  matrices, pause, bypass, buffer refill, auto-close and stop callbacks,
  and bus routing with cycle checks.  The AT3 and MP3 archive names play PCM
  only for now; decoders, sub-bus and wet processing come later
  ([docs/sdk/libmstream.md](docs/sdk/libmstream.md)).  Sample:
  `samples/audio/hello-mstream-1` (both initializers).

### Changed

- **The `ps3dk-run` hook injector**
  (`tests/hardware/psgl-sample-boot/run-hook-inject.cmake`) finds executables in
  every directory of a project, so an application added with `add_subdirectory`
  and one with a C++ `main` can be hooked for loader runs.
  `PS3DK_RUN_HOOK_TARGETS` selects targets wherever they are defined, and a
  name that does not exist or is not an executable fails the configure.  So
  does a project where nothing gets hooked, and one that adds the same source
  directory twice.

### Fixed

- **Profiler capture retention:** a completed capture no longer ends with
  `PS3DK_PROF_ERETENTION` on a file system that refuses `fsync` through a
  read-only descriptor; the current capture is synced through a writable one
  before it is indexed.

## [v0.35.0] — 2026-12-08

### Added

- **`cellGcm<X>Measure` and `cellGcm<X>MeasureSize` for 76 more GCM
  commands** (146 functions, in
  `<cell/gcm/gcm_measure_variable.h>`, included by `<cell/gcm.h>`): draws,
  inline arrays and index arrays, inline transfers, nops, vertex-program
  constants and parameter blocks, transfers, labels and reports, textures,
  surfaces, perf-mon markers, the program loads and the Pointer and
  AlignedPointer forms (the AlignedPointer forms have Measure only).  Each one
  counts exactly the words the command itself writes for those arguments, with
  no write to the caller's buffer, no call to its callback and no change to a
  Pointer form's pointer argument; it allocates nothing, so it cannot fail.
  `Finish`, `Flush`, `SetFlip` and `SetWaitFlip` count 2, 0, 19 and 4 words.
  A linked profiler and the `libgcm_cmddbg` checker ignore the commands a
  Measure counts, so a check callback may itself measure.
- **libsnd3 Batch 5: the public SMF API and the internal core and SMF
  wrappers**, with the `hello-snd3-5` sample: 51 functions implemented, plus
  `cellSnd3SMFBind`, which validates its arguments and returns
  `CELL_SND3_ERROR_SYNTH` (bounded binding is available through
  `_cellSnd3SMFBind`).
- **`samples/gcm/hello-ppu-gcm-measure`**: each frame is a command segment
  sized exactly from its commands' `MeasureSize`, written through a context
  that ends at that size, then called; it checks the size, the callback,
  guard words and every pixel.

### Changed

- `hello-ppu-voice` is now an audible `cellVoice` PCM loopback (a phrase
  goes in, the engine output plays through a cellAudio port), and
  `hello-ppu-audio-out-devices` ends with a short two-note chime.

## [v0.34.0] — 2026-12-07

### Changed

- The release zip no longer ships the profiler development probes
  `samples/profiling/ext-probe`, `overhead-bench` and `spurs-job-zones`: they
  compile the profiler's library sources and build only inside the source
  tree.

### Fixed

- **`spu_madd`, `spu_msub`, `spu_nmadd` and `spu_nmsub` on `vec_double2` in
  the PPU `<spu2vmx.h>`** now always round once, as the SPU does (GCC patch
  0092).  They used plain expressions, so without contraction (at `-O0` or
  with `-ffp-contract=off`) the result could differ from the SPU in the
  last bit, and `spu_nmadd` / `spu_nmsub` gave `+0.0` where the SPU gives
  `-0.0`.  At `-O2` the negated forms are now one instruction shorter.

### Added

- **`cellGcmTransferData`.** The transfer of `cellGcmSetTransferData`
  without its DMA-context packet (the copy runs between the memories the last
  transfer mode selected), with `cellGcmTransferDataUnsafe`, Inline and C++
  forms.  It is not in the platform documentation; its words were measured.
- **`cellGcmSetFragmentProgramOffsetUnsafe` and
  `cellGcmSetFragmentProgramParameterPointerUnsafe`.**  The checked forms'
  words with no space checks; their UnsafeInline spellings now call them.
- **Flip command forms.**  `cellGcmSetFlipUnsafe`, `cellGcmSetWaitFlipUnsafe`
  and `cellGcmSetFlipWithWaitLabel` (with Unsafe, Measure and MeasureSize
  forms): the flip makes the RSX wait for a label value first.  Not in the
  platform documentation; behaviour measured.  The UnsafeInline spellings of
  `cellGcmSetFlip` and `cellGcmSetWaitFlip` now call the Unsafe forms.
- **GCM Pointer and inline-transfer commands.**
  `cellGcmSetInlineTransfer`, `cellGcmSetInlineTransferPointer`,
  `cellGcmSetInlineTransferAlignedPointer`,
  `cellGcmSetVertexProgramConstantsPointer`,
  `cellGcmSetVertexProgramConstantsAlignedPointer`,
  `cellGcmSetVertexProgramParameterBlockPointer` and
  `cellGcmSetVertexProgramParameterBlockAlignedPointer`, in the C, Unsafe,
  C++, Inline and UnsafeInline forms on the PPU and the SPU.  The Pointer
  forms write the command header and return its data area for the caller
  to fill; the AlignedPointer forms first pad with NOPs so that area starts
  on a 16-byte boundary.  `cellGcmSetInlineTransfer` writes to the location
  set last (`cellGcmSetTransferLocation`).
- **CellCgb program loads take a context.** `cellGcmSetVertexProgramLoad`,
  `cellGcmSetVertexProgramLoadSlot`, `cellGcmSetFragmentProgramLoad` and
  `cellGcmSetFragmentProgramLoadLocation` are now context forms
  (`CellGcmContextData *` first) on the PPU and the SPU, with `...Unsafe`,
  Inline and UnsafeInline forms; the no-context spellings remain as C++
  overloads on the PPU.  C code that called the no-context form passes the
  context now (`gCellGcmCurrentContext` for the old behaviour).
- **Unsafe forms of the Cg program commands.** `cellGcmSetVertexProgramUnsafe`,
  `cellGcmSetFragmentProgramUnsafe`, `cellGcmSetVertexProgramParameterUnsafe`
  and `cellGcmSetFragmentProgramParameterUnsafe`: the checked forms' words
  without the room checks; their UnsafeInline forms now use them.
- **Unsafe forms of the texture commands.** `cellGcmSetTextureUnsafe`,
  `cellGcmSetTextureBorderUnsafe`, `cellGcmSetTextureControlUnsafe`,
  `cellGcmSetTextureControlAlphaKillUnsafe`, `cellGcmSetTextureFilterUnsafe`,
  `cellGcmSetTextureFilterSignedUnsafe`, `cellGcmSetTextureAddressUnsafe`,
  `cellGcmSetTextureAddressAnisoBiasUnsafe`,
  `cellGcmSetTextureAddressAnisoBiasRemapUnsafe`,
  `cellGcmSetTextureOptimizationUnsafe`, `cellGcmSetTextureRemapUnsafe` and
  `cellGcmSetVertexTextureUnsafe`: the same words as the checked forms without
  the room check.  Their UnsafeInline forms now use them.
- **Fragment program by offset; constants from main memory.**
  `cellGcmSetFragmentProgramOffset` binds a fragment program whose
  microcode sits at a given offset and location, and
  `cellGcmSetFragmentProgramParameterPointer` sets a fragment-program
  constant from data already in RSX-visible main memory (one transfer per
  microcode location; the data must already be in microcode order).
- **Eight more GCM commands.** `cellGcmSetTransferLocation`,
  `cellGcmSetVertexProgramRegisterCount`, `cellGcmSetVertexDataBase`,
  `cellGcmSetUserCommand`, `cellGcmSetWriteBackEndLabelForConditional`,
  `cellGcmSetWriteTextureLabelForConditional`, `cellGcmSetVertexData1f` and
  `cellGcmSetNoParanoidTextureFetches`, in the C, Unsafe, C++, Inline and
  UnsafeInline forms on the PPU and the SPU, with Measure / MeasureSize
  for all eight.  The link-time
  `cellGcmSetVertexData1fUnsafe` now writes through the same native writer.
  `hello-ppu-cellgcm-state-tour` gains groups for them.
- **SPU GCM address helpers.** `<cell/gcm_spu.h>` gains
  `cellGcmSpuGetLabelAddress`, `cellGcmSpuGetNotifyDataAddress`,
  `cellGcmSpuGetReportDataAddressLocation`, `cellGcmSpuAddressToOffset`,
  `cellGcmSpuGetDmaGetVecUint4Ls` and `cellGcmSpuGetDmaPutVecUint4Ls`, so SPU
  code can find labels, reports and notify data and convert addresses to RSX
  offsets from an IO->EA table in local storage.  `<cell/gcm.h>` adds
  `CellGcmOffsetTable`, `cellGcmGetOffsetTable`, `CellGcmNotifyData` and
  `cellGcmGetNotifyDataAddress`.  `hello-spu-gcm-address` checks every helper
  against the PPU's answers.
- **Half-float helpers.** `<cell/gcm.h>` declares `cellGcmGetFloatToHalf`,
  `cellGcmGetHalfToFloat` and `cellGcmSwap16Float32` for the PPU and SPU.
  Float to half truncates the mantissa toward zero, gives an unsigned zero
  below the smallest normal half, and clamps beyond +-65504; half to float is
  exact; the swap exchanges the two 16-bit halves of a fragment-program
  constant.
- **Debug-font console drawing control.** `cellDbgFontConsoleEnable` and
  `cellDbgFontConsoleDisable` turn drawing of a console on and off (a disabled
  console still takes output), and `cellDbgFontConsoleClear` empties a
  console buffer.  `hello-ppu-dbgfont-console` cycles through them.
- **MD5, SHA-1 and SHA-2 on an SPU through SPURS.** `<cell/hash/libmd5SPURS.h>`,
  `libsha1SPURS.h`, `libsha224SPURS.h`, `libsha256SPURS.h`, `libsha384SPURS.h`
  and `libsha512SPURS.h` (one library each) declare, for each algorithm,
  `cell<Alg>SpuCreateTask2`, `ProcessData`, `CheckStatus` and `EndTask2` for
  one hash on one SPURS task, and `CreateStreamingTasks`, `ProcessStreamData`,
  `CheckStreamStatus`, `GetStreamResult`, `GetStreamTaskStatus` and
  `TerminateStreamingTasks` for up to 64 concurrent streams over several
  tasks.  `hello-spurs-hash` checks every digest, including 64 streams.
- **DECI3 and foot-switch system calls.** `<sys/deci3.h>` declares
  `sys_deci3_open`, `sys_deci3_create_event_path`, `sys_deci3_close`,
  `sys_deci3_send` and `sys_deci3_receive` (system calls 880-884) with their
  error codes, and `<sys/fsw.h>` declares `sys_fsw_connect_event` and
  `sys_fsw_disconnect_event` (633-634).  On the tested retail console all
  seven probe calls returned `ENOSYS`; `hello-deci3-fsw` reports this as
  unavailable.
- **Internal LV2 system calls.** Provisional register interfaces for system
  calls that have no documented API, each pinned to the public source it
  comes from (`docs/sdk/lv2-internal-syscalls.md`):
  `sys_process_wait_for_child`, `sys_process_get_status`,
  `sys_process_detach_child`, `sys_process_kill`,
  `sys_process_wait_for_child2` and `sys_process_get_sdk_version` in
  `<sys/process.h>`, `sys_overlay_get_sdk_version` in `<sys/overlay.h>`,
  `sys_event_port_connect_ipc` in `<sys/event.h>`, the I/O buffer pool in
  `<sys/io_buffer.h>`, kernel trace in `<sys/trace.h>`, internal PRX calls
  in `<sys/prx.h>`, RSX kernel calls in `<sys/rsx.h>`, storage in
  `<sys/storage.h>`, the gamepad ycon interface in `<sys/gamepad_ycon.h>`
  and the BD emulator command in `<sys/bdemu.h>`.  Unverified argument
  meanings and project-chosen raw register forms are documented, as are the
  names whose syscall or packet numbers are not publicly sourced.  The
  `hello-lv2-internal-1` to `-4` samples make only queries and invalid-handle
  calls and report unavailable or emulator-stub results separately from
  validated ones.
- **libsnd3.** `libsnd3.a` (both ABIs) with `<cell/snd3.h>`,
  `<cell/snd3/snd3_internal.h>` and `<common/sdhd3.h>`: the HD3 sound-bank
  parser, the command queue, the voice backend and manager, the core API and
  the SMF sequencer.  The backend is our own PPU software synthesizer,
  described with its output path, timing and per-call work caps in
  `docs/sdk/libsnd3.md`.  `CellSnd3DataCtx` and `CellSnd3VoiceBitCtx` are
  opaque; `cellSnd3BindSoundData`, `cellSnd3GetVoice` and
  `cellSnd3GetVoiceByID` are documented unsupported forms with bounded
  alternatives.  The `hello-snd3-1` to `-4` samples check each batch in
  memory.
- **libsheap internals.** `<cell/sheap/sheap_internal.h>` (included by
  `<cell/sheap.h>`) declares the node-state tree, `mfc_memset`,
  `_cellSheapMemset`, `_cellSheapInitialize` and the keyed-heap
  `_cellKeySheap*` transitions, with independently designed semantics in
  `docs/sdk/libsheap.md`; `hello-spu-sheap-internals` checks them on an SPU
  with a full teardown.
- **Measure for `cellGcmSetAnisoSpread` and `cellGcmSetVertexData1f`.**  Both
  always write 2 words; the Measure generator now accepts a writer whose word
  is computed by a reviewed pure value helper, and pins each helper's body.
- **Measure for 14 more GCM commands.** `cellGcm<X>Measure` and
  `cellGcm<X>MeasureSize` for the call, jump and return commands and eleven
  more commands that always write the same number of words.
- **The libsnd3 samples are audible.**  `hello-snd3-1` to `-4` play a short
  melody through a cellAudio port after their checks: straight on the synth
  backend, through the voice manager, through the core API and through the
  SMF sequencer.  `samples/audio/common/` holds the shared player and the
  listening content (a sine waveform encoded to VAG at startup, tuned so note
  60 is C4).
- **Sample: `hello-spu-camera-raw`.**  PlayStation Eye RAW8 (Bayer) frames
  demosaiced on four SPU threads and shown, checked byte for byte against
  the PPU demosaic of `hello-ppu-camera-raw`.
- **Samples: `hello-spu2vmx-check` and `hello-vectormath-bench`.**  The first
  runs the PPU `<spu2vmx.h>` emulations and a real SPU on the same inputs and
  compares every lane; the second times matrix, vector, culling, particle
  and trigonometry loops as scalar, PPU vector and SPU vector code against a
  checker that rejects NaN and infinity results.

## [v0.33.0] — 2026-12-05

### Added

- **GCM command sizes: `cellGcm<X>Measure` and `cellGcm<X>MeasureSize`.**
  For the 88 commands that always write the same number of words
  (`tests/sdk/gcm-measure-supported.txt`), `cellGcm<X>Measure(ctx, ...)` advances
  `ctx->current` by that count without writing anything or calling the context
  callback, and `cellGcm<X>MeasureSize(n, ...)` returns `n` plus it
  (`<cell/gcm/gcm_measure.h>`, included by `<cell/gcm.h>`; `libgcm_cmd`).
  `scripts/gen-gcm-measure.py` admits a command only when its size is a
  constant provably from the source, and lists the others with the reason
  (`tests/sdk/gcm-measure-rejected.txt`); `tests/regression/gcm-measure-battery`
  checks every supported measure against its command.

- **PPU stack back traces (`<cell/dbg.h>`, `libdbg.a`).**
  `cellDbgPpuThreadCountStackFrames` and `cellDbgPpuThreadGetStackBackTrace`
  report the calling thread's return addresses, innermost first, in ILP32
  and LP64. See `docs/libdbg.md`.

- **Debug-checked GCM commands.** Define `CELL_GCM_DEBUG` and link
  `libgcm_cmddbg.a` (ILP32 and LP64) in place of `libgcm_cmd.a`, and every
  GPU command packet is checked as it is written. A failed rule is reported
  through `gCellGcmDebugCheckCallback`, or as one printed line, and the
  program carries on. Also declared: `cellGcmDebugCheck`,
  `cellGcmDebugCheckEnable`, `cellGcmIsDebugCheckEnabled`,
  `cellGcmDebugTextureCheck`, `cellGcmDebugFinish` and
  `gCellGcmDebugCallback`. Without the define, nothing changes in the
  generated code. See `docs/gcm-debug.md`.

- **Scalar vector math.** `vectormath/scalar/c` and `vectormath/scalar/cpp`:
  the plain C and C++ (no SIMD) vector math, from the same open-source
  release as the SIMD versions, installed for the PPU and the SPU. Add
  `<prefix>/include/vectormath` to the include path and include
  `<scalar/cpp/vectormath_aos.h>` or `<scalar/c/vectormath_aos.h>`.

- **GCM commands on the SPU.** `<cell/gcm_spu.h>` and `libgcm_spu.a` let SPU
  code build RSX command lists in local store with the same `cellGcmSet*`
  calls and C++ `cell::Gcm` forms as the PPU. The SPU has its own
  `cellGcmSetupContextData`. A full buffer goes to the callback; the
  checked writers refuse when there is no callback, when the callback
  refuses, or when it makes no room. PPU-only calls (init, flips, IO
  mapping, flush, finish and the current-context forms) are compile errors
  on the SPU. The GCM headers now also install into `spu/include`. See
  `docs/gcm-spu.md`.

- **Inline and UnsafeInline command spellings.** Every checked GCM command
  also has `cellGcm<X>Inline` and `cellGcm<X>UnsafeInline` forms, the
  `cell::Gcm::Inline` and `cell::Gcm::UnsafeInline` namespaces, and a
  `CellGcmContext` class in each, on the PPU and the SPU. UnsafeInline calls
  the unchecked writer where one with the same signature exists, and
  otherwise the checked command (`tests/sdk/gcm-inline-fallbacks.txt`).

- **`<cell/gcm/gcm_struct.h>`.** Gives the GCM structure types
  (`CellGcmSurface`, `CellGcmTexture`, `CellGcmConfig` and the rest), on its
  own or with `<cell/gcm.h>` in either order, for code that includes it
  directly.

- **Vector math SoA and by-value C forms.** The structure-of-arrays vector
  math (`<vectormath/c/vectormath_soa.h>`, `<vectormath/c/vectormath_soa_v.h>`,
  `<vectormath/cpp/vectormath_soa.h>`) and the by-value C AoS forms
  (`<vectormath/c/vectormath_aos_v.h>`) are installed for the PPU and the SPU,
  from the public BSD-licensed release; the C++ SoA header was an empty stub.
  Each SoA value holds four AoS values, one per lane, and converts to and from
  them.

- **Console A/B timing.** `scripts/perf-ab/` builds the PPU benchmark
  samples against two installed SDKs (`build.ps1`), runs them on the console
  in interleaved rounds through ps3dk-run (`run.ps1`), and prints the table
  (`report.py`): per kernel and per workload phase, the medians, B against A,
  each side's range and a faster / slower / within-spread verdict, with any
  checksum difference reported as a failure. See `docs/perf-ab.md`.

- **GPIO header.** `<sys/gpio.h>` declares `sys_gpio_set` and `sys_gpio_get`
  (LV2 syscalls 630 and 631) with the LED and DIP-switch device ids and
  their user-available bit masks, for development hardware.

- **IPv4, ICMP and TCP headers.** `<netinet/ip.h>` declares the IPv4 header
  (`IP_HDR`, with `ip_v`/`ip_hl` and the `ip_get_*`/`ip_set_ver_hl` helpers)
  and the fragment flags; `<netinet/icmp.h>` declares the ICMP header
  (`ICMP_HDR`, echo/gateway/fragment fields) and the message types and
  codes; `<netinet/tcp.h>` is present for portable code that includes it.

- **GCM command-word macros.** `<cell/gcm/gcm_method_data.h>` declares the
  `CELL_GCM_METHOD_HEADER_*` and `CELL_GCM_METHOD_DATA_*` macros (29 headers,
  35 data words: textures, vertex textures, vertex data arrays, indexed
  draws, vertex program load, constants and timeout) for code that writes a
  command buffer itself. Each word equals what the matching `cellGcmSet*`
  function emits for the same arguments.

- **More GCM commands.** `cellGcmSetVertexData2f`, `3f`, `2s`, `4s`, `4ub`
  and `Scaled4s`, `cellGcmSetVertexDataArrayFormat` and
  `cellGcmSetVertexDataArrayOffset` (the two halves of
  `cellGcmSetVertexDataArray`), `cellGcmSetVertexProgramStartSlot`, and
  `cellGcmSetPolygonStippleEnable` and `cellGcmSetPolygonStipplePattern`, in
  the C, C++, Inline and UnsafeInline forms on the PPU and the SPU, with
  link-time `Unsafe` forms for the five that lacked one.

- **Samples for the new interfaces.**
  - `hello-ppu-gcm-debug-check`: the debug-checked GCM commands
    (`CELL_GCM_DEBUG`, `libgcm_cmddbg.a`).
  - `hello-spu-gcm-clear`: GCM command lists built on the SPU with
    `<cell/gcm_spu.h>` and CALLed by the PPU.
  - `hello-ppu-gcm-fp-control` and `hello-ppu-gcm-swizzle`: pixel-checked
    fragment-program control and swizzled-texture panels.
  - `hello-ppu-gcm-label-retire`: label retirement under a CALLed command
    segment.
  - PlayStation Eye samples:
    - `hello-ppu-camera-settings`: 14 camera settings live, with a
      controller panel, measured ranges and four display sizes.
    - `hello-ppu-camera-events`: capture driven by libcamera's event queue,
      in function-call and direct read modes.
    - `hello-spu-camera-convert`: frames converted on four SPU threads, byte
      for byte equal to the PPU converter.
    - `hello-ppu-camera-raw`: the Eye's RAW8 Bayer mode, with its colour order
      measured against a YUV picture (BGGR), and live RAW frames demosaiced on
      the PPU.

### Fixed

- **`cellGcmSetDrawBegin` invalidates the vertex file.** An immediate-mode
  draw now emits the same vertex-file invalidate (three zero words to
  `INVALIDATE_VERTEX_FILE`) before `BEGIN_END` as every other draw command
  already did; it is 6 words instead of 2. `librsx`'s `rsxDrawVertexBegin`
  emits the same 6 words.

- **`cellGcmSetTransferData` ends with an `OFFSET_OUT` reset.** Each
  transfer (safe and unsafe) now closes with one write of 0 to the transfer
  object's `OFFSET_OUT`, so it is 2 words longer.

- **`cellGcmSetVertexAttribInputMask` writes the mask.** It was an empty
  stub; it now emits the vertex attribute input mask (method 0x1ff0) with
  the 16-bit mask, and `cellGcmSetVertexAttribInputMaskUnsafe` is added to
  the link-time forms. `cellGcmSetVertexProgram` already writes the
  program's own mask there, so a call made after it now overrides that
  mask: a clear bit disables the attribute.

- **SPU C++ vector math under `-Wextra`.** The SPU C++ AoS classes no longer
  declare a copy assignment operator, so code that copies a `floatInVec`,
  `boolInVec` or vector, point or quaternion compiles with
  `-Wall -Wextra -Werror` (it failed with `-Wdeprecated-copy`).

- **Negative short vertex components.** `rsxDrawVertex2s`, `rsxDrawVertex4s`
  and `rsxDrawVertexScaled4s` pack two 16-bit components per word. A negative
  first or third component sign-extended over the component beside it, so
  `{-2, 5}` was sent as `{-2, -1}`. Each component now stays in its own
  half-word.

## [v0.32.0] — 2026-12-02

### Added

- **Samples for the new interfaces.** `hello-ppu-mouse-datalist` (buffered
  mouse input through `cellMouseGetDataList`), `hello-ppu-audio-out-devices`
  (read-only list of the audio output devices through the multi-device
  queries), `hello-spu-math` (SPU vector math through `<math.h>` alone) and
  `hello-ppu-fp-register-bench` (the console cost of a fragment register,
  for the shader compiler's register-versus-instruction choices).

- **`CellMouseInfo` answers to the system's member names.** `max_connect`
  and `now_connect` name the same members as `max` and `connected`; the
  layout is unchanged.

- **SPU `<math.h>` declares the SIMD math functions.** On the SPU,
  `<math.h>` alone now declares `sincosf4`, `sqrtf4` and the rest of the
  vector math library, as the platform header does, in C and C++; the
  scalar library and `M_PI` are unchanged. Define `_PS3DK_MATH_NO_SIMDMATH`
  for the scalar library alone. The PPU `<math.h>` is unchanged.

- **Open PSID header.** `<sys/ss_get_open_psid.h>` declares
  `sys_ss_get_open_psid` (LV2 syscall 872) and `CellSsOpenPSID`, the
  console's 128-bit open identifier.

- **Multi-device audio output.** `<cell/cell_audio_out.h>` declares
  `cellAudioOutSetDeviceMode`, `cellAudioOutRegisterDevice`,
  `cellAudioOutUnregisterDevice`, `cellAudioOutGetDeviceInfo2` and
  `cellAudioOutGetAvailableDeviceInfo` (link `libsysutil_avconf_ext_stub`),
  with `CellAudioOutDeviceMode`, `CellAudioOutSoundMode2`,
  `CellAudioOutDeviceInfo2`, `CellAudioOutRegistrationOption` and
  `CellAudioOutDeviceConfiguration`.

- **SPU module (spudll) header, PPU side.** `<cell/spudll.h>` (with the
  `<cell/spudll/error.h>` and `<cell/spudll/spudll_types.h>` aliases)
  declares `cellSpudllHandleConfigSetDefaultValues` and
  `cellSpudllGetImageSize`, the handle configuration and the 16-byte-aligned
  module handle, constants and error codes. Both functions were already in
  the `libspudll` stubs but no header declared them.

- **USB PSP communication header.** `<cell/usbpspcm.h>` declares the
  27 `cellUsbPspcm*` functions (init with a memory pool, connect callback,
  bind, blocking and asynchronous send/receive/reset, data wait), their
  records, constants and error codes. The functions were already in the
  `libusbpspcm` stubs but no header declared them.

- **Mouse data-list types.** `<cell/mouse.h>` declares `CellMouseDataList`
  and `CellMouseTabletDataList`, and `cellMouseGetTabletDataList` takes the
  tablet list instead of `void *`. They are the same records as
  `<io/mouse.h>`'s `mouseDataList` and `mouseTabletDataList` (the SDK now
  owns that header), so either spelling goes to either API; the entry count
  is reachable as `list_num` and as `count`, and `CellMouseList` remains as
  an alias.

- **Overlay module header.** `<sys/overlay.h>` declares overlay modules:
  `sys_overlay_load_module`, `_load_module_by_fd`, `_unload_module`,
  `_get_module_list`, `_get_module_info` and `_get_module_info2` (LV2
  syscalls 450-455), the module and segment information records, and
  `SYS_OVERLAY_PARAM()` for naming a module. The records keep the kernel's
  32-bit layout in both data models.

- **Web browser header.** `<cell/sysutil_webbrowser.h>` (and the
  `<sysutil/sysutil_webbrowser.h>` alias) declares the system web browser:
  the version-1 and version-2 configuration records and setters, browser
  create/navigate/destroy, the system lifecycle callback and its events,
  and the error codes. The functions were already in the `libsysutil`
  stubs but no header declared them.

- **`isnan`, `isinf` and `isfinite` in shaders.** `rsx-cg-compiler` now lowers
  them for `float` and `half` scalars and vectors (component-wise `bool`
  results); a fragment program calling one was refused before.

- **NP Matching2 event and record types.** `<cell/np2/matching2.h>` declares
  the records the Matching2 library reports: room, room member, owner and
  signaling update info, room and lobby message and invitation info, the
  lobby data, member and update records, the external room member and lobby
  records, the internal binary attribute records, search filters and room
  group configs. The responses and requests that carried an untyped
  `void *` to one of these now point at the record type.

### Changed

- **Fragment programs use fewer registers.** When the instruction schedule
  keeps more values live than the order a fragment program was lowered in,
  `rsx-cg-compiler` also builds the lowered order and keeps whichever uses
  fewer registers without using more instructions. Over the SDK sample
  shaders registers drop by 20% at the default level, and two community
  shaders that ran out of registers now compile.

- **The coverage report counts module variables.** `coverage-report` treats a
  platform module variable as covered when our stubs define its import slot
  (`<name>_vslot`), which is how the SDK headers read it. The six `libsync2`
  caller-thread-type and notifier globals and `sys_prx_version` were listed
  as missing although they work; coverage is now 4345 of 4805 (90.4%).

- **Counted loops with a constant trip count of 8 or more hint their
  branch taken on Cell.** The PPU compiler emits `bdnz+` for such loops
  (about 10% faster per iteration on the console) and keeps the plain
  `bdnz` for shorter and unknown counts, where a static hint measured up to
  2.4x slower. GCC patch 0091.

### Fixed

- **C runtime import stubs carry the system's import attributes.**
  `nidgen` wrote import attributes 0x0009 into every generated `.lib.stub`
  header; the system's C runtime and language-support libraries (libc, libm,
  libstdc++) carry 0x0001. The attributes are now per-library data, and
  `libc_stub.a` (and libm/libstdc++ when built) uses 0x0001.

- **LP64 ABI correction: SPURS info and the `gcm_tool.h` records.** Under
  `-mlp64`, `CellSpursInfo.traceBuffer` and `.namePrefixLength` were 8 bytes
  wide (shifting every later member) while the SPURS module writes 32-bit
  values, and `gcm_tool.h`'s `CellGcmConfig`, `CellGcmOffsetTable` and
  `CellGcmContextData` used native pointers where `<cell/gcm.h>` uses 32-bit
  ones. They now have the system layout in both data models;
  `namePrefixLength` is `uint32_t`. ILP32 is unchanged; LP64 objects using
  these records must be rebuilt.

- **LP64 ABI correction: lightweight condition variables, SPU images and
  sync2 records.** Under `-mlp64`, `sys_lwcond_t.lwmutex`,
  `sys_spu_image_t.segs`, the `CellSync2ThreadConfig` pointers (including the
  elements of its notifier table), the callbacks of
  `CellSync2CallerThreadType` and `CellSync2Notifier`, and
  `CellSync2QueueAttribute.elementSize` were 8 bytes wide, while the system
  libraries read 32-bit values. They now have the system layout in both data
  models. ILP32 and SPU are unchanged; LP64 objects using these records must
  be rebuilt.

- **LP64 ABI correction: font library records.** Under `-mlp64` the font
  records (`CellFont`, `CellFontConfig`, `CellFontEntry`,
  `CellFontMemoryInterface`, `CellFontGlyph`, `CellFontRenderer`,
  `CellFontRendererConfig`, `CellFontRenderSurface`, `CellFontImageTransInfo`,
  `CellFontVertexesGlyph`, `CellFontGetOutlineVertexesIF`,
  `CellFontGraphicsDrawContext`, `CellFontLibraryConfigFT`,
  `CellFontInitGraphicsConfigGcm`, `CellFontRenderSurfaceGcm`) laid out their
  pointers, callbacks and reserved storage 8 bytes wide, while the font
  library reads 32-bit ones. They now have the system layout in both data
  models. ILP32 is unchanged; LP64 objects using these records must be
  rebuilt.

- **LP64 ABI correction: sysutil parameter records.** Under `-mlp64`,
  `CellMusicExportSetParam`, `CellScreenShotSetParam`,
  `CellStorageDataSetParam`, `CellSysCacheParam`, `CellUserInfoListSet`,
  `CellUserInfoTypeSet` and the OSK dialog's `CellOskDialogCallbackReturnParam`,
  `CellOskDialogInputFieldInfo` and `CellOskDialogSeparateWindowOption`
  laid their pointers out 8 bytes wide, while the system utilities read 32-bit
  ones. Their pointers are now 32-bit in both data models, matching the
  system layout. ILP32 is unchanged; LP64 objects using these records must be
  rebuilt.

- **PNG calibration parameters in LP64 builds.** `CellPngPCAL.parameter` is
  an array of 32-bit string pointers, but only the pointer to the array was
  narrowed, so an LP64 build indexed 8-byte elements. The elements are now
  32-bit PRX pointers in both data models.

- **NP Matching2 room records point at the right attribute records.**
  `SceNpMatching2RoomDataInternal.roomBinAttrInternal` and
  `SceNpMatching2RoomMemberDataInternal.roomMemberBinAttrInternal` were
  declared as `SceNpMatching2BinAttr *`, but the library fills them with
  24-byte internal attribute records, so indexing them read the wrong bytes.
  They are now `SceNpMatching2RoomBinAttrInternal *` and
  `SceNpMatching2RoomMemberBinAttrInternal *`. The room record's member list
  is also reachable as `memberList`, next to the four fields it holds.

- **SPU barrier and queue Try forms return `CELL_SYNC_ERROR_BUSY`.** A
  refused `cellSyncBarrierTryNotify`, `cellSyncBarrierTryWait`,
  `cellSyncQueueTryPush`, `cellSyncQueueTryPop` or `cellSyncQueueTryPeek`
  now returns `CELL_SYNC_ERROR_BUSY` (0x8041010a), as the platform's SPU
  library does (they returned `CELL_SYNC_ERROR_AGAIN`). The queue Try forms
  retry a lost reservation instead of reporting it, and
  `cellSyncQueueClear` takes the push flag before the pop flag.

## [v0.31.0] — 2026-11-30

### Added

- **The PPU linker links objects built by the platform's own toolchain.**
  Prebuilt PPU libraries and middleware from the platform SDK (their ELF
  header carries the Lv-2 marker 0x1000000, and their 32-bit function
  descriptors take the TOC word from relocation 107) now link with ours and
  run: binutils patch 0009.
- **Line, clip, anisotropy and notify GCM commands.** `cellGcmSetLineWidth`,
  `cellGcmSetLineStippleEnable`, `cellGcmSetLineStipplePattern`,
  `cellGcmSetClipMinMax`, `cellGcmSetAnisoSpread`, `cellGcmSetNotify` and
  `cellGcmSetNotifyIndex`, with their `*Unsafe` forms in `libgcm_cmd.a` and the
  C++ overloads. `cellGcmSetLineStipplePattern` takes the pattern by pointer;
  `cellGcmSetNotify` takes no argument and emits a NOTIFY followed by a NOP;
  `cellGcmSetNotifyIndex` selects one of the eight main-memory notify slots.
- **Texture sampler GCM commands.** `cellGcmSetTextureBorder` (the texture
  load with an explicit border bit), `cellGcmSetTextureRemap`,
  `cellGcmSetTextureAddressAnisoBiasRemap` (adds the signed remap),
  `cellGcmSetTextureControlAlphaKill`, `cellGcmSetTextureFilterSigned` (the
  per-component signed switches), and the safe forms of
  `cellGcmSetVertexTextureAddress`, `-Filter`, `-Control` and `-BorderColor`,
  with their C++ overloads. The existing texture commands emit the same words
  as before.
- **Inline-array draw GCM commands.** The safe forms of
  `cellGcmSetDrawInlineIndexArray32` and `cellGcmSetDrawInlineIndexArray16`,
  and `cellGcmSetDrawInlineArrayPointer`,
  `cellGcmSetDrawInlineIndexArray32Pointer`,
  `cellGcmSetDrawInlineIndexArray16Pointer` and their `AlignedPointer` forms,
  each with its `*Unsafe` form in `libgcm_cmd.a` and the C++ overloads. The
  pointer forms open an inline data packet and return its address for the
  caller to fill; the aligned forms first pad with NOPs so the data starts on
  a 16-byte boundary.
- **Surface-window and report-transfer GCM commands.**
  `cellGcmSetSurfaceWindow` (`cellGcmSetSurface` with an explicit window
  origin and pixel center) and `cellGcmSetTransferReportData` (copies report
  entries to main memory with the copy engine), with their `*Unsafe` forms and
  C++ overloads, plus the `*Unsafe` forms of `cellGcmSetReportLocation` and
  `cellGcmSetTimeStamp`.
- **`cellGcmSetPerfMonTrigger` and `cellGcmCallbackForSnc`.** The
  performance-monitor trigger (wait for idle, then trigger; safe and `*Unsafe`,
  with the C++ overloads) and the ordinary-function call to the context
  callback that code built to avoid calls through function pointers uses.
- **Performance-monitor markers and vertex-program slot moves.**
  `cellGcmSetPerfMonMarker`, `cellGcmSetPerfMonPushMarker` and
  `cellGcmSetPerfMonPopMarker` (safe, `*Unsafe` and C++ forms) write the
  tagged NOP packets the performance tools read. `cellGcmCgSetInstructionSlot`
  and `cellGcmCgSetInstructionSlotUCode` move a vertex program to another
  instruction slot, rebasing its branch targets. `cellGcmCgGetInstructionSlot`
  now returns `CELL_GCM_ERROR_FAILURE` for a program that is not a vertex
  program, as the platform does.
- **Static branch removal for fragment programs.**
  `cellGcmCgStripBranchesFromFragmentUCode` removes the IF/ELSE/ENDIF
  constructs whose condition is set by a MOV from an inline constant, keeps
  the rest (kept IF, LOOP and REP get their offsets rewritten for the
  shorter program) and leaves a fence where a removed IF was.

### Changed

- **The PPU compiler avoids the Cell's microcoded instruction forms by
  default.** On the PPU, record-form shifts, rotates, extends and masked ANDs
  (`rlwinm.`, `extsb.`, `andi.`, ...), the sign-extending loads (`lha`, `lwa`,
  `lwax`) and `lmw`/`stmw` run as microcode. The compiler now emits the
  equivalent non-microcoded sequence instead (patches 0086-0090); on the
  console the affected code runs 10-45% faster (speed probe: sign-extend loop
  -45%, flag tests -23%, short loops -10%; codegen workload: parse -13%,
  sort-preds -19%, short loops -11%). `-mgen-cell-microcode` restores the old
  forms. Objects built by an earlier compiler keep working; rebuild to get the
  faster code.
- The libgcm error codes now carry the platform values: `CELL_GCM_ERROR_FAILURE`
  is 0x802100ff (was 0x802b0001) and `CELL_GCM_ERROR_INVALID_VALUE` 0x80210003
  (was 0x802b0002); `CELL_GCM_ERROR_NO_IO_PAGE_TABLE`, `_INVALID_ENUM`,
  `_INVALID_ALIGNMENT` and `_ADDRESS_OVERWRAP` are added. Code that compares a
  GCM result with these names needs a rebuild.
- `cellGcmSetSurface` sends a 4096-pixel-tall surface's window height as
  4095, the field's limit; other heights are unchanged.
- The FIFO ring-wait message prints only for waits of 100 ms or more, at most once every 2 s.

<!-- New entries go here while work is in progress; promote them to a
     dated, version-tagged section at release time. -->

### Fixed

- **SPU barriers and queues interoperate with the PPU's.** The SPU
  `cellSyncBarrier*` and `cellSyncQueue*` functions now use the layout and
  protocol of the PPU `cellSync` functions, so one barrier or queue can be
  shared by PPU and SPU threads. The barrier counts arrivals up and marks
  release with bit 15 (it was a one-shot down counter in the other half of
  the word, so an SPU arrival on a PPU-initialised barrier changed nothing),
  and re-arms after the last waiter. The queue's next slot wraps at the
  depth, and a push or pop counts its element when it begins, so neither
  side reads a slot the other is still writing.

- **`sfo` reports failures in its exit status.** It exits 0 on success, 1
  when an operation fails and 2 on a usage error (its command-line error
  paths printed the error and exited 0), so build scripts that check its
  status stop on the failure. It also keeps its key/value pairs on the heap
  instead of the stack.

## [v0.30.0] — 2026-11-28

### Added

- **`samples/toolchain/ppu-speed-probe` and
  `samples/toolchain/ppu-codegen-workload`.** Two PPU samples for comparing
  builds on the console: a probe that times single kernels (integer, branch,
  memory, import-call and C++ patterns) and a six-phase workload that prints
  per-phase frame rates, for A/B runs of compiler, runtime and linker
  changes.
- **`samples/toolchain/spu-codegen-workload`.** Six SPU kernels (SIMD
  multiply-add, byte shuffles, branchy scalar code, a 4x4 transform,
  select-based min/max and a double-buffered DMA loop), each timed with the
  SPU decrementer, with a checksum per kernel and the SPU program's `.text`
  size, for A/B runs of SPU code generation on the console.
- **`samples/gcm/hello-ppu-gcm-ring-stress`.** Fills a small GCM command ring
  many times per second with occasional CALLs and checks that the RSX keeps
  making progress; prints the ring-wrap count and the time spent waiting for
  ring space.

### Changed

- **The GCM command ring wraps without draining the RSX.** When the ring
  fills, the CPU now publishes the finished lap, writes the jump back to the
  start of the ring, and goes on writing behind the RSX's read position;
  it waits only when it is a whole ring ahead. Before, every wrap waited for
  the RSX to execute everything queued and park at the start of the ring,
  so CPU and RSX stopped overlapping at each wrap. The profiler builds of
  `libgcm_cmd` (`libgcm_cmd_prof_auto`, `libgcm_cmd_prof_fifo`) keep the
  previous wrap for now. `ps3tc_fifo_wrap_stats` counts wraps and the time
  spent waiting for ring space.

- **Traceback tables are off by default on the PPU target.** Nothing in
  this toolchain reads them and GDB uses `.debug_frame`, so the default is
  now `-mtraceback=no`, which drops the table after every function.
  `-mtraceback=full` and `-mtraceback=part` still emit them.
- **Smaller Windows SDK.** The PPU and SPU compiler executables in the
  Windows package are shipped without their debug sections, and the host
  builds map the source checkout out of the paths they record.

- **`librt` is built with `-O2`.** The pthread layer, the system-call
  wrappers and the errno mapping in `librt.a` (and the opt-in
  `librt_profwait.a`) were compiled without optimisation.
- PPU target (cell64lv2): `MALLOC_ABI_ALIGNMENT` is now 128 bits
  (was 64) — the C++ `__STDCPP_DEFAULT_NEW_ALIGNMENT__` predefine
  and the aligned-new dispatch threshold both now match the
  target's largest type, a 16-byte VMX quadword. The ordinary
  `_mallocr` on this target already returns 16-byte-aligned blocks
  (newlib patch 0015 sets its `MALLOC_ALIGNMENT` to 16, and the
  size/split math carries that alignment — `chunk2mem` is aligned at
  heap acquisition and sizes/splits are rounded, `realloc` included);
  `vec_malloc` is a separate API (`_memalign_r(...,16,...)`) and
  `vec_mallocr`'s `MINSIZE` is `sizeof(struct malloc_chunk)` (32 under
  LP64), neither of which is the guarantee. `BIGGEST_ALIGNMENT` is
  128 bits, so the previous 8-byte threshold was understating the
  promise and made every `new` of a type holding a vector (or any
  16-byte-aligned field) call the aligned `operator new` — now they
  use plain `operator new` in both ILP32 and LP64. Behaviour change
  for code that overloaded the aligned operator new and relied on
  16-byte-aligned types reaching it. Note that this is also a broader
  allocator ABI promise: the compiler now assumes 16-byte alignment
  for `malloc`, `calloc`, `realloc`, `strdup` and `strndup`, so a
  custom `malloc` replacement must return 16-byte-aligned blocks.
  On the console, `ppu-codegen-workload`'s cxx-objects phase measured
  +0.99% fps against the v0.29.0 baseline, but the import stubs and
  other phases varied by up to ±2.4%; the A/B should be read as mixed
  measured evidence, not an isolated speedup. The console
  malloc-alignment probe (2322 results, 0 misaligned, 0 null) passed
  in both ILP32 and LP64.

- **Shorter SPRX import calls in ILP32.** Import stubs in the default ILP32
  ABI now use the same tail-call form as LP64: the stub saves the caller's
  TOC, loads the export's entry and TOC from its descriptor and branches
  without linking, and `sprx-linker` turns the caller's post-call `nop` into
  the TOC restore. The save and restore keep each ABI's width: ILP32 stubs
  save a 4-byte word with `stw` and callers restore it with `lwz`, the same
  word an ILP32 call through a function pointer saves and reloads; LP64
  stubs keep `std` and `ld`. Each import call saves the stub's
  link-register save and restore and a second call/return pair. Executables
  must be relinked against the regenerated stub archives.

- **Faster SPRX import calls: the first data segment of an executable now
  starts on an odd multiple of 64 KB.** `lv2.ld` places the segment that holds
  the constructors, the import stub slots, `.opd` and `.got` at the next 64 KB
  boundary with bit 16 set. Before, its base followed the text size. In the
  import-call workload measured on the console (`ppu-codegen-workload`, with
  identical code and only the base changed from 0x120000 to 0x130000), the
  import phase went from 74.2 to 95.6 fps and the C++ allocation phase from
  72.8 to 77.8 fps; the other four phases were within 0.3%. The gap costs at
  most 64 KB of address space and nothing in the file. This holds while no
  input section at the start of that segment needs more than 64 KB
  alignment: a larger alignment is kept, and the base is then an even
  multiple of 64 KB. Executables must be relinked to get it.

### Fixed

- **`cellGcmSetDrawArrays` with a vertex count of 0 no longer floods the
  command buffer.** The count was decremented as an unsigned value, so a
  zero-vertex draw wrote about 8000 batches of 2047 words. A zero count
  now emits nothing, in both `libgcm_cmd` and `librsx`; a zero-count
  `cellGcmSetDrawIndexArray` no longer emits an empty begin/end pair.

## [v0.29.0] — 2026-11-26

### Added

- **`ps3dk-run`: run a SELF on a console over the network.** The PS3DK
  Loader PKG (`tools/ps3dk-run/loader`), the run hook linked into the launched
  application, the `ps3dk-run` host tool (paired 32-byte key, authenticated
  frames, side-file upload, a `/dev_hdd0/tmp` file service, an optional
  watchdog) and `hook-check.py` / `hook-check.ps1`, which confirm a build
  carries the hook. Guide: [docs/tools/ps3dk-run.md](docs/tools/ps3dk-run.md).
- **`ps3dk-prof rsx-frame --shader-dir DIR`.** Names the programs of RSX frame
  captures from a folder of `.vpo`/`.fpo` containers by canonical hash: the
  viewer's **Shader folder…** scan, now shared by both (one level, at most 4096
  entries and 64 MiB, first file in path order wins).
- **Static texture fetch counts.** Each program's TEX, TXP, TXL, TXB and TXD
  instructions (a vertex program's TXL), per opcode and texture unit, counted
  from its ucode with the NV40 disassembler: from the capture's program bytes,
  else from a matched shader-folder container. Shown per program and per draw
  in `rsx-frame` text and JSON and in the viewer's Summary, Shaders and Shader
  view.
- **Passed samples per draw.** RSX frame captures read the ZPASS counter
  value beside every draw's AUTO timestamps (decoder 5): each draw has a
  passed-sample count when ZPASS counting was on, with its counting state
  (counting, off, forced, paused, untouched). The request flag
  `PS3DK_PROF_RSX_FRAME_PIXELS` (viewer: Force pixel counting) turns
  counting on around every captured draw the app has it off for, never
  once the app has used the counter in that frame. The reader derives each
  draw's share of its render target, overdraw per target, raw ticks per
  sample in isolated views, and an early-z note ("shading >= count" for
  programs that kill fragments). In `rsx-frame` text and JSON, and in the
  viewer's draw table (Samples), Summary and overdraw panel.
- **Zcull per draw.** The zcull enables, direction, format, limits and
  stencil cull from the command stream; INVALIDATE_ZCULL and
  CLEAR_ZCULL_SURFACE as per-draw events; the regions
  `cellGcmBindZcull` / `cellGcmUnbindZcull` bind on the owner thread
  (ZCULL_REGION records), joined to each draw's depth buffer. Zcull
  statistics reports are reserved, not read yet.
- `samples/gcm/hello-ppu-prof-pixels`: known answers for the counts and the
  zcull state, with a checker.
- **Bound texture slots.** Each draw's fragment texture slots carry a bound
  state: bound (enabled and sampled by the fragment program), disabled (stale
  state still holding a format), enabled but not sampled, or unknown. In
  `rsx-frame --draw` and `--json` (`texture_slots`) and in the viewer's
  Textures tab, which no longer lists stale disabled slots.
- **DualShock 3 bench sample.** `samples/input/ds3-bench` shows buttons, sticks
  and pressure values and fires 200 ms pulses on each rumble motor, with port
  selection, pressure-mode restore, length-checked records and reconnect
  handling. Its pad lifecycle has native host tests.
- New sample `samples/sprx/module-segments` (both ABIs) and regression rows
  `sprx-segments` / `sprx-segments-lp64`: a module that exports two libraries
  and writes its own `.data` and `.bss` in `module_start` and `module_stop`,
  with a loader that prints a verdict for every step.
- New sample `samples/sprx/vsh-plugin` (both ABIs) and regression row
  `sprx-vsh-plugin` (ILP32): a VSH plugin for webMAN MOD's
  `/loadprx.ps3` and `/unloadprx.ps3`. `module_start` starts a worker with
  `sys_ppu_thread_create` and `module_stop` joins it; on a thread with no
  caller (the plugin loader's) each ends with the bare exit system call, and
  `module_stop` first sends the final stop report. A loader runs the
  game-process path. The pattern is documented in `docs/tools/prx-gen.md`.
- The regression battery boots PRX modules from all three containers
  (#20): besides the `.fake.self` / `.fake.sprx` pairs, the `sprx-segments`
  and `sprx-vsh-plugin` rows boot a raw `.elf` that loads the unsigned
  `.prx` and a real `.self` that loads the real-signed `.sprx`, each staged
  alone with its loader (six new rows: both ABIs for `sprx-segments`, ILP32
  for `sprx-vsh-plugin`). `sprx-load` and
  `sprx-module-macros` still boot only the fake pair.
- New sample `samples/gcm/hello-ppu-gcm-dxt`: DXT1, DXT3 and DXT5 textures
  drawn beside their uncompressed source. On frame 120 it copies the
  framebuffer back with `cellGcmSetTransferImage` and checks every source
  texel of all six panels (384 checks), saves the image and a receipt, and
  prints `gcm-dxt: PASS` only when all of them match. The texture bytes come
  from `tools/dxt-encoder`, and a host test regenerates them and requires
  the committed header to match.

### Changed

- **`rsx-cg-compiler`: large fixed-count fragment loops stay loops.** A `for`
  with a known trip count was always expanded, so a noise octave loop cost
  its whole body once per trip. A loop whose trip count times its body size
  exceeds 150 operations is now emitted as a hardware `LOOP` with that trip
  count, the point at which the established compiler does the same for a
  braced body; it may open with one `if (c) break;`. (The established
  compiler expands a body that is a single unbraced statement whatever its
  size; such a loop is kept here as well.) A four-octave value-noise loop
  goes from 162 instructions to 54. Smaller loops, loops that index an array by their
  induction variable, and loops the hardware loop cannot carry are expanded
  as before.
- **`rsx-cg-compiler`: no register self-copies in fragment programs.**
  `lerp` of a value computed just before left a `MOV` that copied a register
  onto itself; those are no longer emitted. Across the two measured shader
  sets that removes 1611 fragment instructions, about 1.8%.
  A conditional assignment left the same copy as the first instruction of
  its select; that one is gone as well.
- **`rsx-cg-compiler`: a vector built from one value is one fragment `MOV`.**
  `float4(d, d, d, 1.0)` copied `d` into the result one lane at a time;
  adjacent copies of one source into different lanes of one register are
  now a single `MOV`.
- **`rsx-cg-compiler`: float and integer literals fold together.**
  `1.5f * 4.0f` was folded to one constant, `1.5f * 4` was computed by the
  shader: a constant written as `1.8556f * 255 / 224` cost three
  instructions. Such arithmetic is now done at compile time.
  A matrix whose rows are constants is read as inline constants instead of
  being copied into registers a lane at a time.
- **`rsx-cg-compiler`: scalars share registers when a fragment program runs
  out of them.** Every temporary took a whole register, also a scalar that
  uses one lane of it, and a program holding more than 48 values at a time
  was refused. Such a program now has its scalars packed four to a register.
  A program that fits is compiled as before.
- **`rsx-cg-compiler`: `fwidth`, and `step` in a vertex program.**
  `fwidth(x)` was not declared; it is now the larger of `
  ddx(x)
  ` and
  `
  ddy(x)
  `, as the established compiler computes it. `step` was refused in
  a vertex program and is now one `SGE`.
- **`rsx-cg-compiler`: a fragment entry may return from inside an `if`.**
  `if (back) return a; ... return b;` in the entry function was refused with "more
  than one return block" outside two narrow shapes, though the same body in a
  helper compiled. Such an entry is now compiled the way the helper is.
- **`rsx-cg-compiler`: `-O4` packs scalars into shared registers.** `-O4` was
  accepted and did nothing. It now gives every scalar temporary of a fragment
  program one lane of a shared register: over the measured shader sets that is
  5% and 13% fewer registers in total, for 0.7% and 2% more instructions (a
  copy the default level drops can survive). `-O0` to `-O3` and `--nofastmath` remain accepted
  for compatibility and still change nothing; `--help` and the guide say so.
- **`rsx-cg-compiler`: `-O4` is never worse than the default level.** Packing
  every program made some of them longer. `-O4` now builds each fragment
  program both ways and keeps the packed one only when it uses fewer
  registers and has no more instructions; otherwise the output is the
  default program. The comparison uses the register count the container
  declares and the number of instructions without inline constant blocks.
  Over the two measured shader sets the declared register totals go from
  2129 to 2038 and from 8380 to 7613, with no program longer. A program
  whose packed build fails while its default build succeeds simply keeps
  the default build; how often that happens is not measured.
- **`rsx-cg-compiler`: vertex programs use the homogeneous dot product and write outputs directly.**
  `mul(M, float4(p, 1.0))` built the float4 in a register and took four `DP4`s
  of it; it is now four `DPH`s of `p`. A value computed into a register only to
  be copied whole to an output is computed into the output. The usual
  two-matrix position transform goes from 12 instructions to 9.
  A copy that places a value in other output lanes (a scalar result into one
  lane, a reordered vector) is folded the same way.
- **`rsx-cg-compiler`: loop variables are updated in place.** In a hardware
  loop, a variable that changes every iteration (`amp *= 0.5`) was computed
  into a second register and copied back at the end of each iteration. The
  instruction that computes it now writes the variable's register directly
  wherever nothing later in the iteration still needs the old value.

### Fixed

- **PRX/SPRX modules now load and run on retail consoles (#137).** Three
  layout problems the emulator accepted are fixed in `prx-gen`,
  `lv2-prx.ld`, the PRX crt and `<sys/prx_module.h>`:
  - every `PT_LOAD` now carries the SPU read bit, which retail Lv-2 requires
    (load failed with `0x80010007`);
  - export records (`.lib.ent`: each library and the management record) are
    28 bytes (`0x1c`), not 44. Lv-2 walks them in fixed `0x1c` steps, so a
    module with more than one export record hung in `sys_prx_start_module`.
    Import records stay 44 bytes. The management record is now version 0 and
    also exports the `module_info` variable;
  - a module is linked as a code segment (`0x00400005`) and a separate data
    segment (`0x00600006`) instead of one writable and executable segment,
    whose first store to the module's own `.data` or `.bss` froze the
    process. `prx-gen` now judges each relocation by whether its two ends
    share a segment: a `bl` through a function's `.opd` descriptor and a
    TOC-relative access to data beside the TOC are accepted, a cross-segment
    `REL64` is emitted for the loader, and relocations that cannot survive the
    segments moving apart are refused.

  `prx-gen check` now refuses a segment without the SPU read bit (or a
  writable one without the SPU write bit), an export record that is not
  `0x1c` bytes, an import record that is not `0x2c` bytes, and a writable and
  executable segment. `prx-gen build` refuses a writable and executable
  segment and sets the SPU bits. Modules must be relinked with this SDK.

- **PRX modules with no TOC entries of their own.** With nothing in `.got`,
  the linker dropped the section and based the TOC on `.lib.stub`, in the code
  segment, so every TOC-relative access to `.rodata` or `.data` crossed
  segments and `prx-gen` refused the module (a module that only imports a
  liblv2 function was enough). `lv2-prx.ld` now always keeps `.got`, with one
  word, in the data segment.
- **`sys_ppu_thread_exit` on a thread with no TLS area.** The exit ran
  librt's cleanup (thread_local and pthread key destructors), which reads TLS,
  so a thread the kernel created without a TLS area faulted. Cobra runs a VSH
  plugin's `module_start` and `module_stop` on such a thread. The exit now
  checks r13 first, reading nothing from memory, and on such a thread ends
  with the bare exit system call (41) and no cleanup; the joiner still gets
  the exit code. Threads with a TLS area keep the cleanup as before.
- **`sys_ppu_thread_create` and `sys_ppu_thread_exit` in a PRX module.** They
  pulled librt's thread layer into the module, which is TLS-based, so a module
  that started a thread failed to link. Modules now get the pair from the new
  `liblv2prx.a`, which `ps3_add_prx` and `lv2-prx.specs` link ahead of
  librt: no TLS and no
  heap, so `module_start` can start a thread even on a thread with no TLS
  area. A module has no thread_local or pthread key cleanup to run.
- **Hooked samples see their arguments.** The `main` that
  `run-hook-inject.cmake` adds called the sample's own `main` with no
  arguments, so on a console every hooked sample saw `argc` 0 and none of the
  arguments given to `ps3dk-run` after `--`. It now passes `argc`/`argv` with
  the hook's marker removed, and still calls a C++ `int main()` without them.

- **`make_self`, `make_self_npdrm`, `make_sprx`: the certified-file header's data length is
  the data the file stores.** They wrote the input ELF's size there, although
  the segments are stored compressed, so the header claimed more data than the
  file holds. A loader that checks the header against the file refused such a
  file before loading it: PS3HEN's VSH plugin loader rejected every
  real-signed `.sprx` (webMAN's load page reported nothing), while the same
  file loaded in a game process. The field is now the file size minus the
  header length, as in firmware-signed files.
- **`rsx-cg-compiler`: a struct passed by value to a helper function.** Inside
  the helper, the parameter's members did not take the argument's values. A
  fragment helper read the entry inputs named by the struct's semantics, so
  every write the caller had made to the argument was dropped and the program
  compiled to the wrong value with exit 0; when the caller had a variable
  with the parameter's name, the helper read that variable instead (vertex
  programs too). The parameter now carries the argument's members, through
  any number of helper levels, and a struct type without semantics, which was
  refused, compiles. A local copied whole from another struct (`V l = i;`)
  keeps a write made to the source before the copy, and a vertex helper given
  the entry's struct input whole no longer needs the entry to have read every
  member first. A member the argument never assigned, and a helper's result
  passed straight in as the argument, are refused by name.
- **`rsx-cg-compiler`: `break` and `continue` in a `for` loop with a known
  trip count.** Such a loop is expanded iteration by iteration, and a body
  with `break` or `continue` was refused, in the entry function and in a
  helper. Each exit now sets a flag and the statements it skips, including
  every later iteration after a `break`, are compiled under that flag. The
  loop must declare its own induction variable and step with a single
  expression; other loops keep the behaviour they had.
- **`libps3dkprof`: live viewer auto-start in `PS3_PROF_WAITS=MANUAL` and `EXT`
  links.** The observed-wait link check refused any link in which the automatic
  lifecycle anchor (`__ps3dk_prof_startup_anchor`) was cross-referenced, so the
  supported live auto-start combination (the live start member is in the wait
  archives and its only reference to the anchor is a weak one, used to detect an
  automatic lifecycle on exit) could not link at all. The check now refuses
  anchor definitions only (a `startup.o` member, from the automatic lifecycle
  archive or a mixed-in one); the expected weak reference from
  `live_autostart.o` passes.
- **`ps3dk-prof` tests: a shared temporary-name race in the `auto_rsx`
  CLI tests.** Several tests in the `auto_rsx` test suite wrote their CLI
  input to a temporary file named only by process id and one or two
  small values (content length, or a frame range, or nothing).  Two tests
  that pass the same fixture and can run on different worker threads
  (`ring_export_round_trips` and
  `ring_export_window_through_the_cli` both pass the `ring` fixture)
  produced the same name, and each thread removes its file just before its
  own read — so one thread's remove could land between the other thread's
- **`abi-verify`: `.opd` descriptors are checked as 8-byte `{entry, TOC}`
  pairs.** It inferred a 4-byte stride from the relocations and required a
  TLS relocation at the end of each descriptor, so it misread correct
  objects. Each descriptor is now an entry word pointing into code and a TOC
  word that is an `R_PPC64_ADDR32` against `.TOC.`; a 64-bit or TLS
  relocation in `.opd`, or one that falls on no descriptor, is refused, and a
  linked image's `.opd` is checked from its bytes. The six
  `.sys_proc_prx_param` pointers are checked in objects and in linked images,
  where the PPU GUID and `sys_process_enabled` pointers may be null.
  A non-zero `e_flags` is now an advisory on a relocatable object and
  still a failure on a linked image.
  write and its CLI process opening the input, and the CLI then reported
  "no such file" and returned exit 3.  Every test in this file that
  names its CLI input with `temp_dir()` now appends a process-wide
  monotonically-increasing counter so concurrent callers have distinct
  files; the counter pattern is already used elsewhere in the
  test suite for the same reason.

## [v0.28.8] — 2026-11-21

### Fixed

- **`PS3_PROF_LIVE_AUTOSTART` with `PS3_PROF_AUTO` on CMake 3.28.** The PPU
  toolchain files now name one project-include file, which includes the
  selected profiler modules in order, so `PS3_PROF_WAITS`,
  `PS3_PROF_LIVE_AUTOSTART` and `PS3_PROF_AUTO`, in every combination they
  support, configure on CMake older than 3.29. A `CMAKE_PROJECT_INCLUDE` the project sets itself
  still runs, first.
- **`PS3_PROF_AUTO` link identity without the toolchain on `PATH`.** The trial
  link that records the link's inputs ran the driver's linker command without
  the environment the driver gives it, so the linker was looked up on `PATH`
  and the executable's link failed unless the toolchain's `ppu/bin` was on
  `PATH`. It now runs with the driver's own search paths.
- **Texture format documentation.** The `gcmTexture.format` description in
  `<rsx/gcm_sys.h>` names the defined `GCM_TEXTURE_FORMAT_DXT23`,
  `GCM_TEXTURE_FORMAT_DXT45` and `GCM_TEXTURE_FORMAT_G8B8` in place of three
  macros that do not exist, and describes the value as one base format plus a
  layout flag (`SWZ`/`LIN`) and a coordinate-mode flag (`NRM`/`UNRM`).
- **`scripts/build-cell-stub-archives.sh` under a parallel make.** It ran
  `make clean all` as one command, which a parallel make (`MAKEFLAGS=-j`) could
  run out of order and stop on a missing wrappers object; it runs `make clean`
  and `make all` separately. It also finds `nidgen` under `CARGO_TARGET_DIR`
  when that is set.

### Changed

- `samples/gcm/hello-ppu-prof-auto-verdicts` stops at configure with a message
  naming `-DPS3_PROF_AUTO=ON` when `PS3_PROF_AUTO` is off, instead of building
  a sample that records nothing. `scripts/build-all-samples.sh` configures it
  with the option.
- The release workflow builds with one exact Rust (`scripts/ci-pin-rust.sh`,
  1.100.0) and checks it in every job that installs Rust, as it does for CMake.

## [v0.28.0] — 2026-11-21

### Added

- **RSX label and report reservations.** `<cell/gcm/ps3tc_gcm_labels.h>`, included
  by `<cell/gcm.h>`, declares which label and local-report indices the system,
  libPSGL and the profiler reserve, and which are the application's.
  `cellGcmGetReservedLabelRanges`, `cellGcmGetReservedReportRanges`,
  `cellGcmGetLabelOwner` and `cellGcmGetReportOwner` query them. A host test
  fails if SDK or sample code uses an index outside the declared set. See
  [docs/gcm-labels.md](docs/gcm-labels.md).

- **Non-blocking label query.** `cellGcmIsLabelPassed(index, serial)` reads a
  label once, with a `sync` after the read, and compares it in 32-bit serial
  arithmetic, so frame serials may wrap.

- **Main-memory arena samples.** `samples/gcm/hello-ppu-gcm-main-arena` draws
  vertices, indices and a texture from a `cellGcmMapMainMemory` arena and checks
  the result by readback. `samples/gcm/hello-ppu-gcm-label-reuse` tests whether
  back-end and texture labels are written late enough for the arena to be reused,
  with controls that show whether the platform can detect a label written too
  early.

- **Heterogeneous profiling sample.** `samples/profiling/heterogeneous-workload`
  alternates checked PPU and SPE computation with light and heavy RSX rendering.
  It includes named PPU capture scopes, per-worker telemetry, raw GPU reports,
  an on-screen status display and a profiling-disabled comparison build.

- **Profiler companion validation.** `ps3dk-prof check-pair` verifies an arc
  capture against its timing companion and returns success only for a verified
  final pair. Refused and provisional pairs return a failing exit status.

- **RPCS3 source-debug launcher.** `ps3_add_debug_rpcs3()` adds a debug target,
  loads the unstripped ELF in GDB and holds short programs before main while
  attaching, using a private emulator configuration. The sample covers PPU
  breakpoints, locals and backtraces in both ABIs. RPCS3 stepping and resuming
  at an enabled breakpoint remain unreliable; the documented workaround uses
  temporary breakpoints and disables the current breakpoint before continuing.
  Windows GDB packaging and the released Linux GDB dependency fix remain pending.

- **Profiler live viewer auto-start (opt-in).** With `PS3_PROF_LIVE_AUTOSTART=ON`
  (CMake) or `PS3DK_PROF_LIVE_AUTOSTART=1` plus `-lnet -lsysmodule_stub`, any
  profiler build starts the live agent after init, with no application code.
  This covers plain, extension, wait, function, counter, the classic automatic
  lifecycle, and `PS3_PROF_AUTO` builds. The runtime brings up the network it
  needs, stops the agent after the capture is finalized (a connected viewer
  gets `END`), and releases only its own network hold. Off by default; see
  "Live viewer auto-start" in [docs/profiler-guide.md](docs/profiler-guide.md)
  for when to turn it on, its cost, and the optional `PS3_PROF_LIVE_PORT` and
  `PS3_PROF_LIVE_NET_POOL_KB` settings.

- **Profiler PC viewer and live link.** `ps3dk-prof-viewer` opens a capture
  file or connects to a running app over TCP and shows the timeline, frames,
  zones, counters and the pages listed below. RSX time is measured on the RSX
  clock and mapped to PPU time through clock anchors; SPU zones are timed in
  decrementer ticks. The extension archives (`libps3dkprof_ext*.a`) are
  installed for both ABIs, and an LP64 extension build is supported.

- **Wait observation (opt-in).** Linking the observed runtime
  (`librt_profwait` with the wait profiler archives, `PS3_PROF_WAITS`) records
  pthread mutex, timed-mutex and condition waits: the waiting thread, the call
  site, the elapsed ticks and the results. The viewer has a Waits page. Turn it
  on to find lock contention; leave it off otherwise, since the app then links
  an observed runtime variant and every recorded wait adds a record.
  Default archives are unchanged.

- **Automatic function paths (opt-in).** Building your own sources with
  `-finstrument-functions` and linking `libps3dkprof_func.a` (or
  `libps3dkprof_ext_func.a`) records a bounded call tree per thread, with call
  counts and inclusive, self and child time, and no zone macros.
  `ps3dk-prof paths --functions` and the viewer's Hot paths page show it, named
  from the linked ELF. Turn it on to find where PPU time goes without marking
  code; leave it off for timing-sensitive measurements, since every
  instrumented call pays the hook cost.

- **Automatic RSX profiler (`PS3_PROF_AUTO`).** A CMake option that profiles
  an app's GCM command stream with no app code: per-draw RSX timing from
  report pairs, frame marks at flips, and per-frame verdicts (RSX-bound,
  pacing, PPU-side or UNKNOWN with the reason). It covers draws in CALL
  segments, times a CALL as one block when its draws cannot all be timed,
  keeps clock anchors that bracket the RSX timestamp, and gives bounded
  verdicts when only part of a frame is timed. `ps3dk-prof auto` reads it
  (`--json`, `--ops`, `--by-tag`). The profiler takes local reports 1024-2047
  and labels 246-247.

- **Capture windows.** The profiler records zones, counters, waits, function
  paths, AUTO rows and draw timing only while a window is open (see Changed).
  `PS3DK_PROF_CAPTURE_WHOLE_RUN()` records the whole run;
  `PS3DK_PROF_CAPTURE_BEGIN(name)` / `PS3DK_PROF_CAPTURE_END()`,
  `PS3DK_PROF_CAPTURE_FRAMES(name, n)` and the scoped `PS3DK_PROF_SECTION(name)`
  open named windows. `ps3dk-prof windows` lists them; `report`, `frames`,
  `auto` and `export` take `--window <id|name>`. `ps3dk-prof export --frame N`
  or `--frames A..B` writes a frame range as a standalone capture.

- **AUTO tags and ranges.** `PS3DK_PROF_AUTO_TAG(u32)` labels later AUTO
  records; `PS3DK_PROF_AUTO_RANGE_BEGIN(name)` / `_END()` time a named range,
  and `_BEGIN_TIMED` with `PS3DK_PROF_AUTO_TIMED_RANGES_ONLY()` spends per-draw
  report pairs only inside the ranges that ask for them. `ps3dk-prof auto
  --by-tag` lists each frame's ranges per occurrence with depth, parent,
  exclusive time and a nearest-rank p95. A refused range is counted by
  reason, in the coverage rows, the status record, the reader and the viewer.
  `PS3DK_PROF_AUTO_OPTIONS_SET` sets the AUTO options before `cellGcmInit`.

- **Label-poll observation.** In a `PS3_PROF_AUTO` build, waits through
  `cellGcmIsLabelPassed` and `cellGcmIsLabelValuePassed` are recorded and count
  as polling evidence in the frame verdicts.

- **Unlimited per-draw timing (opt-in report ring).** `-DPS3_PROF_AUTO_RING=ON`
  (with `PS3_PROF_AUTO_RING_MB`, default 16, and `PS3_PROF_AUTO_RING_RECORDS`,
  default 16384) times every draw the app writes into its own command buffer,
  with no per-frame cap, by copying report blocks to main memory. Turn it on
  when busy frames leave draws untimed ("report capacity") or for per-draw and
  per-pass RSX cost; leave it off when memory is tight (about 20 MiB at the
  defaults) or frame verdicts are enough. Off allocates nothing.

- **Rolling capture (opt-in).** `PS3_PROF_AUTO_ROLLING=<MiB>` in a
  `PS3_PROF_AUTO` build writes a fixed-size `.profr` that keeps the most recent
  part of the run and drops the oldest. Commits happen when a payload slot is
  full. `ps3dk-prof rolling --json` and the viewer's Rolling (retained) page
  read it; every number covers the retained part only. Turn it on for long
  sessions or a fixed disk budget; leave it off when you need whole-run totals
  or a verdict for every frame. SPU recording with the automatic profiler is
  refused in rolling mode.

- **Live capture triggers.** The viewer's live view opens and closes capture
  windows in the running app (Begin, End, Capture N frames); each request is
  answered with the window id or a refusal. One window at a time: an app that
  keeps its own window open refuses triggers as busy.

- **RSX frame capture (opt-in).** With `-DPS3_PROF_AUTO=ON
  -DPS3_PROF_AUTO_RING=ON -DPS3_PROF_RSX_FRAME=ON`, the viewer's Capture RSX
  frame button (or `PS3DK_PROF_RSX_FRAME_CAPTURE` in the app) captures one frame:
  every draw's RSX time, kind and primitive, label, tag and pass; vertex and
  fragment programs with identities that stay stable across boots and their
  disassembly when the bytes are kept; render state, textures, vertex
  attributes, index stream and surfaces; vertex and fragment constants. Timing
  modes: Pipelined (default), Isolated (each draw's own cost, slower) and Both.
  Leave it off for shipped builds and memory measurements.

- **Saving from the viewer.** Every "Capture full frame" snapshot and every
  live window (Capture N frames, Begin/End, or open so far) saves as a
  standalone `.prof`; Save window and Save range also work during and after a
  live session. Saving never overwrites an existing file.

- **Viewer pages.** An Automatic page with per-frame verdicts, RSX busy time
  and exclusions; verdict and RSX busy lanes on the Timeline, with recorded
  flip-wait intervals and label-poll aggregates; a Passes page with RSX time
  per tag and per named range; an RSX lane on the Frames page; a window picker
  (default All frames) that scopes the Passes, Automatic, Frames and Timeline
  pages; an Overview WINDOWS list.

- **GCM command segments and the SPU command writer.**
  `<cell/gcm/gcm_segment.h>` builds command segments that the main buffer CALLs
  and JUMPs to, with the overflow refused; `<cell/gcm/gcm_spu_cmd.h>` lets SPU
  code write GCM commands into a segment.

- **Profiler counters.** `PS3DK_PROF_COUNTER(name, value)` records named
  counters, linked from `libps3dkprof_counters.a` or
  `libps3dkprof_ext_counters.a`; `ps3dk-prof counters --json` reads them.

- **Native cellGcm state calls.** Over 90 `cellGcmSet*` state calls are emitted
  natively under their cellGcm names in `<cell/gcm/gcm_state_native.h>`; the
  command words are unchanged.

- **Shader statistics.** `rsx-cg-compiler --stats` prints, per compile, a fragment
  program's instruction slots, inline constant blocks, uniform patch slots,
  registers and KIL count, or a vertex program's instruction count, on stderr.
  Output files are unchanged.

- **Heap capacity query.** `uint64_t __ps3tc_heap_capacity(void)`, declared in
  `<sys/heap_config.h>`, returns the malloc arena the runtime actually mapped,
  or 0 before it is ready, so an app can check that its `PS3TC_HEAP_SIZE`
  request was honoured.

- **Samples.** `samples/gcm/hello-ppu-cellgcm-state-tour` (a self-checking tour
  of the native state calls), `samples/gcm/hello-ppu-prof-auto-verdicts`
  (known-answer AUTO verdicts), `samples/profiling/rsx-frame` (a known draw
  matrix for the RSX frame capture, with a checker), the call-return sample's
  `-ring` variant, and the A2 label probe in `hello-ppu-gcm-label-reuse`.

- **Documentation.** `docs/profiler-guide.md` (setup, every option with when to
  turn it on and off, the PC app), `docs/profiler-api.md` (every app-side call
  with its PC-app equivalent), and tool guides under `docs/tools/`, including
  `docs/tools/rsx-cg-compiler.md`, with a build guide.

### Changed

- **libnet coordinates with the profiler's live auto-start.** Nothing
  changes unless a program links the opt-in auto-start: `netInitialize`,
  `netDeinitialize`, `sys_net_initialize_network_ex` and
  `sys_net_finalize_network` make the same system calls with the same results
  as before, in any mix. While the auto-started agent holds the network, the
  network stays its creator's. When the app brought it up, the profiler joins
  it, and the app's teardown first stops the agent (a viewer sees a
  disconnect) and then reaches the system unchanged. When the profiler
  brought it up, `netInitialize` joins it and the matching `netDeinitialize`
  leaves it up. A `sys_net_initialize_network_ex` with the app's own pool
  makes the profiler step aside: its network is finalized, the NET module
  stays loaded, one TTY line is printed, and the app's call goes through
  unchanged. `sys_net_finalize_network` is now a libnet function over the
  same system call.

- **Pinned Ubuntu release for builds.** CI and release builds run on the
  `ubuntu-26.04` runner label instead of the moving `ubuntu-latest`, so a move
  to a new Ubuntu release is a deliberate change rather than an automatic one.
  Packages inside that image can still be updated by the runner provider, and
  the build's package installs are not version-pinned. v0.27.0 was already
  built on that image: its Windows host tools are compiled by mingw-w64 GCC 15
  (GCC 13 in v0.26.153) and its info pages by makeinfo 7.2.

- **Shader archive packer renamed to `rsxcg2elf`.** The host tool that packs
  `.vpo`/`.fpo` files into an ELF shader archive is now `rsxcg2elf` (CMake
  target, binary, `--help` and `--version`). `cgnv2elf` is still installed
  beside it as a compatibility name for existing Makefiles: a symlink on
  Linux, a copy of the `.exe` on Windows. Options, exit statuses and output
  bytes are the same under both names, and the archive's ELF note is
  unchanged.

- **The profiler records heavy data only inside a capture window.** Frame
  marks and clock anchors still run for the whole run, so frame numbers stay
  run-wide, but an app with no trigger now records no zones, counters, waits,
  function paths, AUTO rows or draw timing. Add
  `PS3DK_PROF_CAPTURE_WHOLE_RUN()` after profiler init (early in `main` in a
  `PS3_PROF_AUTO` build) to keep whole-run recording. Captures with windows
  need this release's `ps3dk-prof`; older captures read as one implicit window.

- **RSX-bound frame verdicts.** Besides the FIFO-wait rule, a frame reads
  RSX-bound when RSX busy time is at least half the frame and either polling
  covers a quarter of it or a blocked flip wait overlaps RSX work. A blocked
  flip wait counts the owner's RSX work from any frame, so a submit-then-wait
  loop reads RSX-bound. Frames that meet no rule stay UNKNOWN and print the
  observed values.

- **AUTO range defaults and results.** The default range reserve is an eighth
  of the report pool (63 at the defaults). `PS3DK_PROF_AUTO_RANGE_BEGIN`,
  `_BEGIN_TIMED` and `_END` return 1 when the range is admitted or committed
  and 0 when refused (always 1 without `PS3_PROF_AUTO`); a refused begin keeps
  the nesting balanced.

- **Build order from a fresh checkout.** The README lists the release order,
  and `scripts/build-portlibs.sh` checks for the stub archives before the first
  recipe; `scripts/build-sdk.sh` installs the host tools before the SDK build.

### Fixed

- **PSGL draw and enable errors.** `glDrawArrays` and `glDrawElements`
  raise `GL_INVALID_ENUM` for an unknown mode or index type and
  `GL_INVALID_VALUE` for a negative count (or first); a zero count is a
  no-op. `glEnable` and `glDisable` raise `GL_INVALID_ENUM` for an unknown
  capability without changing state. `GL_UNSIGNED_BYTE` indices are still
  not drawn.

- **LP64 JPEG and PNG decoder stream and display-info records.** The JPEG and
  PNG decoder stream-parameter and display-info records keep their 32-bit
  pointer layout in LP64 programs, matching what the decoder modules read.

- **Scalar cube textures in PSGL.** Fragment `samplerCUBE` selections route
  independently of 2D bindings; draws reject active 2D/cube samplers sharing
  a unit, including array elements. The initial subset is level-zero,
  uncompressed linear ARGB8 with 128-byte pitch and six aligned face slabs.
  Mips, compressed/depth images, swizzled cubes, framebuffer attachments,
  copies and external cube storage are refused. Cube arrays remain unsupported;
  PS3 hardware acceptance is pending the dependent sample run.

- **Sampler array selections in PSGL.** `glUniform1iv` selects logical
  texture units for reflected fragment `sampler2D` array elements. Base-name
  and `[0]` locations agree, unused elements retain their own selections,
  and `glGetUniformiv` returns individual element values. Excess input is
  ignored at the array boundary; invalid effective units leave all selections
  unchanged. Scalar cube textures and mixed sampler types are covered above.

- **Fragment sampler arrays.** The shader compiler resolves constant indices
  of one-dimensional `sampler2D` arrays to per-element texture bindings and
  emits matching reflection records, including unused elements. Dynamic
  sampler indices and vertex sampler arrays remain unsupported.

- **Unsigned-short vertex attributes in PSGL.** Linked GL programs stage
  `UNSIGNED_SHORT` inputs of sizes 1-4 as floats, preserving unsigned values
  when unnormalized and dividing provided components by 65535 when normalized.
  Client arrays, VBOs and indexed draws retain the missing-component defaults
  and reject mapped or insufficient source storage before reading it.

- **Small unnormalized byte attributes in PSGL.** Linked GL programs accept
  `UNSIGNED_BYTE` inputs of sizes 1–3 from client arrays and VBOs, staging
  integer values as floats with the missing-component defaults. Indexed
  draws stage client and converted attributes from the EBO's vertex extent;
  mapped or insufficient input storage is rejected before drawing.

- **PSGL client-array scratch lifetime.** Wait for queued GPU reads before
  wrapping or growing client-array upload storage, and unmap replaced storage
  before freeing it. A completion timeout or unmap failure retains the old
  storage, reports `GL_OUT_OF_MEMORY`, and skips the draw.

- **Early-exit captures.** The capture header is written at init and a
  `quick_exit` drains once, so an app that exits before the first drain leaves
  a readable file; a capture with no events reads
  `INCOMPLETE: no events recorded (ended before the first drain)` and exits 1.

- **Sealed automatic captures.** `PS3DK_PROF_AUTO_SEAL()` on an exit path no
  longer produces a failure report at shutdown.

- **Live stream end.** The agent ends a stream with FIN and a bounded drain
  instead of a connection reset, and a viewer disconnect ends promptly under
  load.

- **Ranges in a window opened mid-frame.** The owner's first draw or range in
  such a window opens that frame's coverage row instead of being refused; the
  row closes OPEN and the frame reads UNKNOWN.

- **Unsealed captures.** A capture without a final status names the
  unrecorded tail and reports capture totals as unavailable (or as lower
  bounds from the last status); with no status at all the frame delimiter is
  taken from the frame rows.

- **Overflowing COUNT windows.** The reader refuses a COUNT window whose frame
  span overflows as malformed instead of panicking.

- **"Capture full frame" on AUTO builds.** The snapshot shows an `rsx.auto`
  lane instead of NODATA or UNMAPPABLE.

- **GCC 15 host builds of the profiler.** The identity marker and id byte
  fields are declared `nonstring`; the layout is unchanged.

### Known issues

- **Live auto-start with `PS3_PROF_AUTO` needs CMake 3.29.** Turning on
  `PS3_PROF_LIVE_AUTOSTART` together with `PS3_PROF_AUTO` needs CMake 3.29 or
  newer (two project-include files); older CMake stops at configure.

## [v0.27.0] — 2026-10-29

### Added

- **Bounded Eye microphone sample.** `samples/audio/hello-ppu-mic` now
  requests four-channel raw PCM16 at 48 kHz, with integer channel meters,
  deadlines and owned cleanup in both PPU ABIs. Generic USB input is an
  explicit mode, with no automatic fallback. RPCS3 Null microphone rows
  cover refusal/lifecycle only; actual Eye array capture and channel identity
  are hardware-only checks, pending a hardware session.

- **Camera-free Move input sample.** `samples/input/hello-ppu-gem-basic`
  reads buttons, trigger, accelerometer and gyro through `cell/gem.h`, with
  bounded rumble pulses, sphere colour controls and ordered GEM/SPURS cleanup
  in both PPU ABIs. RPCS3 checks cover API/input/lifecycle only. IMU values,
  rumble and sphere colour are verified on hardware only; hardware validation
  of this sample is pending.
- **SPRX registration, GUID query, and version declarations.** `<sys/prx.h>`
  declares `sys_prx_register_module`, `sys_prx_get_ppu_guid`, and
  `sys_prx_version`, along with `sys_prx_register_module_option_t`.
  `<sys/sys_types.h>` declares `sys_ppu_guid_info_t` (`struct sys_ppu_guid_info`).
  `liblv2_stub.yaml` exports `sys_prx_register_module` and `sys_prx_get_ppu_guid`
  as function imports and `sys_prx_version` as a variable import (with system
  ABI NIDs), covered by `tests/sdk/prx-register-guid-link-test.py` across both ABIs.
- **Module identity and entry points in C.** `<sys/moduleexport.h>` adds
  `SYS_MODULE_INFO(name, attribute, major, minor)`, `SYS_MODULE_START(fn)`
  and `SYS_MODULE_STOP(fn)`, with the `SYS_MODULE_ATTR_*` and
  `SYS_MODULE_STOP_LEVEL_*` constants. A module can now declare its name,
  version and attributes in its source: `prx-gen build` reads them, so
  `ps3_add_prx` no longer needs `NAME`/`VERSION`/`ATTRIBUTES` for such a
  module, and refuses one whose source and arguments disagree.
  `SYS_MODULE_EXIT` and `SYS_MODULE_STOP_LEVEL` are refused at compile time
  for now.
- **Expected record-layout table.** `tests/sdk/struct-layout-test.sh` compiles
  each SDK header alone and checks the size, alignment and every member offset
  of 1849 lv2- and library-facing records (ILP32, LP64 and SPU) against
  `tests/sdk/struct-layout-table.tsv`. Any difference, a header that does not
  compile or a record that cannot be measured fails the test. Records with a
  layout fix still open (NP, SAIL, LP64 codec stream and output parameters,
  and some libc records) are listed in `tests/sdk/struct-layout-known-open.txt`
  and are reported without failing.
- **Wording check for the tree and new commits.**
  `scripts/neutral-wording-scan.py` checks tracked text and the commit messages
  and added lines of a push or pull request; CI runs it, and
  `scripts/hooks/install-neutral-wording-hook.sh` installs the same check as a
  pre-push hook.
- **Linked TOC access checker.** `tools/toc-linked-check.py capture --out DIR
  -- <link command>` runs a PPU link with a map and input trace and pins every
  input by SHA-256; `check DIR/manifest.json` then proves that each TOC-relative
  access the input objects describe still reaches the same `.toc` entry or
  symbol in the linked ELF, taking the ground truth from the objects rather
  than the output's relocations. It reports verified, failed and refused
  counts and exits 0 only on PASS; code it cannot prove (unproven LR/CTR
  transfers, unsupported relocation types, multiple TOCs) is refused, never
  skipped. `tools/toc-midentry-audit.py` is the object-only companion: it scans
  objects and archives for relocations that land inside a `.toc` entry.

### Changed

- **Build outputs default to binary directory in CMake helpers.** `ps3_add_self`,
  `ps3_add_prx`, and `ps3_add_pkg` (`cmake/ps3-self.cmake`) now default their
  post-build outputs to `${CMAKE_CURRENT_BINARY_DIR}` rather than
  `${CMAKE_CURRENT_SOURCE_DIR}`. Out-of-tree builds no longer write `.elf`,
  `.self`, `.fake.self`, `.prx`, `.sprx`, `.fake.sprx`, or `.pkg` files into
  the source tree, keeping sample and project sources clean across builds and
  different ABIs. Callers that require the legacy source-directory layout can
    restore it by setting `set(PS3_SELF_OUTPUT_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")`
    or passing `OUTPUT_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"`. `scripts/sweep-samples.ps1`
  and `scripts/boot-sweep.ps1` discover and retain binary build artifacts, and
  sample documentation is updated to reflect binary directory artifact placement.
- **PS Eye capture and display sample.** `hello-ppu-camera` now requests
  640x480 YUV422 at 30fps, converts pixels with integer byte accesses, and
  displays up to 120 fresh frames with bounded waits and explicit cleanup.
  Host tests cover conversion and lifecycle failures; both PPU ABIs build.
  RPCS3 Fake at `54014a7d` delivers no pixels to this read path, so emulator
  camera runs establish only refusal and cleanup, with separate synthetic
  display controls. Capture verification requires PS3 + Eye hardware and
  remains unproven pending that session.
- **GCM host buffers come from LV2 pages.** The samples (other than the
  upstream PSL1GHT ports) and regression tests take the buffer they pass
  to `cellGcmInit()` / `rsxInit()` from `gcm_host_buffer_alloc()`
  (`samples/gcm/common/gcm_host_buffer.h`), which allocates 1 MiB LV2
  pages and refuses sizes that are not a multiple of 1 MiB, instead of
  `memalign()` from the malloc arena. Once GCM has mapped the buffer it
  is kept for the life of the process: the samples no longer free it at
  teardown, and neither does the FW framework's `destroy()`. The pages
  still count against the process's total memory; the change frees
  malloc arena space, not system memory.

### Fixed

- **LP64 heap corruption after small allocations.** The block allocator now
  reserves enough space for a free block's boundary tags and both links. This
  prevents the predecessor link from overlapping the next block's boundary tag,
  which could crash `rsxFree` during PSGL buffer data replacement. ILP32 retains
  its existing minimum block size. Rebuild and relink programs using the runtime.

- **PRX module version byte order.** `prx-gen` stores the module-info
  version as minor then major at offset `0x02`, as required by the system
  ABI, and `prx-gen check` reports it as major.minor. CLI versions and
  `SYS_MODULE_INFO` arguments retain their major/minor order.
- **PRX segment and event queue headers.** `sys_prx_segment_info_t` names its
  size fields `filesz` and `memsz`, as the system ABI spells them; the older
  `filesize` and `memsize` names still compile and refer to the same fields.
  `sys_event_queue_receive` is now declared by `<sys/event_queue.h>` as well as
  `<sys/event.h>`.

- **GIF, JPEG and PNG decoder callback, display and input parameter records.** The
  callback, display and input parameter records in `<cell/codec/gifdec.h>`,
  `<cell/codec/jpgdec.h>` and `<cell/codec/pngdec.h>` mark their data and
  function-pointer members with `ATTRIBUTE_PRXPTR`, so they keep their 32-bit
  pointer layout in LP64 programs, matching what the decoder modules read.
  `<cell/codec/pngdec.h>` gains the `<ppu-types.h>` include that supplies
  `ATTRIBUTE_PRXPTR`.
- **CellSpursTaskSaveConfig layout.** `CellSpursTaskSaveConfig` has the same
  12-byte layout in LP64 programs as in the default model; before, its two
  pointers widened to 8 bytes each.

- **LP64 stub library generation in ps3_prx_stub_library.** When ABI is not given,
  `ps3_prx_stub_library` now defaults to `lp64` if `--lp64` is present in
  `PS3_SPRXLINKER_FLAGS` (the LP64 toolchain file sets it), else `ilp32`; an
  explicit ABI still wins. LP64 programs linking a stub library made with
  `ps3_prx_stub_library` now get LP64 stubs.
- **Codec gifdec, jpgenc, and pngenc record layouts.** In `<cell/codec/gifdec.h>`,
  `CellGifDecThreadInParam` marks `cbCtrlMallocArg` and `cbCtrlFreeArg` with
  `ATTRIBUTE_PRXPTR`, preserving 28-byte size and 4-byte alignment across both
  ILP32 and LP64, and `CellGifDecSrc` marks `fileName` with `ATTRIBUTE_PRXPTR`,
  preserving 32-byte size. In `<cell/codec/jpgenc.h>`, `CellJpgEncOutputParam`
  and `CellJpgEncStreamInfo` mark `streamFileName` with `ATTRIBUTE_PRXPTR`,
  preserving 16-byte and 40-byte sizes with matching field offsets under LP64.
  In `<cell/codec/pngenc.h>`, `CellPngEncOutputParam` and `CellPngEncStreamInfo`
  mark `streamFileName` with `ATTRIBUTE_PRXPTR`, preserving 16-byte and 40-byte
  sizes and field offsets under LP64. Rebuild callers exchanging these records
  with codec services.

- **Network platform (NP) clans, commerce2, and matching2 record layouts.** In
  `<cell/np/clans.h>`, `SceNpClansUpdatableClanInfo`, `SceNpClansUpdatableMemberInfo`,
  and `SceNpClansMessageData` pass binary data buffers by 32-bit attributed pointer
  and 32-bit count (`void *binData1 ATTRIBUTE_PRXPTR` and `uint32_t binData1Size`),
  matching the system service interface rather than allocating multi-kilobyte
  embedded arrays in updatable structures. `SceNpClansClanBasicInfo` uses a 32-bit
  `numMembers` count across both data models. In `<cell/np/commerce2.h>`, string
  and buffer fields across `SceNpCommerce2CategoryInfo`,
  `SceNpCommerce2ContentRatingDescriptor`, `SceNpCommerce2ContentRatingInfo`,
  `SceNpCommerce2GameProductInfo`, and `SceNpCommerce2GameSkuInfo` use 32-bit
  attributed pointers (`const char * ATTRIBUTE_PRXPTR`), `SceNpCommerce2CommonData`
  restores the system's `ov` member and provides source-compatible member aliases
  (`bufHead`/`buf_head`, `bufSize`/`buf_size`, `dataSize`/`data_size`), and
  `SceNpCommerce2SessionInfo` removes spurious padding around currency separators.
  In `<cell/np2/matching2.h>` and `<cell/np/common.h>`, `SceNpMatching2UserInfo`
  and `SceNpUserInfo2` preserve fixed 32-bit service pointer representation across
  both ILP32 and LP64, with `joinedSessionInfo` carrying
  `SceNpMatching2JoinedSessionInfo * ATTRIBUTE_PRXPTR` rather than embedding an
  entire session structure. Rebuild code that exchanges these records with NP services.

- **SAIL player, recorder, and composer layouts.** Correct the layouts of
  multimedia records in `<cell/sail.h>`, `<cell/sail/muxer.h>`, and
  `<cell/sail/recorder.h>`. `CellSailPlayer` storage is 1024 bytes (128 uint64_t);
  `CellSailRecorder` is 8192 bytes aligned to 128 bytes; `CellSailComposer` is
  320 bytes (40 uint64_t). `CellSailVideoFormat` is 32 bytes (align 8) with
  16-bit dimensions and pitch at offset 8. Boundary records preserve fixed 32-bit
  attributed pointers (`ATTRIBUTE_PRXPTR`) and 32-bit counts across both ILP32
  and LP64 data models: `CellSailAuInfo` (40 bytes, align 8),
  `CellSailSourceBufferItem` (16 bytes, align 4), `CellSailComposerVideoAuInfo`
  (56 bytes, align 8, with 3-element PTS array at offset 8),
  `CellSailComposerAudioAuInfo` (32 bytes), `CellSailComposerUserAuInfo` (40 bytes),
  `CellSailComposerEsAudioParameter` (72 bytes), and `CellSailComposerEsVideoParameter`
  (80 bytes). `CellSailBsVideoParameter` (80 bytes) and `CellSailBsAudioParameter`
  (72 bytes) preserve 32-bit `thisSize` and control words with format at offset 48.
  Frame info records (`CellSailAudioFrameInfo`, `CellSailVideoFrameInfo`,
  `CellSailSoundFrameInfo`, `CellSailGraphicsFrameInfo`) and callback function
  tables (`CellSailSoundAdapterFuncs`, `CellSailGraphicsAdapterFuncs`,
  `CellSailRendererAudioFuncs`, `CellSailRendererVideoFuncs`) preserve 32-bit
  service representation in both data models. Source-compatible member aliases
  are provided for `CellSailAviStreamHeader` (`left` / `frame.left`) and
  `CellSailMp4DateTime` (`s` / `second`, `m` / `minute`, etc.). Rebuild callers
  exchanging these records with SAIL services for changed storage.

- **SPURS job-chain and workload-flag layouts.** `CellSpursJobChain` now
  keeps 272 bytes of storage with 128-byte typedef alignment; the padded
  `CellSpursJobChainForArray` is 384 bytes with padding at offset 272,
  rather than 512 bytes. Use that wrapper for arrays of job chains.
  `CellSpursWorkloadFlag` is 16 bytes, aligned to 16, and exposes the
  32-bit `flag` at offset 12. Rebuild callers that embed these records.
- **lv2 debugger record layouts.** The `<sys/dbg.h>` records now have the
  layout the lv2 debug services fill in. `sys_dbg_ppu_thread_context_t`
  keeps its 1088 bytes but has a 32-bit `cr`, the FPRs at offset 296 and a
  32-bit `fpscr` after them (they were swapped). The SPU thread contexts
  gain `srr0`, `spu_status` and `spu_cfg` and use 64-bit `mfc_cq_sr`
  entries (2872 and 2888 bytes). The mutex, condition, rwlock, event queue,
  semaphore, lwmutex, lwcond and event-flag information records start with
  the object's attributes and carry caller-supplied wait lists
  (`wait_id_list`, 32-bit addresses in both data models) with
  `*_threads_num` capacity and `*_all_threads_num` totals; their old fixed
  `wait_threads[16]` arrays and invented counters are gone. The register
  images (`sys_dbg_vr_t`, `sys_dbg_spu_gpr_t`, `sys_dbg_spu_fpscr_t`) are
  unions with byte, halfword, word and doubleword views. Rebuild callers.

- Correct voice-port record sizes without weakening their required alignment,
  debug-font field widths and order, and 64-bit media-search timestamps in both
  PPU data models. `CellSailStartCommand` now has its own fields rather than
  aliasing the distinct source-callback command. Rebuild code using these
  records; debug-font callers and `libdbgfont` must be rebuilt together.

## [v0.26.153] — 2026-10-28

### Added

- **PlayStation Move headers.** `<cell/gem.h>` and `<cell/gem/libgem.h>`
  declare the libgem interface: the 37 functions that `libgem_stub.a`
  already exported, the controller, inertial, image and camera state
  structures, the init and video-conversion attributes, and the `CELL_GEM_*`
  constants and error codes. The four setup helpers
  (`cellGemAttributeInit`, `cellGemGetVideoConvertSize`,
  `cellGemVideoConvertAttributeInit` and
  `cellGemVideoConvertAttributeInitRgba`) are inline. Structure layouts are
  the same in both data models, so LP64 code passes the library the layout
  it expects. PSL1GHT's `<io/move.h>` is unchanged and can be included
  alongside.

- **Camera and microphone error-code helpers.** `<cell/camera.h>` defines
  `CELL_CAMERA_MAKE_ERROR(status)` and `<cell/mic/error.h>` defines
  `CELL_MICIN_MAKE_ERROR(status)`, which build an error code in the shared
  mic/camera facility from its status word and reproduce the existing
  `CELL_CAMERA_ERROR_*` and `CELL_MICIN_ERROR_*` values.

- **GCM flip and frame-pacing sample.** `hello-ppu-gcm-frame-pacing`
  presents finite VSYNC, HSYNC and application-paced VSYNC phases, with
  a moving stripe at the current display size. It reports observed flip
  callbacks and interval statistics, separates missed application deadlines
  from display behaviour, and supports XMB exit with bounded flip waits.
  It preserves the initialized FIFO cursor and requires no shader assets.

- **Three-port audio mixing sample.** `hello-ppu-audio-multistream` feeds
  independent C, E and G tones into three stereo `cellAudio` ports, changes
  their gains across four finite phases and displays matching gain bars.
  It checks port progress and lifecycle errors, supports XMB quit, and
  distinguishes submitted PCM from audible-output validation. It does not
  use the currently nonfunctional `libmixer` placeholder.

- **Samples: `hello-psgl-multitexture` and `hello-psgl-cg-binary`.**
  `hello-psgl-multitexture` draws fixed-function texturing on texture units
  0-3, one texture function per quad (`MODULATE`, `DECAL`, `ADD`, `BLEND`
  with an env colour, `REPLACE`, and all four units at once), with the shader
  library that units 1-3 need. `hello-psgl-cg-binary` loads offline-compiled
  `.vpo`/`.fpo` programs through `cgCreateProgram` from memory and through
  `cgCreateProgramFromFile` from a file. Both check GL (and Cg) errors on
  every frame and end with `fail` and a nonzero status on any failure, and
  their temporary files are new private files that never replace an
  existing one. Both need this release's SDK: v0.26.0 lacks
  `rsx-cg-compiler --psgl-ffp-library`, texturing on units 1-3 and a
  working `cgCreateProgram`.
- **PSGL sample hardware boot gate** (`tests/hardware/psgl-sample-boot`).
  Builds every PSGL sample with the ps3dk-run hook linked in, without
  changing the samples, and boots them on a PS3 through the network loader:
  a control, each sample, then the control again, stopping at the first
  failure. The client, control and every SELF are pinned by sha256, and
  each launch's outcome record must match all of them.
- **Combined input sample.** `hello-ppu-input-combined` polls a pad,
  keyboard and mouse in one loop and reports hot-plug on port 0 of each
  as it happens. It ends after 600 frames, on XMB quit, or on START or
  SELECT, and exits with failure when any input or sysutil call fails
  other than for an absent or just-unplugged device.

- **cellFs asynchronous and streaming read sample.**
  `hello-ppu-cellfs-async-stream` creates a uniquely named scratch file
  exclusively, reads it through `cellFsAioRead` with a completion
  callback, issues an AIO cancel, then streams part of the same file
  through a `cellFsStRead` ring buffer, checking every block's contents.
  It removes only the file it created, and stops without reusing or
  releasing anything if an AIO request does not complete in time.

- **Memory container sample.** `hello-ppu-lv2-memcontainer` creates an
  LV2 memory container, allocates, uses and frees regions from it, checks
  its size before and after, destroys it, and checks that invalid
  container IDs are refused.

- **Fault witnesses for these three samples.**
  `tests/regression/sample-trio-witness` runs each sample's code with
  faked calls to check its failure handling: failed setup, reads and
  shutdown, scratch-file ownership, AIO requests that never complete, and
  allocations that succeed with a null address.

- **Cg programs from binary containers through `cgCreateProgram`.**
  `cgCreateProgram` with `CG_BINARY` or `CG_OBJECT` creates a program from
  a precompiled `.vpo`/`.fpo` or compact CGB container in memory; it used to
  return NULL for every input. The container is copied, so the caller's
  buffer may be freed afterwards, and `CG_PROFILE_UNKNOWN` takes the profile
  from the container. `cgCreateProgram` takes no length: the caller must pass
  a complete, readable container that matches its own header, because the
  size is read from that header and that many bytes are copied. A short or
  truncated buffer is not detected; the 16 MiB size limit only refuses an
  absurd declared size. Programs are never compiled at run time: `CG_SOURCE`
  is refused with `CG_INVALID_ENUMERANT_ERROR`, and `cgGetLastListing`
  names the offline compiler. Containers that do not parse report
  `CG_PROGRAM_LOAD_ERROR`, and a container of the other stage or an
  unsupported profile reports `CG_INVALID_PROFILE_ERROR`.
  `cgCreateProgramFromFile` also accepts `CG_OBJECT`, and refuses a file
  shorter than its container with `CG_PROGRAM_LOAD_ERROR`.
  Known defect, tracked separately: creating a program from a compact CGB
  fragment container succeeds, but rendering with it currently draws
  nothing; compact runtime support is not claimed.
- **Guide: debugging with RPCS3.** `docs/debugging-rpcs3.md` explains how
  to attach `powerpc64-ps3-elf-gdb` to RPCS3's built-in GDB server: use the
  unstripped ELF from the build tree, and boot with the PPU interpreter,
  because breakpoints do nothing under the LLVM recompiler. It lists what
  works and the current limits: no detach, `stepi` not advancing, and
  function symbols without debug info resolving wrongly.
  On one HEN console, the hardware probe (`tests/hardware/lv2dbg-probe`)
  found that the tested lv2dbg thread queries, register-context reads,
  exception-handler initialization and DABR address read returned
  `0x8001042c`. Handler registration and watchpoint mutation were skipped
  after those failures; an in-app debugger cannot rely on these services as
  tested there.

- **PSGL sampler selection queries.** `glGetUniformiv` returns the named
  program's logical texture unit for scalar fragment `sampler2D` uniforms
  routed through TEXUNIT0-7, even when another program or no program is
  current. Invalid queries leave output unchanged. Numeric uniforms,
  vertex samplers, other sampler types and resources outside that range
  currently return `INVALID_OPERATION` as an implementation limit;
  `glGetUniformfv` and general uniform-query conformance remain unsupported.

- **PSGL fixed-function shader libraries from rsx-cg-compiler.**
  `rsx-cg-compiler --psgl-ffp-library state.txt -o shaders.bin` builds the
  library `psglLoadShaderLibrary` loads, compiling every state mask in
  process with libPSGL's own fixed-function generator. The bytes are the
  same as `psgl-shader-builder` wrote. A failed mask writes no partial
  file. `hello-psgl-ffp-shaderlib` builds its library with the mode and no
  longer needs `psgl-shader-builder` or a host C compiler; its configure
  stops with an error naming the fix when the selected `rsx-cg-compiler`
  lacks the mode.

### Deprecated

- **`psgl-shader-builder`.** It is now a thin wrapper that runs
  `rsx-cg-compiler --psgl-ffp-library` with its old command line (the work
  directory argument is accepted and no longer used). It will be removed
  after one release.

### Fixed

- **Correct cellFs AIO and stream-ring record layouts.** `CellFsAio` and
  `CellFsRingBuffer` in `<cell/fs/cell_fs_file_api.h>` were 4-byte packed,
  so a `CellFsAio`'s `offset`, `buf`, `size` and `user_data` sat 4 to 8
  bytes early and the request structure's layout did not match the
  system's; on a PS3, both tested `cellFsAioRead` requests failed with
  `CELL_FS_EFAULT` and no data (`cellFsAioWrite` takes the same
  structure). Both now keep natural alignment: `CellFsAio` is 40 bytes
  with `offset` at 8, `buf` at 16, `size` at 24 and `user_data` at 32, and
  `CellFsRingBuffer` is 32 bytes. Under `-mlp64` the AIO buffer is a
  32-bit address, so the layout is the same in both data models. The
  directory and status records keep their 4-byte packing. Rebuild code
  that uses either structure.

- **ILP32 programs linked with `--gc-sections` could load a wrong global
  address.** The linker's TOC edit works on 8-byte entries, but an ILP32 TOC
  mixes 4-byte address words with 8-byte entries that need not be 8-byte
  aligned, and code reads such an entry's address from its low word. When a
  4-byte entry used only by removed code shared 8 bytes with the start of
  another entry, the linker dropped those bytes and moved the remaining
  reference onto a different entry, so a load returned an unrelated
  address (an engine drew with a texture descriptor taken from the wrong
  global and the RSX faulted). The linker now edits only a TOC made of
  aligned 8-byte entries and leaves any other TOC, such as a typical ILP32
  one or one with TLS entries, as the compiler wrote it. Relink affected
  programs; `-Wl,--no-toc-optimize` avoids the problem with earlier
  releases.

- **PSGL teardown waits for the GPU.** `psglExit`, `psglDestroyDevice` and
  `psglFreeCommandBuffer` now wait for all queued GPU work by writing a fresh
  token to the PSGL back-end label. Before, device teardown reused reference
  value 1, so a second wait (or an application that had already used value 1)
  could return while the GPU was still busy, and `psglFreeCommandBuffer` freed
  a buffer the GPU might still be executing, without unmapping it. Polling for
  the token is bounded (2 s); queueing it can still wait for FIFO space. If
  the GPU does not finish, teardown stops, keeps everything the GPU may use,
  and prints one line on stderr; a later call retries. A device whose last
  wait timed out, after its display buffers were released, stays in teardown:
  it is no longer current, so clear, draw and swap do not reach it,
  `psglMakeCurrent` refuses to bind it, and the next `psglDestroyDevice` or
  `psglExit` resumes it.
  `psglFreeCommandBuffer` keeps the buffer mapped and allocated, and records
  `GL_INVALID_OPERATION`, when the wait times out or unmapping fails. A
  successful `psglFreeCommandBuffer` now also unmaps the buffer, and a pointer
  not returned by `psglAllocateCommandBuffer` is refused with
  `GL_INVALID_VALUE` instead of being freed.
- **SPU draw samples check SPU teardown.** `hello-psgl-spudraw` and
  `hello-psgl-spudraw-triangle` now check the join cause and the results of
  destroying the SPU thread group and closing the SPU image, and fail if any
  is unexpected.
- **Relinking a GL program preserves direct Cg stage bindings.** A successful
  `glLinkProgram` no longer replaces a vertex or fragment stage installed by
  `cgGLBindProgram`, including a direct rebind of the same shader object.
  Relinking still refreshes an executable that remains fully GL-bound.
  Explicit `glUseProgram` restores the newly linked GL stages, uniforms and
  sampler routing. Deferred deletion and shared-shader uniform ownership
  remain separate limitations.

- **`gcmSetDefaultFifoSize` no longer moves the command-buffer write position.**
  Called after `cellGcmInit` (libPSGL calls it from `psglInit`), it moved the
  write position back to the start of the command buffer although commands
  were already there and the RSX had already read past them, so the next
  flush pointed the RSX at a position behind the one it had reached. It, and
  `gcmSetDefaultCommandBufferAndSegmentWordSize`, now only set where the
  ring ends and leave the write position and the queued commands alone. The
  size must fit in the command buffer passed to `cellGcmInit`: a larger
  size, one smaller than the current ring, or an invalid segment size is
  refused and changes nothing, including what `gcmGetDefaultCommandWordSize`
  and `gcmGetDefaultSegmentWordSize` report. On a PS3, libPSGL start-up was
  seen to stop in `psglCreateDeviceAuto` waiting for the RSX; the old
  behaviour is the suspected cause, which is not yet confirmed on hardware.

- **Cg parameter classes for samplers and other types.**
  `cgGetParameterClass` and `cgGetTypeClass` report
  `CG_PARAMETERCLASS_SAMPLER` for every sampler type and
  `CG_PARAMETERCLASS_VECTOR` for vector types such as `float4`, which both
  reported `CG_PARAMETERCLASS_UNKNOWN`, and `MATRIX`, `STRUCT`, `ARRAY` and
  `OBJECT` for the types of those classes, including half, fixed, int and
  bool matrices. `cgGetErrorString` and `cgGetLastErrorString` return the
  error's message instead of "no error". Parameters of a compact CGB
  container without its optional parameter information, which is what
  `rsx-cg-compiler --emit-cgb-container` writes, still report a
  four-component float type: such a container does not record Cg types.

- **PSGL draws whose programs cannot be installed.** When a program cannot be
  installed because its RSX copy cannot be allocated, the draw is now refused
  with `GL_OUT_OF_MEMORY` and draws nothing, and the next draw installs the
  programs again. Before, the draw went ahead with the programs of an earlier
  state, and later draws of the same fixed-function state kept using them.
  A fixed-function state whose built-in programs cannot be set up is refused
  with `GL_INVALID_OPERATION`.
- **PSGL scissor state and clipping.** Clears and draws use the same
  lower-left scissor box, clipped to the current framebuffer before RSX
  submission. Signed origins are preserved, and negative sizes report
  `GL_INVALID_VALUE` without changing state. Integer, float and boolean
  queries expose the box and enable state; disabling the test preserves
  the box for re-enabling. Empty intersections emit a zero-extent RSX
  rectangle, verified to suppress draws and clears in RPCS3; the
  corresponding hardware validation remains pending.
- **PSGL fragment sampler selection.** `glUniform1i` selects logical texture
  units for reflected scalar `sampler2D` inputs in precompiled GL programs.
  Selections belong to each linked program, default to zero after a successful
  link, and survive switching programs. Multiple samplers may select the same
  unit. Invalid setters report errors without changing the selection; direct
  Cg programs retain physical texture bindings. Sampler arrays, uniform-value
  queries and other sampler types remain implementation gaps.
  Programs using other sampler types retain their prior link acceptance and
  physical bindings, but sampler setters for them report `INVALID_OPERATION`.
  Uniform setters using a location from a non-current program now report
  `INVALID_OPERATION` instead of writing that other program.
  Linking now rejects ambiguous binaries with multiple reflected samplers
  assigned to the same physical `TEXUNIT` resource.
- **PSGL fixed-function texturing on units 0-3.** Fixed-function draws
  apply the enabled texture units in order with their texture environments
  (MODULATE, REPLACE, DECAL, BLEND, ADD), env colours, base formats,
  texcoord sets and texture matrices, per OpenGL 2.1 section 3.8.13 (tables
  3.21 and 3.22). Fixed-function draws read units 0-3 only. Unit 0
  now modulates by the primary colour by default, as GL specifies; it used
  to replace it. Apps that draw textured with a non-white colour therefore
  render differently. `rsx-cg-compiler --psgl-ffp-library` builds one program
  per enabled-unit set (state masks `0x10000`-`0xf0000`, bit 16+k for unit
  k; `0x1` remains the unit-0 set). A draw that needs units 1-3 without a
  loaded library reports `GL_INVALID_OPERATION` and draws nothing. Unit 0
  alone uses the program built into libPSGL. A mask `0x1` program from an
  older library lacks the texture-environment uniforms and is ignored in
  favour of the built-in one. An enabled unit without a texture behaves as
  disabled. Texturing with fog, COMBINE and texgen are not implemented.
- **PSGL texture environment state.** `glTexEnv{f,i,x}[v]` store
  `GL_TEXTURE_ENV_MODE` (MODULATE, REPLACE, DECAL, BLEND, ADD; MODULATE
  initially) and `GL_TEXTURE_ENV_COLOR` per texture unit, and
  `glGetTexEnv{fv,iv,xv}` return them. COMBINE and other unknown tokens or
  targets report `GL_INVALID_ENUM` without changing state. As
  texture-image-unit commands, `glTexEnv` and `glEnable(GL_TEXTURE_2D)` also
  store state on units 4-7 without an error (OpenGL 2.1 section 2.11.2),
  which fixed-function draws do not read. `glGetIntegerv` reports
  `GL_MAX_TEXTURE_COORDS` as 4. Textures
  remember their base format (ALPHA, LUMINANCE, LUMINANCE_ALPHA, RGB, RGBA)
  for the texture functions.
- **PSGL per-unit texture coordinates.** `glTexCoordPointer` and
  `GL_TEXTURE_COORD_ARRAY` apply to the `glClientActiveTexture` unit
  (0-3), and `glMultiTexCoord4{f,x}` set a unit's current texcoord, used
  while that unit has no array. Client units past 3 report
  `GL_INVALID_ENUM`; previously every unit shared one array, and both
  `glMultiTexCoord` forms did nothing.
- **PSGL texture matrices.** Fixed-function programs receive the texture
  matrix of each enabled unit 0-3. Matrix operations with `GL_TEXTURE`
  mode on units 4-7, which have no texture coordinate set, report
  `GL_INVALID_OPERATION` (OpenGL 2.1 section 2.11.2); before, they changed
  those units' own stored matrices, which fixed-function drawing never used.
- **Eight PSGL fragment texture units.** Programmable fragment binaries can
  sample distinct textures on units 0-7. Fragment and combined image-unit
  queries report 8; the vertex image-unit query reports 0. Active texture and
  2D binding queries expose the selected state, and invalid active-unit
  selectors report `INVALID_ENUM` without changing it. The legacy texture-unit
  limit stays 4. This change does not claim ES 2.0 conformance.
- **PSGL fragment uniforms under queued draws.** Changing a fragment-program
  uniform between draws no longer rewrites the ucode that earlier, still
  queued draws use, which made them render with the newest value. Each
  change now draws from a fresh ucode copy in a 256 KiB ring; a full ring
  waits for the GPU before reusing it. This covers direct Cg programs
  (`cgGLSetParameter*`) as well as PSGL's own fixed-function programs.
  Redrawing without a value change makes no copy. Each change costs one
  ucode-sized copy into RSX memory, from a permanent 256 KiB allocation.
- **PSGL glFlush and glFinish.** `glFlush` now submits queued commands to
  the GPU, and `glFinish` returns only after they have completed. Both
  previously did nothing.
- **PSGL disabled color arrays.** Disabling legacy or direct-Cg arrays
  retires stale hardware array descriptors before the next draw. Disabled
  color arrays use the current color instead of fetching the old array.
- **PSGL unsigned-byte attribute normalization.** GL vertex attribute
  pointers retain their normalization flag. Routed VBO and client arrays
  deliver four-component byte inputs as either 0..1 or 0..255 as requested,
  independently of their logical location. Unnormalized unsigned-byte
  inputs of size 1-3 now report `GL_INVALID_OPERATION` without changing
  state; they were previously accepted but incorrectly normalized. This
  is an implementation limit. Direct Cg attribute semantics are unchanged.
- **PSGL logical vertex attributes.** Precompiled GL programs route eight
  logical attribute locations to their binary's physical inputs. Attribute
  bindings take effect at link time; relinking the current program updates
  its routing, and inactive names return -1. Unbound attributes no longer
  receive name-based defaults such as `a_position`; they are assigned the
  lowest free locations in physical-input order. This is not an ES 2.0
  conformance claim: the current pointer path supports only float, unsigned
  byte and unsigned short inputs and strides up to 255 bytes, and the
  fixed-function attribute-zero alias still applies only to calls made
  without a vertex program bound.
- **PSGL pixel readback.** `glReadPixels` returns RGBA bytes from linear,
  non-multisampled XRGB default and color0 texture framebuffers, with pack
  alignment, lower-left row order and opaque alpha. Invalid sizes, unsupported
  formats and incomplete framebuffers report errors without changing output.
  Invalid format/type tokens report `GL_INVALID_ENUM`; recognized but
  unsupported combinations report `GL_INVALID_OPERATION`. Both checks apply
  even when the read has zero size.
  This synchronous path maps scratch memory rounded to 1 MiB per read; it is
  not a complete framebuffer or ES 2.0 conformance claim.
- **PSGL pixel-store errors.** `glPixelStorei` reports `GL_INVALID_ENUM` for
  names other than `GL_PACK_ALIGNMENT` and `GL_UNPACK_ALIGNMENT`, and
  `GL_INVALID_VALUE` for alignments other than 1, 2, 4 or 8. Rejected calls
  preserve the previous alignment. Invalid settings are no longer silently
  ignored.
- **PSGL GPU completion waits.** Repeated waits use advancing completion
  tokens instead of accepting a label left by an earlier wait. The first
  wait also avoids a completion value already stored in the label.
- **PPU -O3 vectorizer wrong code.** A loop vectorised with a factor below
  the vector width could realign a broadcast load with one permute mask while
  the load moved by one element per iteration, so later rows read the
  neighbouring memory (seen as zeroed rows in a 4x16 fill at -O3, both data
  models). GCC patch 0082 no longer uses that realignment there. A compile
  comparison of the SDK and portlib sources behind the inspected v0.26.0
  archives, plus the v0.26.0 libgcm_cmd sources, gives identical code with
  and without the patch.
- **PSGL texture uploads.** Byte luminance, alpha and luminance-alpha uploads
  expand into the existing ARGB8 storage with unpack alignment respected.
  Packed 32-bit RGBA uploads use four bytes per texel when advancing rows,
  fixing corruption after the first row. This covers upload storage, not a
  complete texture-format or ES 2.0 conformance claim.
- **PSGL precompiled shader contract.** Shader binaries load directly for
  linking, without a compile call. Compiler availability and binary/DXT format
  queries report the supported paths; audited shader/query errors retain the
  first error per context. Source-compilation operations are unavailable, as
  are shader and program log retrieval and shader compiler-status queries in
  this binary-only mode; failed queries leave outputs unchanged. Program link
  status and log-length queries remain available. The GLSL-object sample uses
  the binary-only sequence. This is not an ES 2.0 conformance claim.
- **PSGL samples at other display modes.** The rendering samples size their
  viewport from the render buffer instead of assuming 1280x720, so they fill
  the screen at 1080p and other modes; `hello-psgl-msaa` no longer fails on
  a non-720p display.
- **PSGL sample lifecycle and checks.** The 13 PSGL samples with a render
  loop poll a sysutil callback before each frame: *Quit* from the XMB ends
  the loop before the next draw, and a failed registration or poll makes the
  sample exit nonzero. `hello-psgl-spudraw-triangle` and
  `hello-psgl-spuhole` check device and context creation, and `hello-psglu`
  reports which string check failed.

### Changed

- **PSGL sample guide.** `samples/README.md` lists the PSGL samples, what
  each validates, and the four ways their shaders are built.

### Known issues

- **Intermittent loss of the network loader after an SPU draw sample.** In
  one hardware batch on 2026-10-26, the PS3 network loader did not come
  back after `hello-psgl-spudraw` and the console had to be power-cycled.
  The library then still had the teardown completion race fixed in this
  release. The loss did not reproduce in later hardware runs, with either
  library, and its cause has not been established.

## [v0.26.0] — 2026-10-25

### Added

- **Packaged PSGL shader-library builder.** `psgl-shader-builder` ships with
  the host tools, so the fixed-function shader-library sample no longer
  needs a separate host C compiler or internal SDK sources.

- **C++ threads on the PPU (GCC 16).**  libstdc++ and libgcc are built with
  the POSIX thread model over librt's pthreads.  What this enables:
  - `std::thread`, `std::mutex`, `std::condition_variable` and
    `std::future` work.
  - Function-local statics are initialised under a guard.
  - `std::shared_ptr` counts are atomic.
  - `std::chrono::steady_clock` is monotonic.
  - `std::this_thread::sleep_for` uses `nanosleep`, and
    `std::this_thread::yield` yields.
  - On threads that end through `std::thread`, pthreads or the SDK's
    Cell-style thread-exit routes, a thread's `thread_local` objects are
    destroyed before its at-thread-exit notifications and promise
    readiness.  Raw `sysThreadExit`, direct system calls and
    firmware-created threads are not covered.

  `std::shared_mutex` is built on a mutex and a condition variable.

- **Floating-point shader comparisons.** The shader-differential rig adds
  an RGBA32F render-target mode, raw captures and a host comparator, with
  controls for output lanes, discarded fragments and matrix bindings.
  A requested matrix set is required rather than silently skipped.
- **FIFO-wrap diagnostics.** Wait reports identify the phase, spin count
  and elapsed time. Each wrap reads the timebase frequency once into its
  own clock context; the wait loop makes no frequency-query syscall.

### Changed

- **The SPU compiler is GCC 16.1.0.**  GCC removed the SPU backend after
  9.x; it is forward-ported to 16.1.0 with the SPU patch series, so PPU and
  SPU use the same GCC release.
  - The SPU ABI is unchanged: plain `char` signed, 16-bit `wchar_t`,
    `intptr_t` is `int`.
  - As with 9.5, loops are not turned into `memcpy`/`memset` calls below
    `-O3`.  Late-combine follows GCC's enabled default with the address-mode
    correctness fix below.  An explicit `-f` option still wins.
  - `build-spu-toolchain.sh --gcc=9` still builds GCC 9.5.0.

- **The PPU compiler is GCC 16.1.0.**  GCC 12.4.0 is no longer built or
  shipped.
  - `build-ppu-toolchain.sh` builds 16.1.0 only.  Its `--gcc` option is
    gone: `--gcc=16` is accepted and changes nothing, any other value is
    refused.
  - A `$PS3DEV` that already holds a GCC 12.4 PPU compiler is refused.
    Install into a fresh prefix.
  - `bootstrap.sh` fetches `releases/gcc-16.1.0` in place of
    `releases/gcc-12.4.0`.  Re-run it in an existing checkout.
  - Rebuild every object and static library, C as well as C++, PPU and SPU:
    the ABI entry below lists what changed.
- **C: implicit function declarations are errors.**  A call to an undeclared
  function no longer compiles.  The same holds for implicit `int`, integer to
  pointer conversions without a cast, and incompatible pointer types.
  Include the header that declares the function.  `-fpermissive` turns these
  back into warnings while code is being fixed.
- **C builds as GNU C23 by default.**  `bool`, `true`, `false`, `nullptr`,
  `static_assert` and `thread_local` are keywords, and `int f()` declares a
  function that takes no arguments.  Code that defines its own `bool`, or
  calls a function declared with an empty parameter list with arguments,
  builds with `-std=gnu17`.
- **C++ defaults to GNU C++17 (GCC 16).**  With no `-std=` option and no
  `-ansi`, the PPU compiler builds C++ as `-std=gnu++17`, so `__cplusplus`
  is `201703L` as with GCC 12.4.  This holds for plain Makefiles, autotools
  and CMake alike.  C++20 and C++23 are one option away: any explicit
  `-std=`, or a CMake `CMAKE_CXX_STANDARD`, is used as given.  libstdc++ is
  built in the dialects it was built in before.
  - Under C++20 and later, `<math.h>` brings `std::lerp` into the global
    namespace, so a program's own global `lerp(float, float, float)`
    conflicts with it.  Rename it or move it into a namespace.
- **The runtime start file and librt are new builds.**  `lv2-crt0.o` and
  `librt.a` are built by GCC 16, so their contents and hashes change.  A
  project that checks the hashes of those files needs the new values.
- **The SDK headers are on the compiler's default include path (GCC 16).**
  The PPU driver adds `-isystem <SDK>/ppu/include` unless `-nostdinc` is
  given, so the SDK's own headers are available without extra flags.
  - **Which SDK:** the one `PS3DK` selects, or, with `PS3DK` unset, the SDK
    installed beside the compiler.
  - **What counts as an SDK:** a directory only counts if it has
    `sys/lv2_syscall.h`.
  - **No fallback:** a `PS3DK` that names a missing directory, or is set to
    the empty string, selects no directory and never falls back to another
    SDK.
  - **Turning it off:** `PS3DK_NO_DEFAULT_INCLUDE=1` turns the path off.

  A build that also passes the same directory with `-isystem` gets it once.
- **newlib declares the POSIX thread, time and scheduling functions (GCC
  16).**  `<pthread.h>`, `<time.h>` and `<sched.h>` declare these
  themselves:
  - `pthread_*`, including the read-write locks, the mutex types and
    `pthread_mutex_timedlock`;
  - `clock_gettime` with `CLOCK_MONOTONIC`;
  - `nanosleep`, `sched_yield` and `sched_get_priority_min`/`max`.

  C code that includes only the toolchain's headers finds them without the
  SDK include path.  This matters because GCC 14 and later reject a call to
  an undeclared function.  The POSIX feature macros stay unset, so
  `struct sigevent` and the pthread types keep their layout.  Strict ISO
  dialects get the pthread types too.  The SDK's wrapper headers add these
  declarations only for an older newlib.
- **The runtime starts up at constructor priorities 83 to 86.**  The heap
  (83), the system-call table (84), the C library's lock creation (85) and
  finalization (86) run in the implementation-reserved range.  That puts
  them ahead of GCC 16 libstdc++'s constructors (priorities 90 and 98) and
  of user constructors (101 and up).  They used to run at 103 to 106, after
  constructors at 101 and 102.
  - A constructor at priority 101 can allocate.
  - GCC 16's standard-stream initialization now runs after the runtime is
    ready.
  - Implementation constructors below 83 still run before the runtime is
    ready.
- **ABI: plain `char`, `wchar_t`, `wint_t` and `errno` values.**  Rebuild
  every object and static library, C as well as C++, PPU and SPU; objects
  built by earlier releases must not be linked with this one.
  - Plain `char` is signed in the default PPU data model (ILP32), and
    `__CHAR_SIGNED__` is defined there.  Under `-mlp64` it stays unsigned.
  - In both PPU data models, `wchar_t` has the 16-bit `unsigned short`
    representation (a distinct built-in type in C++), and `wint_t` is
    `int`.  Under `-mlp64`, `wchar_t` changes from 32 to 16 bits; `wint_t`
    changes from `unsigned int` to `int` and remains 32 bits.
  - The SPU compiler (`spu-elf`) also makes plain `char` signed (with
    `__CHAR_SIGNED__`), gives `wchar_t` the 16-bit `unsigned short`
    representation (a distinct built-in type in C++), and makes `wint_t`
    `int`.
  - On the PPU, the `E*` names that LV2 defines (`EAGAIN`, `EINVAL`,
    `ENOMEM`, `ENOENT`, `EBUSY`, `ETIMEDOUT` and the rest) take the LV2
    status codes (`0x8001xxxx`, negative as an `int`), so `errno`, the
    `pthread_*` error returns and LV2 system-call returns all compare equal
    to the same name.  Names LV2 does not define keep newlib's values.
    Compare against the names rather than numbers, and do not treat a
    negative `errno` as invalid.  `pthread_mutex_trylock` on a held mutex
    still returns `EBUSY`.

- **PPU exception lookup.** libgcc uses the frame-registry fast path after
  an object's lazy sort, avoiding the registry mutex on subsequent lookups.
  A static startup reserve covers registration before the heap is ready;
  the CRT publishes heap readiness before libgcc can allocate registry
  nodes. Registry storage remains available through process finalization.
  Custom CRTs must implement the heap-ready contract described in
  `docs/design/eh-fde-fast-path.md`.
- **Fragment shader expression sharing.** Expressions with literal
  operands and divides by the same vector share work. A power-of-two
  literal divided by a runtime scalar lowers to a scaled reciprocal.
  Sharing preserves short-circuit guards and accumulation order.
- **Cg front-end source layout.** The imported Vita Cg front end is named
  explicitly and lives under `src/cg_frontend` instead of `src/donor`.

### Fixed

- **POSIX thread initialization and cleanup.** `pthread_once` tracks each
  control independently and permits retry when an initializer throws.
  Idle mutexes and their condition variables can be destroyed in either order.

- **Sample correctness.** Fixed shared-memory polling in the audio and SPU
  samples, the MARS task load address, vertex-loop shader container handling,
  and render-target completion labels. GIF, video-postprocessing, memory-map,
  and malformed-PAMF samples now check their demonstrated API results.
  The formatting sample's intentional null-reference probe is opt-in, and
  the OSK example now starts with "Player One".

- **PPU entropy and C++ random_device.**  `getentropy` uses the platform
  random-number service instead of returning `ENOSYS`.  GCC 16 selects that
  backend consistently during both bootstrap and populated-stage builds.
  Provider errors remain errors; `arc4random` aborts if it cannot seed itself.

- **Vertex TEXCOORD8 and TEXCOORD9 outputs.** rsx-cg-compiler now encodes
  their output destinations correctly. The differential rig refuses a
  fragment comparison when its vertex program does not write a required
  input, instead of comparing undefined values.
- **Frame-table deregistration.** The PPU unwinder removes sorted table
  registrations correctly and no longer treats a table whose first pointer
  has a zero high word as an empty registration under LP64.
- **PPU ILP32 code generation.** Extended dead-code elimination clears
  stale pointer facts after removing extensions, keeping the pass enabled
  without losing required address zero-extension. Cell PPE costs discourage
  spilling values through the link/count registers.
- **SPU C++ headers.** The GCC16 `<vmx2spu.h>` port accepts its narrowing
  constants and compound-literal forms in C++.
- **FIFO-wrap test coverage.** Each extent uses a distinct executable and
  must report the requested buffer size; stale or duplicate size records
  are rejected. Tests check each phase's elapsed-time origin and repeated
  wraps.
- **GCM link-surface check.** The expected surface is 138 declarations
  (19 base commands and 119 Unsafe forms), checked against both ABI archives.
- **Shader evaluator refusals.** Floor/fraction operations on non-finite
  values are refused instead of crashing. Supplied TEXCOORD8/9 and POSITION
  inputs are available to the evaluator.

- **SPU spilled-value narrowing.** Mode-dependent address handling prevents
  late-combine and reload from reading the wrong bytes when narrowing a
  spilled value. Narrowing stays in a register after loading the original
  value. Late-combine no longer needs to be disabled by default, and legal
  sub-quadword reload displacements remain available.

### Known issues

- **Exception support is process-scoped.** PRX/module exception support
  and module unload are not covered. Registry-node allocation failure is
  fatal; its hardware outcome remains unvalidated.
- **Validation scope.** The repaired GCC16 candidate built and ran visible
  RPCS3 startup/render smokes for TestApp, PS3TestApp and Mossbrook, including
  the entropy, ext_dce and SPU late-combine repairs. HexBreakers remains
  unvalidated: missing project PS3 shader sources blocked compilation.
  Those app runs used RPCS3's PPU and SPU LLVM decoders and the apps'
  existing shader toolchain;
  they do not validate rsx-cg-compiler or every SPU execution path. Forced
  stops did not exercise clean exit or interrupt-thread teardown. Full
  gameplay, hardware app acceptance and entropy quality are not established.
  The SDK's shader suite and differential checks are separate evidence;
  full Cg language coverage is not claimed.
- **RPCS3 peer-SPU local-store DMA.** A minimal peer-local-store PUT16 probe
  faults on the tested RPCS3 build but passes on hardware. Hardware also
  passes the probe's PUT4 mode, which that emulator run never reached.
  The SPU-chain sample exhibits the same fault class in RPCS3; its own
  hardware correctness remains unverified.
- **Sample coverage.** Some samples need media fixtures, peripherals,
  online services or packaged-application metadata. Interactive and
  prerequisite-blocked cases remain outside full functional acceptance.

## [v0.25.0] — 2026-10-18

### Added

- **`sceNpDrmOpen`.**  New `<np/drm_inline.h>` provides `sceNpDrmOpen`,
  which checks that NP DRM content is available to the licensee key and
  opens it as DRM content with `cellFsOpen`.
- **`<sys/tty.h>` and `<sys/interrupt.h>`.**  The SDK now ships its own
  headers for the TTY channels (`sys_tty_read`, `sys_tty_write`) and for
  interrupt tags and threads, under the Cell names, with PSL1GHT's
  `sysTty*` / `sysInterrupt*` spellings kept as forwarders.
  `sys_interrupt_thread_disestablish` and `sysInterruptThreadDisestablish`
  link from `liblv2_stub`.  Pointer arguments reach the kernel
  zero-extended under ILP32.
- **PRX record types.**  `<sys/prx.h>` adds the 32-bit export and import
  records a PRX carries (`sys_prx_link32_t`, `sys_prx_libent32_t`,
  `sys_prx_libstub32_t`), the library-address types,
  `sys_prx_module_info_v2_t`, `SYS_PRX_LIB_OPD_IMPORT`, the
  `SYS_PRX_R_PPC*` / `SYS_PRX_R_PPC64*` relocation types and
  `SYS_PRX_VARLINK_TERMINATE32`.  `<sys/event.h>` adds `SYS_SPU_QUEUE`
  beside `SYS_PPU_QUEUE`.
- **Why an `rsx*` heap call failed.**  New `<rsx/ps3tc_mm_lasterror.h>`:
  `ps3tc_rsx_mm_last_error()` reports the outcome of the most recent
  `rsxHeapInit`, `rsxMalloc`, `rsxMemalign` or `rsxFree` from any thread
  (`PS3TC_RSX_MM_LASTERROR_OK`, `_GCM_CONFIG`, `_UNINIT`, `_ALLOCATION`,
  `_FREE`), and `ps3tc_rsx_mm_last_error_string()` names it.  The
  PSL1GHT calls are unchanged.  Build with `-DPS3TC_RSX_MM_DEBUG` for a
  one-line stderr report at the failure site.
- **`cellGcmResetDefaultCommandBuffer()`**, the no-argument form that
  resets the current context's default command buffer, beside the context
  form.
- **Shader compiler accepts more Cg.**  rsx-cg-compiler now compiles:
  - `typedef struct Tag { ... } Name;`, `typedef struct Tag Name;` with a
    forward (or never defined) tag, `typedef struct S { ... } S;`, and
    `typedef <type> Name[N];`;
  - commas in a `for` loop's init and increment
    (`for (i = 0, j = 2; i < 4; i++, j--)`), when the extra parts are
    independent writes to other names;
  - a type word used as a function name or a struct member name
    (`float half(float x)`, `struct S { float3 half; }`), and a local
    variable named like a user type, which shadows it to the end of its
    scope;
  - a helper that returns a struct with an array member by value and fills
    it through another helper's `out` parameters.  A helper that can
    return different struct values on different paths is still refused.

  A typedef named like a global variable or a function, and a struct named
  like a function, now refuse as a duplicate name ("the name ... is already
  defined"), in either order; a local of that name still shadows it.
- **SDK guides** for the message-digest libraries, the NP headers and the
  sysutil query headers (`docs/sdk/libhash.md`, `np-headers.md`,
  `sysutil-queries.md`).

### Fixed

- **Program arguments and the environment work in the default data model.**
  Since v0.11.0, under ILP32 (the default), `main` interpreted LV2's 64-bit
  argument vector as 32-bit pointers, so `argv[0]` was NULL for an address
  below 4 GiB and later entries were misindexed, and `environ` stayed empty.  The start-up code now narrows
  LV2's argument and environment vectors in place before `main`, and
  publishes a valid environment as `environ` before constructors run, so
  `getenv` works in constructors too.  LP64 programs keep their vectors as
  they were and get `environ` the same way.  Relink against the new
  `lv2-crt0.o` (C and C++, both data models).
- **SPURS job-queue and task calls keep the caller's DMA tag mask.**  The
  SPU job-queue and task functions changed the MFC tag mask of the job or
  task that called them, so its next `mfc_read_tag_status_all()` waited
  on the library's tag and could read local store before its own DMA had
  landed.  On a PS3 this gave wrong results, for example a wrong
  `cellSpursJobQueueGetSuspendedJobSize`; RPCS3 completes DMA at once and
  never showed it.  Every internal wait now restores the caller's mask.
- **librsx command fixes** (in librsx and in libgcm_cmd's legacy copy, and in
  each call's `Unsafe` form):
  - `rsxSetVertexProgramConstants` (and `cellGcmSetVertexProgramConstants`,
    which forwards to it) sent wrong constants for 32 floats or more and
    for any count not a multiple of 32: the second half of each packet
    repeated the first half's source, and the remainder was converted to
    integers instead of copied.  It also advanced the command pointer twice,
    leaving stale words in the command stream after every call.
  - `rsxSetupContextData` placed the context end four times too far.
  - `rsxSetTimeStamp` wrote the report index to the wrong word.
    (`cellGcmSetTimeStamp` was correct.)
  - `rsxLoadFragmentProgramLocation` stops after the 8 texture-coordinate
    units the method exists for.
  - `rsxResetCommandBuffer` (and `cellGcmResetDefaultCommandBufferUnsafe`)
    now rewinds the context to the start of the default buffer, so
    commands written after a reset run.
  - PSL1GHT's `vdecH264Info` has the decoder's layout (16-bit
    `pic_order_count`, the closed-caption fields and the reserved block).
- **Links are byte-reproducible.**  Under ILP32, a `.toc` with an odd
  number of entries made `ld`'s TOC edit read 4 bytes past its copy of the
  section and write them into `.got`, so the same objects could link to
  different files.  The pad word is now zero (binutils patch 0007); section
  sizes and every other byte are unchanged.
- **`rsxHeapInit` returns `s32`**, as `<rsx/mm.h>` declares (the library
  defined it as `s64`).  It returns 1 on success and 0 on failure.
- **`<cell/libnetctl.h>` takes `struct in_addr` from `<netinet/in.h>`**, so
  including `<cell/libnetctl.h>` before `<netinet/in.h>` no longer redefines
  the struct.
- **`<vmx2spu.h>` compiles in C++.**  `vec_sum2s` passed an unparenthesised
  compound literal to the `spu_and` macro, so no C++ source could include
  the header (SPU GCC patch 0005).
- **Shader compiler:**
  - A struct input member read through a helper keeps its input record
    referenced.  It compiled to the right code but wrote the record as
    unused, so anything binding inputs by record saw the input as unused.
  - A vertex program with a varying matrix input (`float4x4 m : ATTR0`,
    also inside a struct or an array) is refused (`vp-varying-matrix-input`)
    instead of reading the wrong attributes.  A uniform matrix, and an
    unread matrix beside only explicitly bound inputs, compile as before.
- **Samples can always be left.**  `spurs-status`,
  `hello-ppu-dbgfont-console` and the PSL1GHT `blitting` and `threadtest`
  ports exit on START (Options on a DualShock 4 or DualSense pad, which has
  no working PS button on a PS3).  `spurs-status` no longer freezes the
  console when it exits after a failed row (it leaves through
  `sys_process_exit`), starts its rows when X is pressed (or after 30 s),
  and keeps its live panel below the last row.
- **Samples build without implicit declarations or pointer-type mismatches**
  (GCC 14 rejects them): the network `debugtest` and `httptest`, the input
  `gemsample` and `gemtest`, the SPU samples' thread attribute names, and
  `spudraw`, which now uses `sys_spu_image_t` with `sys_spu_image_import` /
  `sys_spu_image_close` throughout.

- **newlib's per-thread `_reent` setup includes `<string.h>`.**  The
  `_REENT_INIT_PTR` macro calls `memset`; GCC 14 and later reject the
  implicit declaration, which GCC 12 did not report because the call comes
  from a system-header macro.
- **`gcmGetControlRegister` is declared with a prototype** (`(void)`), in the
  SDK and in PSL1GHT's `<rsx/gcm_sys.h>`, and PSL1GHT's librsx, the SDK's
  librsx and legacy libgcm_cmd buffer helpers and the tiny3d portlib no
  longer pass it an argument.  C23 (the default from GCC 15) reads the old empty
  list as `(void)` and rejected those calls.
- **The SDK's own build reaches libc through its wrapper headers.**  The
  `<string.h>`, `<stdio.h>`, `<stdlib.h>`, `<math.h>`, `<time.h>`,
  `<pthread.h>`, `<sys/types.h>`, `<sys/stat.h>` and `<sys/cdefs.h>` wrappers
  now forward to libc on every inclusion, so a second copy on the include path
  (source and installed, as the SDK build has) chains on instead of hiding
  libc.  libPSGL no longer compiles with implicit declarations of `strncmp`,
  `memcpy`, `printf` and the float math functions, which GCC 14 rejects, and
  `-D__PS3DK_SDK_SELFBUILD__` is no longer needed or used.
- **`closesocket` is declared** in `<sys/socket.h>`, beside `socketclose`;
  librt already defined it.
- **The stack protector works in the default data model.**
  `-fstack-protector`, `-fstack-protector-strong` and `-fstack-protector-all`
  stopped every protected ILP32 function with "unrecognizable insn"; the
  guard and canary are now handled at pointer width.  LP64 code is
  unchanged.
- **`-mlp64` with `-m32` is refused.**  The PPU compiler accepted the
  combination and produced 8-byte pointers and longs without the 64-bit
  mode (some loops failed to compile).  It now stops with
  "'-mlp64' requires the 64-bit mode"; a later `-m64` still selects LP64.

### Changed

- **`<sys/file.h>` is the SDK's own.**  It keeps every `sysLv2Fs*` wrapper
  PSL1GHT's header declares and adds `sysLv2FsChown`, `sysLv2FsMount` and
  `sysLv2FsUnmount`, which were in `<sys/lv2_fs_ext.h>`.
  `<sys/lv2_fs_ext.h>` now only includes `<sys/file.h>`, so code that
  includes it still compiles.  Pointer arguments are converted through
  `uintptr_t`; the values passed are unchanged.
- **The SFO editor (`sfo-gui`) is redesigned.**  Overview, Titles,
  Capabilities, All entries and Add a key pages replace the single grid,
  with a welcome screen (Open, New), drag and drop and Ctrl+N/O/S/Shift+S.
  A field commits on Enter or when it loses focus, and Esc reverts it.
  Typed values survive page changes, and Save and Save As apply them first
  and refuse to save while a field holds a refused value.  Opening or
  creating a document asks before discarding unsaved changes, and so does
  closing the window.  The `sfo` command line and its headless paths are
  unchanged.  The look comes from the new `tools/ps3dk-ui` theme crate
  (dark and light, following the system theme), which later desktop tools
  share (`docs/design/gui-theme.md`).
- **Patch series apply exactly.**  Nine patches (five PPU GCC, two newlib,
  one GDB, one PSL1GHT) applied only with GNU patch's default fuzz; their
  context is refreshed (the patched sources are unchanged) and every patch
  application (the toolchain and PSL1GHT build scripts, the libzip portlib
  recipe and the newlib-remove test) now uses `--fuzz=0`, so drift fails.
- **PPU GCC: patches 0012 and 0015 retired.**  Their `Pptr` iterator in
  `rs6000.md` selects the same modes as upstream's `P` under the DImode
  pointer model (0059); about 900 lines of pattern rewrites are gone.
  Generated code is unchanged in the tested ILP32 and LP64 cases.
- **PPU GCC: patches 0013, 0016-0019, 0028 and 0057 retired.**  With the
  DImode pointer model (0059) and `-mlp64` tied to the 64-bit mode (0066),
  Pmode is DImode exactly when the 64-bit mode is on, so their
  pointer-mode tests select the same code as upstream's 64-bit tests, and
  0057's 32-bit-Pmode TLS sequences can no longer be reached.  Generated
  code is unchanged in the tested ILP32 and LP64 cases.
- **PPU GCC: patches 0032 and 0055 retired.**  Both acted only while the
  pointer mode was narrower than a register; the DImode pointer model
  (0059) ended that, and generated code is unchanged in the tested ILP32
  and LP64 cases.
- **PPU GCC: patch 0033 retired.**  The DImode pointer model (0059)
  already canonicalises a pointer taken from a by-value aggregate packed in
  one register.  Generated code is unchanged in the tested ILP32 and LP64
  cases.
- **PPU GCC: patches 0031 and 0037 retired.**  The DImode pointer model
  (0059) already saves callee-saved registers, the link-register slot and
  the EH data registers at full width.  Generated code is unchanged in the
  tested ILP32 and LP64 cases; runtime-object comparisons exclude debug data
  and account for embedded source-path differences.
- **PPU GCC: patch 0050 retired.**  The DImode pointer model (0059) already
  gives the counted-loop counter the full register width, so the separate
  doloop fix is gone.  Generated code is unchanged in ILP32 and LP64.

### Known issues

- rsx-cg-compiler still refuses an anonymous struct typedef with an array
  extent (`typedef struct { ... } Name[N];`).

## [v0.24.0] — 2026-10-13

### Added

- **Shader compiler accepts more Cg.**  rsx-cg-compiler now compiles
  fragment `for` loops with a run-time bound (as hardware loops), vertex
  loops with a run-time trip count, a loop body ending in `if (c) break;`,
  `inout` array parameters and swizzle writes into array elements,
  two-dimensional local arrays, uniform arrays of structs read by a constant
  index, matrix element selectors, built-in type names used as variable
  names, a `FOGFRAC` fragment input, and vertex programs that write the
  back-face colours `BCOL0` / `BCOL1`.  A sampler member of a uniform struct
  keeps its `TEXUNIT` binding.  It is the recommended shader compiler;
  `cgcomp` stays for existing Makefiles.
- **`-O4`.**  Accepted and reserved for optimisations beyond the reference
  levels; no optimisation is gated on it yet.
- **Message digests.**  New `<cell/hash/libmd5.h>`, `libsha1.h`,
  `libsha224.h`, `libsha256.h`, `libsha384.h` and `libsha512.h` with the
  libraries `libmd5.a`, `libsha1.a`, `libsha224.a`, `libsha256.a`,
  `libsha384.a` and `libsha512.a` (ILP32 and LP64).  Each has a one-call
  `cell<Algo>Digest` and `BlockInit` / `BlockUpdate` / `BlockResult` for
  data that arrives in pieces.  The new sample `hello-ppu-hash` checks the
  standard test vectors for all six and reports PPU throughput.
- **Random numbers, memory pools and spinlocks.**  New `<sys/random_number.h>`
  (`sys_get_random_number`), `<sys/mempool.h>` (`sys_mempool_create`,
  `allocate_block`, `try_allocate_block`, `free_block`, `get_count`,
  `destroy`) and `<sys/spinlock.h>` (`sys_spinlock_initialize`, `lock`,
  `trylock`, `unlock`).  The new sample `hello-ppu-lv2-mempool` fills a
  buffer with random bytes, exhausts and refills a block pool, and counts
  to 200000 from two threads under a spinlock.
- **Sysutil headers for photo, video, print, recording and more.**  The
  stub libraries for photo decode / export / import, video export and
  upload, printing, in-game recording, Remote Play, game exec, license
  area, Cross-Controller and Bluetooth device lists now have headers
  (`<sysutil/sysutil_photo_export.h>`, `<cell/sysutil_rec.h>` and so on),
  usable from LP64 programs too.  The new sample `hello-ppu-sysutil-queries`
  reads the license area, Remote Play status, boot game information and the
  paired Bluetooth devices.
- **NP common, ticket and TUS names.**  `<np/common.h>`, `<np/ticket.h>`
  and `<np/tustorage.h>` now exist; `<cell/np/common.h>` adds the NP
  language codes, the ticket subject accessors
  (`SCE_NP_SUBJECT_STATUS_GET_AGE` and the rest), the TSS size and the
  `PSHANDLE` names, and `<cell/np/tus.h>` adds the `sceNpTss*` context
  names over the TUS context calls.
- **NP error codes.**  `<np/error.h>` (and `<cell/np/error.h>`) define every
  NP error code - matching, clans, trophy, commerce, DRM, authentication,
  community, core, basic, signaling, SNS and the rest, 931 in all.  It can
  be included before or after the other NP headers.
- **Per-type include paths.**  `<cell/sync/error.h>`, `lfqueue.h`,
  `mutex.h`, `queue.h`, `rwm.h`, `<cell/rtc/error.h>`, `rtcsvc.h`,
  `<cell/ssl/error.h>`, `<cell/keyboard/libkb.h>` and
  `<cell/mouse/libmouse.h>` now exist, so code that includes those paths
  compiles unchanged.  Added `CELL_ERROR_MAKE_SYNC_ERROR`,
  `CELL_RTC_MAKE_ERROR`, `CELL_SSL_MAKE_ERROR` and
  `CELL_SSL_ERROR_READ_FAILED`.
- **`sysutil/` include-path forwarders.** Thirteen new headers bridge the
  `sysutil/` include path to the existing `cell/` surface:
  `sysutil/sysutil_ap.h`, `sysutil/sysutil_avc2.h`,
  `sysutil/sysutil_avc2_video.h`, `sysutil/sysutil_bgmplayback.h`,
  `sysutil/sysutil_gameupdate.h`, `sysutil/sysutil_music.h`,
  `sysutil/sysutil_music2.h`, `sysutil/sysutil_music_decode.h`,
  `sysutil/sysutil_music_export.h`, `sysutil/sysutil_oskdialog_ext.h`,
  `sysutil/sysutil_search_types.h`, `sysutil/sysutil_storagedata.h` and
  `sysutil/sysutil_sysconf.h`.
- **`np/` include-path forwarders.** Eleven new headers bridge the `np/`
  include path to the exact `cell/` header that carries the surface: `np/basic.h`,
  `np/custom_menu.h`, `np/friendlist.h`, `np/lookup.h`, `np/manager.h`,
  `np/profile.h`, `np/ranking.h` (to `cell/np/score.h`), `np/signaling.h`,
  `np/sns.h`, `np/util.h` (also `cell/np/init.h`) and `np/auth_oauth.h` (to
  `cell/np2/init.h`).
- **LV2 kernel timers.**  `<sys/timer.h>` now has `sys_timer_create`,
  `sys_timer_destroy`, `sys_timer_get_information`, `_sys_timer_start`,
  `sys_timer_stop`, `sys_timer_connect_event_queue` and
  `sys_timer_disconnect_event_queue`, with the `sys_timer_start_oneshot`,
  `sys_timer_start_periodic` and `sys_timer_start_periodic_absolute`
  helpers.  Each expiry posts one event to the connected queue carrying
  its name, both data words and the expiry time.  The new sample
  `hello-ppu-lv2-timer` runs an event loop from a periodic timer and fires
  a one-shot.
- **LV2 virtual memory.**  New `<sys/vm.h>`: `sys_vm_memory_map` reserves an
  address range backed by a smaller amount of physical memory that the
  kernel pages on demand, with `sys_vm_unmap`, `append_memory`,
  `return_memory`, `lock`, `unlock`, `touch`, `flush`, `invalidate`,
  `store`, `sync`, `test` and `get_statistics`.  The new sample
  `hello-ppu-lv2-vm` writes 4 MB through 1 MB of physical memory and maps
  one memory object at two addresses.
- **Mmapper memory objects.**  `<sys/memory.h>` declares
  `sys_mmapper_allocate_memory`, `sys_mmapper_allocate_memory_from_container`,
  `sys_mmapper_map_memory`, `sys_mmapper_unmap_memory` and
  `sys_mmapper_free_memory`, and adds `sys_memory_get_page_attribute`,
  `sys_memory_container_get_size` and the `SYS_MEMORY_PROT_*`,
  `SYS_MEMORY_GRANULARITY_*` and remaining `SYS_MEMORY_ACCESS_RIGHT_*` values.
- **PPU thread calls.**  `sys_ppu_thread_rename`, `sys_ppu_thread_once`,
  `sys_ppu_thread_get_join_state`, `sys_ppu_thread_recover_page_fault` and
  `sys_ppu_thread_get_page_fault_context`; `sys_ppu_thread_icontext_t` is
  now the register-context structure instead of a placeholder integer.

### Changed

- **Smaller shader programs.**  Expressions of literals fold at compile time
  (arithmetic, `exp` / `log`, `sqrt`, trigonometry, `min` / `max` / `clamp`,
  `round`, `smoothstep`, `fmod`, `abs` and the rest), an `if` whose condition
  is constant compiles only the taken arm, products fuse with additions into
  `MAD`, copies are read through their source, and outputs are written
  directly.  On 617 community fragment programs, the 481 that compile
  differently use 81,505 instructions instead of 105,792, and 11 that were
  refused now compile.
- **Vertex program limits.**  A vertex program longer than 544
  instructions or needing more than 32 temporaries is refused with a
  diagnostic instead of producing a program the hardware cannot run.

### Fixed

- **Shader out parameters written under a branch** are stored once, at the
  end, in both profiles; `&&` and `||` on vectors no longer short-circuit;
  uniform struct values survive vertex helper calls; a vertex `select` with
  a vector condition selects per lane.
- **`sys_time_get_system_time()` returns system time.**  It returned the
  wall-clock time in microseconds since 1970 instead of the microseconds
  since the system started that kernel timers and event timestamps use, so
  a timer deadline computed from it never arrived.  Differences between
  two readings were already correct.

## [v0.23.0] — 2026-10-12

### Fixed

- **Pointers are formed in 64-bit registers (PPU, 32-bit pointer model).**
  A 32-bit value used in an address (an `int` index, a difference converted
  to `size_t`, a by-value `std::string_view`, a spilled loop counter) could
  reach the load with junk in the upper 32 bits, giving an effective
  address above 4 GiB.  On a PS3 the program faults or freezes; RPCS3's
  default recompiler hides it.  Addresses are now computed in 64-bit
  registers and every pointer is zero-extended before use, so the whole
  class is gone rather than one shape at a time.  A game that froze in its
  world-generation code on a PS3 now runs.
- **The TOC is saved and restored around indirect calls with the width the
  PRX import stubs use.**  A function pointer that reached an imported
  function could return with the TOC in both halves of a register.
- **Float loads and stores keep a displacement that is a multiple of 4.**
  Vectorised loops could emit `stfs 0,1(r10)` to an aligned address through
  a base 15 bytes past the array.  The access was aligned, but a post-link
  check of the binary could not tell it from a misaligned one, which ends
  the PPU thread on a PS3.
- **Shader compiler:**
  - a `bool` parameter given a number now receives `number != 0`; `!x`
    used to read `1 - x`;
  - initialised array uniforms record their default value for every
    element, in vertex and fragment programs; an unpatched vertex program
    read zeros;
  - an `out` or `inout` parameter given a wider vector is refused instead
    of writing the wrong lanes.

### Added

- **Shader compiler:**
  - a file-scope `const` without `static` is a patchable uniform with its
    initialiser as the default, scalar, vector or array, as Cg defines it;
    `static const` still folds;
  - a source function accepts a wider vector argument, keeping its leading
    lanes, and `dot` of two scalars is their product;
  - `&&` and `||` over trees of comparisons, and `int()` of a fragment
    comparison;
  - `: TEXUNITn` on a struct-typed entry parameter binds its sampler
    members to unit n.
- **Candidate builds are labelled.**  A test build of an unreleased branch
  reads `vX.Y.Z-cand.<commit>` (set `PS3SDK_CANDIDATE=1`), never a number a
  release could carry.
- **PSL1GHT game and disc names link.**  The fifteen `sysGame*` functions
  of `<sysutil/game.h>` (`sysGameBootCheck`, `sysGameDataCheck`,
  `sysGameCreateGameData`, `sysGameGetParamString`, ...) and
  `sysDiscRegisterDiscChangeCallback` / `sysDiscUnregisterDiscChangeCallback`
  are declared without a definition, so calls to them failed to link.  They
  are now aliases of the `cellGame*` imports in `libsysutil_game_stub.a`
  and of the `cellDiscGame*` imports in `libsysutil_stub.a`.
- **PSL1GHT trophy names link.**  The seventeen `sysTrophy*` functions of
  `<sysutil/trophy.h>` (`sysTrophyInit`, `sysTrophyCreateContext`,
  `sysTrophyRegisterContextEx`, `sysTrophyUnlockTrophy`, ...) are aliases of
  the `sceNpTrophy*` imports in `libsysutil_np_trophy_stub.a`, and
  `sysGameThemeInstallFromBufferEx`, `sysGameRegisterDiscChangeCallbackEx`
  and `sysDiscRegisterDiscChangeCallbackEx` of their `cell*` imports.

- **FIFO wrap statistics.**  `ps3tc_fifo_wrap_stats(&wraps, &stall_us,
  &max_stall_us)` in `<cell/gcm/ps3tc_fifo_wrap.h>` reports how many times
  the command buffer wrapped and the elapsed wall-clock time spent inside
  the wrap callback, in total and at most once
  (`ps3tc_fifo_wrap_stats_reset()` starts over).  The time includes waiting
  for the RSX to consume the lap, the callback's sleeps and scheduling, so
  a large total shows the PPU ran ahead of the command stream rather than
  proving a GPU bottleneck.

### Changed

- **`libsysutil.a` is a linker script.**  It reads
  `INPUT ( -lsysutil_stub -lsysutil_game_stub -lsysutil_np_trophy_stub )`,
  so PSL1GHT projects that link only `-lsysutil` get the game, disc and
  trophy imports too, while projects that link the three stub archives by
  name link exactly as before.  Linking both
  ways at once does not define anything twice.

### Known issues

- Intermittent stalls at a FIFO wrap: in two RPCS3 runs during release
  testing, a large GCM program stopped with the RSX's read position
  frozen and the PPU waiting in the wrap callback. Ten later runs of the
  release build did not stall. The cause is not known yet; a dependency
  between the wrap callback's wait for the RSX to reach the end of the
  command buffer and RSX work still outstanding is being investigated.
- Samples that pass a 64 KB command buffer to `cellGcmInit`
  (`hello-ppu-cellgcm-triangle`, `-alpha-mask` and others) show a black
  screen on a PS3; they run in RPCS3.

## [v0.22.4] — 2026-10-10

### Fixed

- **Vertex programs with literals draw.**  `cellGcmSetVertexProgram` now
  loads the constants a vertex program expects preloaded: the compiler's
  literal pool (`internal-constant-N`) and uniforms declared with a
  default value.  Before, a shader such as
  `mul(modelViewProj, float4(in_position, 1.0f))` read whatever the
  constant register held and drew no geometry: `hello-ppu-cellgcm-textured-cube`
  showed only its background on a PS3, and `-triangle` and `-alpha-mask`
  drew nothing in RPCS3.  `cellGcmCgUploadInternalConsts` is no longer
  needed after `cellGcmSetVertexProgram`, and PSGL no longer calls it
  there; it still uploads the literals for code that binds another way.

### Known issues

- Intermittent stalls at a FIFO wrap: in two RPCS3 runs during release
  testing, a large GCM program stopped with the RSX's read position
  frozen and the PPU waiting in the wrap callback. Ten later runs of the
  release build did not stall. The cause is not known yet; a dependency
  between the wrap callback's wait for the RSX to reach the end of the
  command buffer and RSX work still outstanding is being investigated.
- Samples that pass a 64 KB command buffer to `cellGcmInit`
  (`hello-ppu-cellgcm-triangle`, `-alpha-mask` and others) show a black
  screen on a PS3; they run in RPCS3.

## [v0.22.0] — 2026-10-09

### Added

- **The same host tools on Linux and Windows.**  The Linux tools tarball now
  carries `bin2s`, `cgcomp`, `fself`, `fself.py`, `make_self`,
  `make_self_npdrm`, `make_sprx`, `package_finalize`, `Struct.py`, `sfo.xml`
  and `ICON0.PNG`, which only the Windows package had.  The release checks
  both packages against the same list of required files.
- **`ppu-*` and `spu-*` tool names on Windows.**  `ppu-gcc.exe`,
  `ppu-ld.exe`, `spu-gcc.exe` and the rest, as on Linux, so PSL1GHT-style
  Makefiles (`ppu_rules`) and third-party Makefiles that call them work.
- **GNU make on Windows, when none is installed.**  The package ships GNU make
  4.4.1 in `make\bin`; `setup.cmd` uses a `make` already on `PATH` (or the
  one from Git for Windows) and adds the bundled one only when there is none.
- **`setup.cmd` checks what the build paths need.**  It requires Git for
  Windows (for `sh`, `sed`, `rm` and friends) and stops with the `winget`
  command to install it when it is missing, and it lists `make`, `ppu-gcc`,
  `spu-gcc`, `sh`, `sed`, `cmake` and `ninja` as OK or MISSING.
- **tiny3d and libfont3d in portlibs** (wargio/tiny3d), for PSL1GHT homebrew
  that links `-ltiny3d -lfont3d`.
- **ps3soundlib as an opt-in portlibs recipe.**  `scripts/build-portlibs.sh
  ps3soundlib` builds the SPU sound library, audioplayer, mpg123, ogg and
  modplay into portlibs.  It is GPLv3, so it is never built by default and
  is not in the packages.
- **FreeType's legacy header layout.**  `ft2build.h` and `freetype/` are also
  installed directly under `portlibs/ppu/include`, where homebrew written
  for the old portlibs looks for them.

- **PSL1GHT sysutil names link.**  `sysUtilRegisterCallback`,
  `sysUtilCheckCallback`, `sysUtilUnregisterCallback`,
  `sysUtilGetSystemParamInt`/`String`, the eleven `video*`, the eight
  `msgDialog*` and the thirteen `osk*` functions are now exported by `libsysutil.a` as aliases of
  their `cell*` imports.  The headers already provided them as inline
  forwarders, but code that calls them without those headers, such as tiny3d
  or a library prebuilt against PSL1GHT, failed to link.
- **PSL1GHT save-data and game disc-callback functions link.**  The nine
  `sysSave*` functions (`sysSaveListLoad2`, `sysSaveDelete2`, ...) and
  `sysGameRegisterDiscChangeCallback` / `sysGameUnregisterDiscChangeCallback`
  were declared in the headers but defined nowhere, so any use failed to
  link.  They are now aliases of their `cellSaveData*` / `cellGame*` imports:
  each takes the same arguments in the same order, and each of the sixteen
  PSL1GHT save-data structs has the same size as its `cell*` counterpart in
  both data models.

- **`bin/ppu-packed-arg-scan.py`**, a post-link check for PPU code that
  uses a struct passed by value in one register (such as
  `std::string_view`) whole as an address, which faults on hardware.  It
  exits 1 on a hit, so a build can fail on it.  See `docs/known-issues.md`.

### Changed

- **The PSL1GHT Makefile path builds with `-fcommon`.**  GCC 10 and later
  default to `-fno-common`, so variables defined in headers without `extern`,
  common in homebrew written for the old GCC 7 toolchain, failed to link with
  "multiple definition".  `ppu_rules` now passes `-fcommon`; CMake projects
  keep GCC's default.
- **FreeType is built without libpng.**  libpng is only used for colour
  bitmap (emoji) glyphs, and with it `-lfreetype` also needed `-lpng`, which
  Makefiles written for the old portlibs do not list.
- **`scripts/bootstrap.sh` downloads only what the build uses.**  GCC,
  binutils-gdb and newlib are fetched as their pinned release tags at depth
  1, without the default branch's tip, and a tag already present is not
  fetched again.  PSL1GHT is fetched at its pinned commit, depth 1.  The
  ps3dev and community repositories that no build step reads are cloned only
  with `--with-reference-repos`.

### Fixed

- **A misaligned float or double no longer kills the PPU thread.**  On a
  PS3 an `lfs`/`lfd`/`stfs`/`stfd` at a misaligned address ends the thread
  silently (RPCS3 does not model it).  The compiler emitted them for
  `memcpy` into a `float`/`double` from a byte buffer and for some packed
  struct members.  It now loads and stores floating-point data from
  memory it cannot prove aligned through integer registers and an aligned
  stack slot; aligned accesses are unchanged.
- **`setup.cmd && make` did nothing when cmake or ninja was missing**:
  `setup.cmd` ended with a non-zero exit status.  It now fails only when
  Git for Windows is missing.
- **`make pkg` on Windows** read `C:wt...` paths: `PS3DEV` and `PSL1GHT` were
  exported with backslashes, which `sh` strips inside `ppu_rules` recipes.
  `setup.cmd` now exports them with forward slashes.
- **The release source tarball builds the SDK.**  `scripts/version.sh`
  required a git checkout; the tarball now carries a version stamp it reads
  instead.
- **The declared Rust version.**  The host tools need Rust 1.88 or later;
  `tools/Cargo.toml` and the README said 1.75 and 1.85.
- **Windows host tools are built from the pinned PSL1GHT commit**, not
  PSL1GHT's latest master.
- **The Windows package carried Linux copies of the binutils tools** in
  `ppu/powerpc64-ps3-elf/bin` and `spu/spu-elf/bin` (`ld`, `as`, `ar`, ...
  beside `ld.exe`, `as.exe`, ...).  Extracting with MSYS or Git Bash
  `unzip` and accepting its replace prompt put the Linux linker in place of
  the Windows one.  They are gone, and packaging fails on any Linux binary.

## [v0.21.0] — 2026-10-08

### Added

- **Link-time Cell GCM commands.**  `<cell/gcm/gcm_command_link.h>`,
  included by `<cell/gcm.h>`, declares 137 `cellGcm*` commands (18 base
  commands and 119 `*Unsafe` variants), and `libgcm_cmd.a` defines them
  for both data models.  Code that calls them as functions, or takes their
  address, now links.  `cellGcmFlushUnsafe` and `cellGcmFinishUnsafe`
  remain static inline only.
- **ILP32 and LP64 objects can no longer be linked together.**  The PPU
  compiler tags every object with its data model (GNU attribute 16,
  `Tag_GNU_Power_CellOS_Data_Model`), and `ld` refuses a link whose
  inputs disagree, naming the archive member:
  `libfoo.a(foo.o) uses the ILP32 data model, main.o uses LP64`.  Such a
  link used to succeed and crash where the two sides disagreed on a
  structure layout.  Untagged objects (hand-written assembler, or objects
  built by an earlier release) still link with either model.
  `readelf -A` prints the tag by name.
- **rsx-cg-compiler `--dump-preprocess`** prints the macro-expanded
  source and stops, like `cc -E`.
- `scripts/leakscan.py` checks an installed package for link timestamps,
  build paths and baked-in dates; `scripts/compare-builds.py` compares two
  packages file by file.

### Fixed

- **`ld --gc-sections` and compact `.opd`.**  A static function reached
  only through its descriptor (its address taken, or called through the
  descriptor) lost its section under `--gc-sections`: its descriptor's
  entry word was written as 0 and calls branched into `.opd`.  The
  `--gc-sections` links of several samples crashed `ld` outright.
- **LP64 programs no longer fault after their first import call.**
  sprxlinker now restores the TOC after every call into an LP64 import
  stub, whether or not `--lp64` is passed (the SDK's Make rules never
  passed it).  Without it, an LP64 program returned from its first
  firmware call with the wrong TOC.  `--lp64` is still accepted and has
  no effect; it no longer rewrites calls in an ILP32 program.
- **ILP32 virtual-base thunks.**  The vcall offset a virtual-base thunk
  adds to `this` is now sign-extended, so `this` no longer comes out
  2^32 too high at `-O0` and `-O2 -fno-inline`.
- **ILP32 thread-local storage.**  An `extern __thread` variable in
  non-PIC code made the compiler crash ("unrecognizable insn") at every
  optimisation level; so did `-fPIC` local-dynamic at `-O2` and local-exec
  with `-mtls-size=16`.  Initial-exec and local-exec TLS now compile and
  link in both data models.  Global-dynamic and local-dynamic (`-fPIC`)
  compile, and link only where `ld` relaxes the `__tls_get_addr` call
  away: the SDK has no `__tls_get_addr`, so unrelaxed dynamic TLS remains
  unsupported.  Local-dynamic with `-mtls-size=64` under ILP32 is
  reported as unsupported.
- **More than 64 KiB of small-model TOC is refused.**  A link that needs
  more than one TOC group (only possible with `-mcmodel=small` or
  hand-written `@toc` references) used to link and then crash; it now
  fails with a diagnostic that names `-mcmodel=medium` (the default) or
  `-mminimal-toc` as the remedy.
- **SPU sibling calls with `-fcall-saved-N`.**  When `-fcall-saved-N`
  named an argument register, a tail call passed the caller's old value
  in it.  Such calls are now ordinary calls.  Default builds are
  unchanged.
- **`<sys/ppu-asm.h>` and `<ppu-asm.h>` in C++17.**  The `__read8/16/32/64`,
  `__gettime` and `__build_opd32` macros no longer use the `register`
  storage class, which C++17 removed, so they compile under
  `-Werror=register`.
- **`cellGcmSetupContextData` and `rsxSetupContextData`.**  The size is
  in bytes, and the context's end pointer is now computed in bytes; it
  used to point about four times past the end of the buffer.
- **rsx-cg-compiler: `all()` on a scalar** (`float`, `half`, `int`,
  `bool`) is accepted, matching `any()`, instead of failing with C1101.
- **rsx-cg-compiler: `__DATE__` and `__TIME__`** give the time of the
  shader compile, or `SOURCE_DATE_EPOCH` when it is set, instead of the
  time the compiler itself was built.  An invalid `SOURCE_DATE_EPOCH` is
  refused only when a shader expands one of the two macros.

### Changed

- **Archives are deterministic.**  `ar` and `ranlib` now write every
  member header with mtime, uid and gid 0 and mode 644, so a rebuild of
  identical members gives a byte-identical archive.  Nearly every
  installed `.a` therefore has a new whole-file sha256 in this release,
  including those whose members are unchanged; a project that pins an
  archive's whole-file hash must update its pin once.
- **Fewer build-time values in the release.**  The Windows release's
  executables no longer carry link timestamps, the build directory is
  mapped out of C and C++ debug info and `__FILE__` strings, the binutils
  man pages take their date from the commit, and rsx-cg-compiler no
  longer embeds the date it was built.  Some build paths remain: assembler-source
  debug info in `libc.a`/`libg.a` and the SPU `init_fixups.o`, OpenSSL's
  built-in directories in the packaging tools, the configured install
  prefix in the toolchain executables, the configure command line in the
  GCC drivers and `cc1`/`cc1plus`, the GCC plugin headers, the SPU
  libstdc++ libtool files, and the native Linux binutils copies under
  `ppu/powerpc64-ps3-elf/bin` and `spu/spu-elf/bin`.  The Rust tools print
  the version from `tools/VERSION`, so a version bump no longer changes
  their code.
- **An SPU image's `.note.spu_name` holds the image's file name**, not
  the build directory's path, both for `ps3_add_spu_image` and for the
  `libspumars` modules.
- The ABI specification describes the compact `.opd` TOC word as
  `R_PPC64_ADDR32` against `.TOC.`, which is what the toolchain emits.

## [v0.20.6] — 2026-10-06

### Fixed

- **LP64 ABI correction: `<cell/np/sns.h>`.**  The header now includes
  `<ppu-types.h>` on PPU, so the pointer fields of
  `SceNpSnsFbInitParams` (`pool`) and `SceNpSnsFbStreamPublishParam`
  (`message`, `name`, `caption`, `description`, `link`, `picture`,
  `data`) are 32-bit under `-mlp64` whatever the include order.  Before,
  including the header ahead of `<ppu-types.h>` gave 64-bit fields that
  do not match the firmware layout.  ILP32 (the default) is unchanged.
- `<cell/np/commerce.h>`, `<cell/np/commerce2.h>`,
  `<cell/np/custom_menu.h>`, `<cell/np/matching.h>`, `<cell/np/score.h>`,
  `<cell/np/tus.h>` and `<cell/np2/matching2.h>` now include
  `<ppu-types.h>` themselves on PPU instead of relying on
  `<cell/np/common.h>`.  No layout change.
- **PPU headers compile on their own.**  Each of these now builds as the
  first and only include of a C or C++ translation unit:
  - `<cell/mouse/mouse_codes.h>` includes `<stdint.h>`;
  - `<cell/np2/init.h>` takes `ATTRIBUTE_PRXPTR` from `<ppu-types.h>`;
  - `<cell/sail/player.h>` includes the component headers its
    `cellSailPlayerAdd*` calls take;
  - `<cell/spurs/exception.h>` and `<cell/spurs/exception_types.h>` no
    longer fail in C++ when included before `<cell/spurs/types.h>`;
  - `<sys/raw_spu.h>`: `get_reg_addr()` and `get_ls_addr()` return a
    plain `uintptr_t`, dropping a `volatile` qualifier on the value;
  - the legacy `<sys/file.h>`, `<sys/interrupt.h>`, `<sys/tty.h>`,
    `<sys/usbd.h>`, `<ssl/ssl.h>` and `<mars/base.h>` headers no longer
    warn about integer-to-pointer casts.
- **rsx-cg-compiler: `pow(x, 0)` folds to 1.**  The base expression is no
  longer evaluated, so its instructions and any input it alone read are
  dropped from the program.
- **rsx-cg-compiler: uppercase swizzles are refused.**  A swizzle written
  in uppercase (`v.XYZ`, `v.RGBA`) now fails with error C1048 instead of
  compiling to code that differs from the lowercase spelling.
- **rsx-cg-compiler: a missing vertex entry point is an error, not a
  crash.**  Naming an entry function that does not exist on the vertex
  profile now reports a diagnostic and exits non-zero.

## [v0.20.0] — 2026-10-05

### Added

- **rsx-cg-compiler: named extensions.**  `--extension=<name>`
  (repeatable) enables one opt-in language extension and
  `--list-extensions` prints the table.  Every extension is off by
  default, an unknown name is refused, and a source that needs one is
  refused with a diagnostic naming the exact flag.  The extensions:
  `bom` (a leading UTF-8 byte order mark, in the main source and in
  `#include` files), `utf16` (a source starting with a UTF-16LE or
  UTF-16BE byte order mark, transcoded strictly; an odd length, an
  unpaired surrogate or a NUL is still refused), `declarator-types`
  (`float3 a = ..., b = ...;` gives `b` the declared type),
  `static-parameters` (`static` on helper parameters), `glsl-functions`
  (`fract`, `mix` and floor-remainder `mod`) and `glsl-types` (`vec2..4`,
  `ivec`, `bvec`, `dvec`, `mat2..4` and `matRxC`, with Cg row-major
  shapes and conversions).
- **rsx-cg-compiler: matrices.**  Non-square `float3x4` / `float4x3`;
  matrix constructors from scalars, vectors and mixed arguments (packed
  row-major), local `bool` matrices and arrays of matrices; vector-times-
  matrix and matrix-times-vector products in both profiles, including
  two-column and one-dimensional forms; scalar-times-matrix,
  component-wise matrix arithmetic, `determinant` and `transpose`;
  constant-index stores into a matrix row; matrix uniforms in fragment
  programs (with a relocation entry per row), indexed vertex-program
  matrix uniforms, and file-scope `const` matrices folded to literal
  rows.
- **rsx-cg-compiler: arrays, structs, statics and initialisers.**
  Array uniforms (constant indices in both profiles, run-time indices in
  vertex programs); local, file-scope and nested brace initialisers,
  flattened initialiser lists and unsized arrays that take the
  initialiser's length; `static` and `static const` file-scope values,
  including mutable statics and statics whose initialiser is computed at
  program start; uniform struct entry parameters (one uniform per
  member, nested and shadowed structs included), struct initialisation
  from a scalar, nested local struct initialisers and identical struct
  redefinitions; file-scope `typedef` aliases, multi-declarator
  declarations, the comma operator, constant-expression array sizes,
  `inline`, the `texobj` sampler spellings, and `double` (as `float`).
- **rsx-cg-compiler: control flow and helpers.**  Static `for` loops with
  a provable trip count are expanded (up to 64 iterations), in the entry
  and in helpers.  Helpers may contain `if`/`else`, return early under a
  constant or run-time condition, call other helpers, and take `out` and
  `inout` parameters.  A fragment program whose other exits all
  `discard` may return normally.  `!`, `&&`, `||` and `?:` work
  component-wise on vectors, and an empty statement is accepted.
- **rsx-cg-compiler: standard library.**  `fmod`, `modf`, `any`, `all`,
  `lit`, the pack/unpack family, `tex1D`, `tex2Dproj`, `tex2Dlod`,
  `tex2Dbias`, `tex3D`, the precision-prefixed texture overloads
  (`f4tex2D`, `h2tex2D`, `h3texCUBE` and the rest), `tex2D` with a
  `float3` coordinate, packed depth texture fetches, `float3`/`float4`
  `ddx`/`ddy`, and vertex texture fetch.  Vertex programs gain `pow` on
  vectors, `reflect`, `refract`, `lerp`, `normalize` on `float2`,
  division and the scalar intrinsics.
- **rsx-cg-compiler: inputs, outputs and reflection.**  Vertex inputs
  `TANGENT`, `BINORMAL`, `BLENDWEIGHT` and `BLENDINDICES`; fragment
  inputs with no semantic (bare or as struct members) take the lowest
  free `TEXCOORD` the program reads; sampler members of a varying struct
  and samplers among the entry's inputs become uniforms; explicit
  sampler units (`TEXUNITn`, `register(sN)`) are honoured; multiple
  render target outputs keep their declared precision; vertex point-size
  and clip-distance outputs are kept.  Fragment reflection records
  `WPOS`, `COLOR0`..`COLOR3` and `samplerRECT`, and an initialised
  uniform's default value reaches the parameter table.  `__CGC__` is
  predefined, so headers written for Cg take their Cg branch.  A
  fragment program with no effect (`void main() {}`) compiles to a
  one-instruction program.
- **`scripts/which-copy.sh` and the installed-copy map.**  Some sources
  exist in two copies and only one is built into the installed SDK.
  `scripts/installed-copy-map.tsv` and `docs/installed-copy-map.md`
  name the installed copy of each, `scripts/which-copy.sh` answers which
  copy an installed artefact comes from, and
  `scripts/verify-installed-copy-map.sh` checks an install against the
  map.  The SDK and runtime builds log a `REPLACING` line whenever they
  overwrite a PSL1GHT artefact.

### Changed

- **`cellGcmInit` uses the whole command buffer it is given.**  The
  requested command-buffer size is validated against the IO mapping and
  becomes the FIFO's extent, keeping the reserved prefix and the tail
  jump; a larger admitted buffer means fewer wraps.  A size that is not
  word-aligned, smaller than 12 bytes, larger than the IO size, or not
  contiguously mapped makes `cellGcmInit` return an error.
- **rsx-cg-compiler refuses shapes it used to accept wrongly.**  A
  vertex program that never writes `POSITION` (C6014); a run-time index
  into a vector (C1011; it used to read lane `x` whatever the index); a
  fragment program that would encode a temporary register index of 48 or
  more; a write through a `const` helper parameter; a semantic on a
  struct-typed member or selected-entry parameter (helper annotations
  are accepted without input binding); a return semantic on a called
  function; a struct redefined with a difference (C1047); one
  semantic-less struct type used by two fragment inputs; a flattened
  uniform struct used as a whole value; and conflicting explicit
  constant bindings.
- **rsx-cg-compiler register layout.**  A vertex uniform that is never
  read and has no explicit binding takes no `c[]` register, so the
  registers of the uniforms after it and of the literal pool move.  A
  vector stored into a scalar keeps lane `x`, and in a declarator list
  a later declarator takes the type named in an earlier initialiser
  (default mode; `--extension=declarator-types` keeps the declared
  type, and the default mode warns where the rule changes a type).
- **rsx-cg-compiler diagnostics.**  Errors report the file and line the
  author wrote, not a position in the composed unit; an unknown local
  type is reported once; and an unsupported construct is named (the
  operation, callee, or input with its type and semantic) instead of a
  generic emitter failure.

### Fixed

- **Switch statements could jump to the wrong address (PPU compiler,
  ILP32).**  A relative jump-table target was formed with a 64-bit add,
  so a negative table offset could set bit 32 of the branch address.
  The target is now truncated to 32 bits before the branch.  LP64 and
  absolute jump tables are unchanged.
- **gcm callback calls are plain C calls.**  The FIFO wrap callback was
  invoked through inline assembly whose register saves could overlap
  the callee's argument save area, corrupting registers around the
  callback.  `cellGcm*` and `rsx*` now call it as an ordinary C
  function in both ABIs, and the context fields the callback rewrites
  are re-read after it.
- **`cellGcmSetTransferData` / `rsxSetTransferData` no longer overrun the
  command buffer.**  Every call with an ordinary pitch took the
  row-by-row path and never stopped emitting commands.  Pitches are now
  signed, a pitch outside -32768..32767 is copied one row per command
  with both offsets advanced, and a pitch of 32768 is treated as out of
  range.  Fixed in both `libgcm_cmd` and `librsx`.
- **rsx-cg-compiler wrong code.**  Fixed: swizzles of swizzles and
  constant vector indices; struct field updates and partial vector
  fields in struct outputs; a scalar-to-vector cast (a broadcast, not a
  bitcast); `half` values computed at full precision; a texture fetch's
  precision; a uniform `pow` exponent read from lane `x`; a value reused
  from a block that does not dominate its use; an uninitialised local
  joined at an `if` taking the other arm's value; numeric values used as
  conditions; `clamp(x, 0, 1)` in fragment programs; fog computed before
  an alpha kill; `normalize` of a `float4` ignoring `w`; a fragment
  instruction reading two different `COLOR` inputs; two inline constant
  blocks on one fragment instruction; a swizzled write to a file-scope
  uniform; `half` temporaries assigned unusable or out-of-range register
  numbers (allocation now renumbers whole slots, preserving aliases, and
  keeps conservative register limits); `fixed` constant conversions; and
  denormal `half` constants (now flushed to zero).  A fragment entry's
  return type is honoured at the colour output, and a declared `half`
  colour output is written in `half`.
- **rsx-cg-compiler preprocessor.**  Macros expand with hide sets,
  `defined` is resolved during expansion, a macro is function-like only
  when `(` touches its name, arguments the body never names are still
  scanned, and a suppressed `#line` marker changes nothing.
- **rsx-cg-compiler output no longer depends on the C++ toolchain it is
  built with.**  A compiler built with clang and libc++ wrote stack
  contents into uniform default constant blocks and refused
  `uniform float4 c = 0.5;`.  The output is also deterministic where an
  `if`/`else` join used to be emitted in hash order.

### Removed

- **rsx-cg-compiler: the legacy NV40 shape matcher.**  The general
  lowering is the only back end.  `--legacy-lowering` and
  `RSXCG_GENERAL=0` now fail with a message saying the matcher was
  removed; `--general-lowering` is still accepted and does nothing.

### Known issues

- An LP64 program packaged through the Make rules needs an explicit
  `sprxlinker --lp64` on the ELF before `make_self`; the CMake
  functions run it.
- The FIFO wrap callback prints a `PS3TC-FIFO-WRAP waiting for GET`
  line from its wait loop while the RSX has not consumed the commands
  it needs, which can flood the TTY under a stalled or slow GPU.
- rsx-cg-compiler accepts a `float` variable passed to an `out fixed`
  or `inout fixed` helper parameter; it should be refused.

## [v0.19.0] — 2026-09-30

### Added

- **SPU code overlays (libovis).**  Overlay sections share a local-store
  range and are loaded on demand from an overlay table in main memory:
  `<cell/ovis.h>` on the PPU (`cellOvisGetOverlayTableSize` and
  `cellOvisInitializeOverlayTable` build the table; drop the overlay
  segments from an SPU image) and on the SPU (map sections by hand with
  `<cell/ovis/mapper.h>`, or automatically on each call with
  `<cell/ovis/auto.h>`).  Host tools `cellOvisMkLdscript`
  and `cellOvisConfigAuto`; `ps3_add_spu_image(... OVIS_CONFIG <xml>)` or
  `(... OVIS_AUTO <sources>)`.  Sample `samples/spu/hello-ovis`.
- `<cell/error.h>`: the error flag, facility codes and
  `CELL_ERROR_MAKE_ERROR`.
- **Video decoder headers:** `<cell/codec/vdec.h>` with `vdec_avc.h`,
  `vdec_mpeg2.h` and `vdec_divx.h`.
- **Audio decoder headers:** `adec_celp.h`, `adec_celp8.h`, `adec_m4aac.h`,
  `at3_adapter.h`, `atx_adapter.h`, `lpcm_adapter.h`, `mp3_adapter.h` and
  `mpegbc_adapter.h`; `<cell/codec.h>` includes every codec header.
- Audio input devices (`cellAudioIn*`, `CellAudioInDeviceInfo`) through
  `<sysutil/sysutil_sysparam.h>`.
- gcm: `cellGcmSetTextureAddressAnisoBias`, `cellGcmSetTextureOptimization`,
  `cellGcmSetVertexTexture`, `cellGcmReserveMethodSize`,
  `cellGcmGetLastSecondVTime`, `CellGcmDisplayInfo`, further gcm enum
  values and the performance-monitor counter selectors.
- Constants: keyboard key codes, modifier,
  LED and mapping values (`<cell/keyboard/kb_codes.h>`), mouse info,
  tablet and button values (`<cell/mouse/mouse_codes.h>`,
  `cellMouseInfoTabletMode`), pad peripheral classes and BD remote codes,
  l10n code pages, socket error codes (`SYS_NET_ERROR_*`, `SYS_NET_E*`),
  SSL certificate selectors, process parameter limits and section
  attributes.
- `sys_process_getpid` and the other process calls under their canonical
  names; `CellSailFuture`; `struct sockaddr_in_p2p`.
- `spu-elf-to-ppu-obj wrap --format binary` embeds job-queue jobs with
  startup code (e_flags 2) with their SPURS JOB INFO trailer; they were
  refused before.
- **Data streams (libdaisy, `<cell/daisy.h>`).**  Producer and consumer
  ports (`Pipe::InPort`, `Pipe::OutPort`) over a buffer and a queue
  control: local streams within one SPU or between PPU threads, atomic
  streams between SPUs and a PPU thread with several producers and
  consumers, and signal-notification streams between two SPUs of a thread
  group; buffers in local memory or in main memory by DMA.  Sample
  `samples/spu/hello-daisy`.

### Changed

- The simdmath `*f4fast` forms (`sinf4fast`, `cosf4fast`, `sincosf4fast`,
  `tanf4fast`, `asinf4fast`, `acosf4fast`, `atanf4fast`, `atan2f4fast`,
  `expf4fast`, `exp2f4fast`, `expm1f4fast`, `logf4fast`, `log2f4fast`,
  `log10f4fast`, `log1pf4fast`, `powf4fast`, `sqrtf4fast`) are their own
  reduced-accuracy implementations instead of the accurate ones: shorter
  polynomials over each form's documented domain, and on the PPU the VMX
  exp / log estimates.  Accuracy and domain per form are listed in
  `<simdmath/fastf4.h>`.

### Fixed

- `sys_spu_elf_get_information` and `sys_spu_elf_get_segments` are the
  system library functions again; the header had replaced them with inline
  versions that returned no segments.
- `stat` and `fstat` fail with `EOVERFLOW` for a file larger than `off_t`
  can represent (above 2 GiB in the default PPU ABI) instead of reporting a
  truncated, possibly negative size.
- Including `<simdmath/simdmath.h>` and `<simdmath.h>` in one unit (directly,
  or through the vectormath headers) no longer fails with "declared extern
  and later static": the library header brings in the inline definitions
  instead of declaring its own prototypes.
- PPU compiler, ILP32 (the default data model): a loop over arrays could form
  an effective address above 4 GiB and fault.  The loop IV optimizer biased a
  pointer offset by one element below the array, stored it to the stack as a
  32-bit value and reloaded it zero-extended, and the full-width add carried
  into bit 32.  `-fivopts` is now off by default under ILP32 (an explicit
  `-fivopts` still enables it; LP64 is unchanged).  New
  `scripts/ilp32-address-lint.py` scans a disassembly for the shape.
- PPU compiler, ILP32: a counted loop could run about 4 billion times.  The
  loop count went into the 64-bit count register as a 32-bit value without
  clearing its upper half; a count computed from a negative `int` set bit
  32.  The count is now zero-extended to register width, as in LP64.  This
  showed up as `printf("%f")` writing digits until it faulted.

### Known limitations

- Overlays work in SPU threads and SPURS tasks; SPURS jobs cannot use
  them yet (the job linker script fixes the job's segments).
- The ILP32 compiler forms addresses from 32-bit values in 64-bit registers;
  the fix above removes the one optimizer pass known to leak the upper bits,
  not the cause.  RPCS3's default PPU recompiler truncates such addresses, so
  a program can pass there and fault on hardware; the PPU interpreter reports
  them as a narrowing error.

## [v0.18.0] — 2026-09-30

### Added

- **SPU libsync2.**  Mutex, semaphore, condition variable and queue for SPU
  code, working with the system libsync2 module, with thread types and
  notifiers for SPURS tasks, SPURS jobs, job queue jobs and PPU threads and
  fibers.  Headers under `cell/sync2/` for PPU and SPU; the PPU module
  variables work through their import slots.  Sample
  `samples/spurs/sync2-objects`.
- **Fibers.**  PPU fibers run on threads other than the one that
  initialized them; `cell::Fiber::Ppu::Util::Runtime`; SPU code signals PPU
  fibers (`cellFiberPpuSendSignal`, the fiber utility worker control).
- **SPU code can name PPU symbols** (`CELL_SPURS_PPU_SYM`): embed the image
  with `ps3_add_spu_image(... PPU_OBJECT)` and the PPU link fills in the
  addresses.  The raw-byte embed paths refuse such an image.
- **SPU C++:** parenthesised vector literals and scalar splats
  (`(vector unsigned int)(1, 2, 3, 4)`, `(vector float)(x)`).
- **SPURS tasks run C++ static constructors** before their main.
- **simdmath:** `<simdmath.h>` defines every function as a static inline
  (PPU and SPU), so calls, function addresses and `std::` names need no
  `-lsimdmath`; PPU `remainderf4`; `divf4fast`, `recipf4fast` and
  `rsqrtf4fast` use the hardware estimates.  The SDK builds `libsimdmath`
  itself.
- **`make_sdata`** host tool and `ps3_make_sdata()`: developer SDATA files
  for `cellFsSdataOpen`.  Sample `samples/lv2/hello-sdata`.
- **Raw SPUs:** `<sys/raw_spu.h>` with the `sys_raw_spu_*` calls, the local
  store and problem-state addresses, register offsets (`SPU_NPC` ...) and
  mmio accessors; `<sys/fixed_addr.h>`.  Sample `samples/lv2/hello-raw-spu`.
- gcm: every gcm function is also callable as `cell::Gcm::cellGcm...`;
  `cellGcmSetLineSmoothEnable`, `cellGcmSetDrawInlineArray`,
  `cell::Gcm::CellGcmContext`.
- `cellDbgFontConsolePuts`; `off64_t`; `CELL_KB_*` and `CELL_MOUSE_*`
  return codes; `M_PI` in strict language modes; the SPU `<stdlib.h>`
  brings in the SPU intrinsics and vector types; `<sys/dbg.h>` brings in
  `SYS_PROCESS_PARAM`.
- The rest of the `sys_spu_thread` and `sys_spu_thread_group` system calls.

### Fixed

- `pthread_mutex_trylock` on a held mutex returns POSIX `EBUSY` again
  (v0.17.0 returned `0x8001000A`).
- SPURS job chain jobs are linked where the job manager runs them (LS
  0x4c00), so addresses stored in job data (pointers, function tables,
  vtables) are right; `spu-elf-to-ppu-obj --format jobbin2` wraps them.
- SPURS tasks define `__dso_handle`, so C++ tasks with static objects link.
- libPSGL carries the Cg binary reader: PSGL programs link with `-lPSGL`
  alone.
- The sync2 object headers include `thread.h` and `error.h`.
- `SYS_EVENT_QUEUE_LOCAL` is the private IPC key 0.
- SPU `intptr_t` / `uintptr_t` are `int` / `unsigned int`.
- The `spurs-status` sample builds from the release package: the SPURS
  suite it runs ships under `tests/regression/spurs-suite`.

### Changed

- The SPU `libfiber.a` and `libsync2.a` are required release artifacts.

### Known limitations

- POSIX file sizes are 32-bit in the default PPU ABI; see
  `docs/abi/large-file-off-t.md`.

## [v0.17.0] — 2026-09-28

### Added

- **SPURS on the SPU.**  SPU tasks (`libspurs_task.a`, `-mspurs-task`) with
  the task services: yield, signals, exit codes, Task2 create/join, LS
  patterns and context save/restore, event flags, queues, lock-free queues,
  barriers, semaphores, workload control, trace and task creation from a
  task.  SPU jobs and job queues (`libspurs_jq.a`): pushes through the
  command ring (job, job list, Job2, push-and-release, flush, sync), ports
  and Port2, the descriptor pool, signals and suspended-job sizes.  A push on
  a full ring or an exhausted pool sleeps until the queue makes room.
- **C++ SPURS jobs.**  A job linked with `-mspurs-job-initialize` has its
  `.bss` cleared, is relocated at load time, and runs its constructors and
  destructors (with its own `atexit` list and static guards).
- **Custom policy modules and relocatable work units.**  `-mcustom-module`
  builds a position-independent SPU image that relocates itself and runs its
  `.init_array`/`.fini_array` (`init_fixups.o`).
- `spu-elf-to-ppu-obj wrap --format task` embeds a SPURS task ELF with its
  `CellSpursTaskBinInfo` (`_binary_<name>_taskbininfo`): the ELF address,
  the context save size and the LS pattern.  A task that declares
  `CELL_SPU_LS_PARAM(heap, stack)` saves its image, its heap and its stack;
  otherwise all local storage above the SPURS area except whole read-only
  blocks.
- **SPU pic multilib.**  `-fpic` SPU code links position-independent
  `libc`, `libm`, `libstdc++` and `libgcc`.
- The PPU SPURS surface is complete: workload control
  (`cellSpursSetMaxContention`, `SetPriorities`, `SetPriority`,
  `SetPreemptionVictimHints`, `GetInfo` and `CellSpursInfo`), exception
  event handlers (`<cell/spurs/exception.h>`), ready counts, and the matching
  `cell::Spurs` C++ members.
- `cellDma` for the SPU: the full `<cell/dma.h>` surface; unaligned
  transfers are split into commands the MFC accepts.
- The `sys_` synchronization surface: `sys_lwmutex`, `sys_lwcond`,
  `sys_rwlock`, `sys_semaphore` and related types in
  `<sys/synchronization.h>`.
- `sys_prx_*` calls and types in `<sys/prx.h>`.
- Driver options: PPU `-mp32` and `-mp64` (aliases of `-mno-lp64` and
  `-mlp64`); SPU `-mraw` (link a Raw SPU program without the SPU thread
  runtime), `-mfloat=`/`-mdouble=` (`accurate` turns off multiply-add
  contraction for the unit), and `-q` (keep relocations).
- Samples: `spurs-status`, a live on-screen board that runs the SPURS
  regression suite, and `hello-spurs-task2`.
- Regression suite `tests/regression/spurs-suite`: one row per SPURS feature
  and SPU driver mode.

### Changed

- **Every SPU SPURS driver mode links `libspurs`.**
- **`sys_event_t` members are `data1`..`data3`.**  `data_1`..`data_3`
  remain as aliases of the same storage; an unbraced positional initializer
  now draws `-Wmissing-braces` in C.
- **In C++, `CellSpursTaskset2` derives from `cell::Spurs::Taskset`,** so a
  `Taskset2` carries every `Taskset` member (`createWithAttribute`,
  `shutdown`, `join`, ...).
- **`std::string` is available after `<vector>`, `<deque>`, `<list>`,
  `<map>`, `<set>` or `<iterator>`.**
- **`memalign` is declared by `<stdlib.h>` and is `std::memalign` after
  `<cstdlib>`.**
- `cellSpursAttachLv2EventQueue` takes `isDynamic` as `int`.
- `vector` is a context-sensitive keyword for SPU code under strict
  `-std=` modes, as it already was for the PPU.
- `CELL_OK` is defined by every header that returns Cell error codes, and
  `<cell/gcm.h>`, `<cell/cell_fs.h>` and `<cell/dbgfont.h>` include
  `<stdio.h>`.
- dbgfont follows `CELL_DBGFONT_MAGFILTER_*` (nearest unless linear is
  asked for), places glyphs on whole pixels when the config gives the screen
  size, and filters text drawn below the font's size.
- CMake refuses a SPURS job image that has no `_start`.

### Fixed

- SPU tasks run on a task-owned stack at the top of local storage, and the
  task start-up frame keeps the link-register slot in local storage.
- `<cell/spurs/workload.h>` is installed for the SPU as well.

## [v0.16.4] — 2026-09-27

### Fixed

- Correct optimized PPU 32-bit equality/inequality arithmetic when the
  operands have different upper register halves. Restore the seven carry
  patterns in GCC patch 0014 to the target's hardware-width mode. The defect
  affects both ILP32 and LP64; a separate O0 judge now checks 115 literal
  results at each of O1, O2 and O3 in both ABIs. Matched RPCS3 runs recorded
  24 failures per configuration before the fix and zero after it.
- Correct the NP Commerce2 and NP SNS sysmodule IDs to `0x0044` and
  `0x0059`, preserve their aliases, and add 26 missing IDs including
  `SYSUTIL_GAME` (`0x003e`). The earlier SNS firmware-retirement diagnosis
  was based on the incorrect `0xf043` ID. Both corrected IDs now return
  success in the RPCS3 sample runs; this does not establish online-service
  functionality or physical-hardware support. C11/C++17 constant checks
  now also run in host-only CI.

## [v0.16.0] — 2026-09-26

### Changed

- **Platform macros are predefined; code that tests them may take a new
  path.**  Both compilers now predefine `__CELLOS_LV2__` and
  `__STRICT_ALIGNED`.  The PPU compiler also defines `__LP32__`, `_LP32` and
  `__POINTER_32BIT__` in the default ILP32 model (not under `-mlp64`); the SPU
  compiler defines `__LP32__`, `_LP32`, `__DOUBLE_ACCURATE__` and
  `__FLOAT_FAST__`.  Code that selects a PS3 or a host branch on
  `__CELLOS_LV2__` now takes the PS3 branch.  `-U` still removes any of them,
  and the last `-mlp64`/`-mno-lp64` decides the PPU set (GCC patch 0046, SPU
  GCC patch 0008).
- **SPU `cellSyncQueuePush`, `TryPush`, `Pop`, `TryPop`, `Peek` and `TryPeek`
  take a DMA tag.**  The signature is now `(ea, buffer, tag)`; the element is
  moved on the caller's tag instead of the one stored at `Initialize`, and a
  tag above 31 returns `CELL_SYNC_ERROR_INVAL`.  SPU code calling the
  two-argument form must add the tag.
- **SPU `main` receives the fourth thread argument.**  `crt1.o` now passes all
  four 64-bit words of the SPU thread argument (`$3`-`$6`) to `main`; a
  four-argument `main` used to read a stale register in its last parameter
  (SPU newlib patch 0005).  `crt2.o` is unchanged.
- **`sys_spu_thread_argument_t` is its own type with `arg1`..`arg4`
  members.**  It was a typedef of PSL1GHT's `sysSpuThreadArgument`
  (`arg0`..`arg3`); code using the snake_case name with `arg0` must use
  `arg1`..`arg4`.  `sys_spu_thread_argument_initialize` zeroes it, and
  `sys_spu_thread_initialize` accepts it.  `sysSpuThreadArgument` is
  unchanged.
- **Vectormath C++ types lose their user-declared copy assignment.**
  `Vector3`, `Vector4`, `Point3`, `Quat`, `floatInVec` and `boolInVec` use the
  implicit copy assignment and are now trivially copyable, which removes the
  deprecated-copy warnings.  Assignment behaves as before; only code that
  names the operator (`&T::operator=`) stops compiling.
- **`CELL_SDK_VERSION` is defined** by `<sdk_version.h>`, so code that gates
  features on it now sees them; `PS3SDK_VERSION_*` still names the PS3DK
  release.  With it defined, `psglRescAdjustAspectRatio` is the inline in
  `<PSGL/psgl.h>` that calls `cellRescAdjustAspectRatio`, rather than an empty
  function in `libPSGL`.
- **SPU SPURS links select their startup through the driver.**
  `-mspurs-task`, `-mspurs-job` and `-mspurs-job-initialize` pick the startup
  object, service archive and linker script for each mode; ordinary SPU links
  are unchanged, and the full `libspurs_task.a`, `libspurs_job.a` and
  `libspurs_jq.a` remain for manual links.  Job links defining `__SPU_GUID`
  get a content-derived 64-bit program identity.  Conflicting SPURS modes,
  and SPURS modes combined with `-shared` or `-r`, are refused (SPU GCC patch
  0006, SPU binutils patches 0002-0003).  An initialized job may define
  `cellSpursJobMain2` directly or `cellSpursJobQueueMain`.
- **SPU `-shared` links fail with an explicit "SPUDLL shared links are not
  supported" error** instead of silently producing an ordinary executable
  (SPU GCC patch 0007).
- **`cellGcmCgGetParameterResource` returns `CGresource`** instead of
  `uint32_t`.
- **`<cell/pngdec.h>` moved to `<cell/codec/pngdec.h>`**, beside the JPEG
  decoder; the old path forwards to it.
- **CMake projects rebuild every object once after an SDK upgrade.**  Each
  C/C++ compile force-includes a stamp generated from `$PS3DK/VERSION`, so a
  new SDK version recompiles objects that older headers produced instead of
  linking them against new ones.  A build tree configured before this
  release needs one clean build.
- **PSL1GHT's installer no longer overwrites SDK-owned headers.**  PSL1GHT is
  installed by `scripts/install-psl1ght.sh`, and the SDK now owns
  `<sys/mutex.h>`, `<sys/cond.h>`, `<sys/event_queue.h>`, `<sys/sem.h>`,
  `<sys/systime.h>`, `<sys/spu.h>`, `<sys/prx.h>` and `<lv2/prx.h>`.

### Added

- **SPU `libsheap`**: the shared heap (`cellSheapInitialize`, `Allocate`,
  `Free`, `QueryMax`, `QueryFree`) and keyed objects
  (`cellKeySheapInitialize` and `New`/`Delete` for buffer, mutex, barrier,
  queue, rwm and semaphore), with `<cell/sheap.h>` and `<cell/sheap/*.h>` for
  SPU.  The heap layout is shared with the PPU `cellSheap`, so one heap can be
  used from both sides.  Link with `-lsheap -lsync -ldma -latomic`.
- **SPU fiber contexts in `libfiber`**: `cellFiberSpuContextInitialize`,
  `Run`, `Self` and `Switch` (checked and unchecked) from
  `<cell/fiber/spu_context.h>`, for cooperative switching inside one SPU
  program.  The SPU `libfiber.a` was previously empty.  The minimum stack is
  80 bytes.
- **SPU SPURS headers**: SPU code including `<cell/spurs.h>` and
  `<cell/spurs/*.h>` gets the SPU forms of the task, event flag, barrier,
  queue, semaphore, lock-free queue and job-queue port interfaces, with 64-bit
  effective addresses, `cellSpursGetSpuGuid` and `CELL_SPURS_PPU_SYM`.  The
  port2 flush/sync calls take a DMA tag.
- **SPU `libspurs.a`**: `-lspurs` on SPU links the SPURS module, task,
  semaphore and signalling services without a startup object, so it links in
  ordinary, task and job modes.
- **`cellSpursTaskMain` task entry.**  A SPURS task may define
  `int cellSpursTaskMain(qword, uint64_t)`; its return value becomes the task
  exit code.  A task defining `cellSpursMain` keeps its existing behaviour.
- **SPU `libatomic.a`** with an external definition of each of the twenty
  `cellAtomic*` operations, for code that declares them itself or takes their
  addresses.
- **`cgnv2elf`**, a host tool that converts one or more `.vpo`/`.fpo` files, or
  a folder of them, into the ELF shader archive loaded by PSGL.  `-u` is
  refused.  Installed with the host tools on Windows and Linux.
- **POSIX clocks and sleep in `librt`**: `clock_gettime` (`CLOCK_REALTIME`,
  `CLOCK_MONOTONIC`) and `nanosleep` in `<time.h>`, and
  `pthread_attr_setschedpolicy` (`SCHED_OTHER` only) and
  `pthread_attr_setinheritsched` (`PTHREAD_INHERIT_SCHED` only).  See
  `docs/posix-time.md`.
- **AltiVec keywords under strict `-std` modes.**  `vector`, `pixel` and
  `bool` are recognised as AltiVec keywords with `-std=c++98`, `-std=c11` and
  the other non-GNU modes, so vector math and simdmath code builds there;
  identifiers named `vector` and `std::vector` still work (GCC patch 0042).
- **`<simdmath.h>`, `<sdk_version.h>` and `<cell/sdk_version.h>` for SPU**, and
  `<cell/sheap/error.h>` and `<cell/sheap/sheap_types.h>` in both trees.
- **`__CELL_GCM_H__`** is defined by `<cell/gcm.h>`.
- **Regression rows** `posix-time`, `altivec-strict-std`, `minimal-toc`,
  `spu-fiber-context`, `spu-thread-args` and the seven `spu-sheap` rows.

### Fixed

- **Applications defining their own `audioInit` or `audioQuit` failed to
  link** against `libaudio_stub`; those names are now weak there.
- **`-mminimal-toc` failed to compile under ILP32** for any function that
  touched the TOC (GCC patch 0043).
- **Relative paths ignored the working directory.**  After `chdir`, a relative
  `open`, `fopen`, `stat`, `mkdir`, `rmdir`, `unlink`, `rename`, `link`,
  `chmod`, `truncate`, `utime` or `opendir` (and `std::ifstream`) failed.  They
  now join the path to the working directory and behave exactly as the
  absolute spelling does; a `NULL` path sets `EFAULT`.
- **SPU `cellSyncMutex` did not exclude the PPU.**  The SPU side used its own
  flag word; it now takes tickets on the same 32-bit ticket word as the PPU.
- **SPU `cellSyncQueueInitialize` and `cellSyncRwmInitialize` lost their
  descriptor** (element size, depth, buffer address, tag) before storing it.
- **SPU `cellSyncBarrierInitialize` accepted 0 or more than 32767
  participants**; it now returns `CELL_SYNC_ERROR_INVAL` (and
  `CELL_SYNC_ERROR_ALIGN` for a misaligned word) without writing.
- **Code including `<wchar.h>` before `<stdarg.h>` or `<cstdarg>` did not
  compile**; the SDK's `<stdarg.h>` now forwards on every inclusion.
- **Header warnings under `-Werror`.**  Every installed PPU header now
  compiles on its own in C and C++17, both ABIs, under
  `-Wall -Wextra -Werror`: the `CELL_GCM_DEBUG_LEVEL*` and
  `CELL_GCM_ZCULL_Z24S8` redefinitions, unused locals in
  `<cell/gcm/gcm_cg_bridge.h>`, `register` in `<ppu-asm.h>` under C++17,
  pointer-size casts in the syscall wrappers, and missing includes in
  `<cell/dbgfont.h>` and `<cell/sail/player.h>` are fixed.
- **`<sys/prx.h>` and `<lv2/prx.h>` could not be included together**, and no
  ILP32 program could include `<sys/prx.h>`.  Each now has its own guard and
  includes the other; `sysPrxUserPchar` is the type name, with
  `sysPrxUser_pchar` kept as an alias.
- **SPU `<cell/atomic.h>` failed to compile in C++** in the lock-line and
  conditional-store operations.
- **SPU C++ vector math failed with "simdmath.h: No such file"**, and its
  load/store helpers lacked `<stdint.h>`.
- **SPU samples failed with "sdk_version.h: No such file".**
- **`rsx-cg-compiler` looped until out of memory on an unknown type name**; it
  now reports the type and stops.  `texobj1D`, `texobj2D`, `texobj3D`,
  `texobjCUBE` and `texobjRECT` are accepted as the matching sampler types.
- **`rsx-cg-compiler` failed to build with GCC 12** (missing `<cstddef>`).
- **C SPU images built with `ps3_add_spu_image` warned about `-fno-rtti`**,
  failing `-Werror` builds; it is now passed to C++ sources only.
- **The SPU assembler turned `nop 127` into 128 bytes of padding** instead
  of one 4-byte instruction, inflating compiler-generated SPU code and
  failing to assemble some code with an out-of-range branch hint.  Bare
  `nop` is now always the instruction; `.nop N` keeps its padding meaning
  (SPU binutils patch 0004).  Rebuild SPU objects and libraries to get the
  smaller code.
- **C++ code that included the vectormath headers and then used a
  `vector bool` type failed to compile** ("two or more data types in
  declaration"), in every language mode; the headers no longer undefine
  the AltiVec `bool` keyword.

### Known issues

- `CELL_SPURS_PPU_SYM` compiles, but the SDK's SPU embedding paths
  (`ps3_add_spu_image`, `bin2s`, `spu-elf-to-ppu-obj`) do not yet carry its
  relocation into the PPU object, so the word reads an unresolved address.
- The PPU compiler miscounts 32-bit inequality tests that are counted in a
  loop against a constant with its top bit set, for example
  `bad += (x != 0xff102030u)` or `if (x != 0xff102030u) bad++;`, at `-O1` and
  above in both ABIs, for signed and unsigned values: equal values can be
  counted as different.  A single comparison used directly, such as
  `return x != K;`, is compiled correctly.  Until the fix, declare such a
  counter `volatile`, which keeps the comparison 32-bit.
- `libsimdmath` is installed for ILP32 only; `-mlp64` programs that call the
  `<simdmath.h>` functions do not link.

## [v0.15.0] — 2026-09-25

### Changed

- **C/C++ ABI break: rebuild everything built with an earlier PS3DK.**  Under
  ILP32, the default PPU ABI, the fundamental types now match the platform
  SDK:
  - `<stdint.h>` `int32_t`/`uint32_t` (and the `least32` types) change from
    `long`/`unsigned long` to `int`/`unsigned int` (GCC patch 0040).  C++
    mangling changes: `void h(uint32_t)` was `_Z1hm`, now `_Z1hj`.  `%u`
    matches `uint32_t`; newlib's `PRI*32` macros follow.
  - `wchar_t` changes from 32-bit `long` to 16-bit `unsigned short`, so
    `L""` literals are UTF-16, and `wint_t` from `unsigned int` to `int`
    (GCC patch 0041).  LP64 keeps its 32-bit `wchar_t`.
  - `__CHAR32_TYPE__` (`char32_t`) changes from `unsigned long` to
    `unsigned int`, following `uint_least32_t`.
  - LR and the EH data registers are saved as 64-bit values (see Fixed);
    the unwinder cannot step through frames built by an older toolchain.

  Every C and C++ object, library and portlib built with an older PS3DK must
  be rebuilt; mixing is not supported.  `tests/regression/abi-types` pins the
  type choices in both ABIs.
- **PSL1GHT import libraries are nidgen stub archives under reference
  names.**  `libaudio`, `libcamera`, `libgem`, `libhttputil`, `liblv2dbg`,
  `libnetctl`, `libssl`, `libsysmodule`, `libvdec`, `libresc`, `libsysfs`,
  `libhttp`, `libspurs`, `libfont` and `libfontFT` now come from the
  system-shaped stub archives.  Each PSL1GHT function name is an FNID alias
  of the reference export it called, and each PSL1GHT archive name is an alias
  of the `_stub` archive in both ABIs, so LP64 links no longer fall back to
  ILP32 PSL1GHT archives.  PSL1GHT's C wrappers are replaced by aliases or
  small shims (`spursAttributeInitialize`, the font wrappers, which now widen
  PRX-written 32-bit addresses correctly under LP64).  `libgem_stub` and
  `libvdec_stub` are built for the first time; `cellFsAccess` is added.
- **Every reference stub archive is installed under its reference name.**
  `libcrashdump_stub`, `libkey2char_stub`, `libsysutil_game_stub` and
  `libsysutil_game_exec_stub` replace `libsys_crashdump_stub`,
  `libcellKey2char_stub`, `libcellGame_stub` and `libcellGameExec_stub`,
  which remain as aliases.  21 archives are new: `daisy`, `dbg_libio`,
  `freetype`, `freetypeTT`, `gcm_gpad`, `medi`, `prof`, `spudll`,
  `usbpspcm`, and the `sysutil` `cross_controller`, `licensearea`, `photo`,
  `photo_decode`, `photo_export`, `photo_import`, `print`, `rec`,
  `remoteplay`, `sysconf_ext`, `video_export` and `video_upload` libraries.
  `-lm_stub` links the toolchain `libm` and `-lstdc++_stub` resolves to an
  empty archive; the C maths and C++ runtimes stay the toolchain's own rather
  than importing the system's.
- **`libjpgdec` and `libpngdec` are stub archives under reference names.**
  PSL1GHT's `jpgDec*`/`pngDec*` names are FNID aliases of the `cellJpgDec*`/
  `cellPngDec*` exports, and `jpgLoadFromFile`, `jpgLoadFromBuffer`,
  `pngLoadFromFile` and `pngLoadFromBuffer` are reimplemented over them.
  `libjpgdec.a` and `libpngdec.a` are aliases of `libjpgdec_stub.a` and
  `libpngdec_stub.a` in both ABIs.
- **`libnet` is SDK-owned.**  The BSD socket calls in `librt` are Lv-2
  syscalls; select/poll sets, timeouts, message layouts, network errors and
  resolver results are translated explicitly in both ABIs, and the BSD names
  stay weak so an application can override them.  PSL1GHT's `net*` names keep
  their behaviour, including `netInitialize` loading the network module and
  being idempotent, and `h_errno` stays a real symbol.  `libnet.a` is an alias
  of `libnet_stub.a` in both ABIs.  New headers: `<poll.h>`, `<sys/poll.h>`,
  `<sys/select.h>` and `<net/{net,netdb,errno,poll,select}.h>`.
- **Process exit.**  `_exit` and `abort` no longer run normal finalization;
  `_fini` is registered with `atexit` and runs only on return from `main` or
  `exit`.  The heap arena is no longer released at `.fini`, since other PPU
  threads may still use it; Lv-2 reclaims it at process teardown.
- **RPCS3 regression harness.**  Every emulator launch first checks for a
  running `rpcs3.exe` and aborts if one exists; `rpcs3-release.ps1` refuses,
  without `-Force`, to release a lock it does not own.

### Added

- **Configurable heap size.**  `PS3TC_HEAP_SIZE(bytes)` from
  `<sys/heap_config.h>` (also pulled in by `<sys/process.h>`) replaces the
  fixed 64 MiB `malloc` arena; the size rounds up to 1 MiB.  An invalid or
  unsatisfiable request prints one TTY line and exits 1 before `main`; the
  first refused `sbrk` prints one diagnostic line.  A definition in a static
  archive needs `-Wl,-u,__ps3tc_heap_config_anchor`.  See
  `docs/abi/newlib-heap.md`.
- **`samples/font/hello-ppu-font-render`.**  Draws a line with the system font
  through `cellFont` and one through PSL1GHT's `font*` names, checks the ink of
  each in the guest, and fails on any glyph, layout or flip error.
- **`CellFontLibraryConfigFT_initialize`** in `<cell/font/libfontFT.h>`.
- **Regression probes** `tests/regression/cxx-eh` (throw/catch in a static
  constructor, typed catch, RAII unwinding with rethrow, per-thread exception
  state) and `tests/regression/abi-types`, both ABIs.

### Fixed

- **C++ exceptions were never caught in ILP32.**  The unwinder reads the link
  register as 8 bytes, but ILP32 code saved it with a 4-byte `stw`; the wrong
  return address this produced was measured on RPCS3, and a throw terminated.
  The EH data registers r3-r6 were likewise reloaded with 4-byte `lwz`, an
  inference from the disassembly (their values on handler entry were not
  captured).  GCC patch 0037 saves and restores the link register and r3-r6
  as 64-bit values, as the platform ABI does for the link register;
  the `.init`/`.fini` CRT frames match.  Exceptions still do not propagate
  across PRX import calls.
- **C++ exception state was shared by every PPU thread.**
  `std::current_exception` and `std::uncaught_exceptions` saw other threads'
  exceptions.  GCC patch 0038 makes libsupc++'s exception globals
  thread-local.
- **`-mlp64` links took the ILP32 SDK archives.**  The link spec searched only
  `$PS3DK/ppu/lib`, so plain `-mlp64` links (and CMake targets opting into
  `-mlp64` under the ILP32 toolchain file) got ILP32 `liblv2`, `liblv2_stub`
  and `libc_stub`.  GCC patch 0039 searches `$PS3DK/ppu/lib/lp64` first.
- **`ps3_add_self` omitted `sprxlinker --lp64` for per-target `-mlp64`.**
  Only whole-LP64 projects got it, leaving import call sites without their
  TOC restore.
- **`cellFontInit` and `cellFontInitLibraryFreeType` could not link.**
  `cellFontGetStubRevisionFlags` and `cellFontFTGetStubRevisionFlags` were
  declared and called but defined nowhere; they are now defined.
- **`-lfont_stub` and `-lfontFT_stub` did not resolve.**  The archives were
  installed as `libcellFont_stub.a` and `libcellFontFT_stub.a`; they are now
  `libfont_stub.a` and `libfontFT_stub.a`, with the old names and PSL1GHT's
  `libfont.a`/`libfontFT.a` as aliases.
- **`lv2syscall*` redefinition errors.**  Including `<sys/process.h>` together
  with legacy PSL1GHT headers that pull in `<ppu-lv2.h>` gave 16 macro
  redefinitions under `-Werror`.  The SDK now ships `<ppu-lv2.h>` as a shim
  over `<sys/lv2_syscall.h>`.
- **Linux host tools lacked `pkg`**, so samples using `ps3_add_pkg` could not
  configure.  Source installs and the Linux release tarball now ship it.
- **`build-all-samples.sh` stopped at `libmixer`** before building any sample;
  it now refreshes the SDK with `build-sdk.sh`.
- **Renaming a stub archive broke an existing build tree**; each library's
  output directory is cleared before generation.

### Known issues

- Kernel-toolchain (`powerpc64-ps3-kernel-elf`) output crashes on devkit
  hardware (an lv2 build); cause not yet investigated.  The application
  toolchain (`powerpc64-ps3-elf`) was not assessed by this report.
- The PPU C++ runtime is still built `--enable-threads=single`: no
  `std::thread`/`std::mutex`, non-atomic `shared_ptr` counts, unguarded
  function-local static initialization, and a no-op mutex on the exception
  emergency pool.
- `-Os` ILP32 code with out-of-line GPR saves fails to assemble.
- The PPU `libjpgdec`/`libpngdec` legacy loaders and the pointer-bearing
  firmware decoder structures are not validated under `-mlp64`.
- On RPCS3 for Windows, `SO_RCVTIMEO`/`SO_SNDTIMEO` read back in milliseconds
  in the seconds field, `getsockopt(SO_TYPE)` fails with `EINVAL`, and
  `recv(MSG_WAITALL)` fails with `EOPNOTSUPP`; these are emulator limitations.
  `recvmsg`, DNS resolution and `sys_net_get_sockinfo` are not tested at run
  time.

## [v0.14.0] — 2026-09-24

### Fixed

- **GCM FIFO wrap lost commands.**  The wrap callback `cellGcmInit` installs
  wrote the tail JUMP, set `PUT = begin` and waited for `GET == begin`.  When
  the application had not flushed since the ring last wrapped, `PUT` and `GET`
  both already sat at begin - the idle state - so the wait returned at once and
  a whole lap of commands was overwritten before the GPU fetched it.  A flushed
  lap the GPU had not yet started was lost the same way.  The wrap is now two
  phases: publish the lap up to the JUMP and wait for `GET` to reach it, then
  release the JUMP and wait for `GET` to park at begin.  The waits stay
  unbounded, because a failing return makes the reserve drop the packet
  silently; a reserve larger than the whole ring, which used to be written past
  its end, now halts.  Host model test `tests/sdk/fifo-wrap-protocol-test.sh`
  runs the protocol against a simulated fetcher, with the old protocol as its
  failing control.  On RPCS3, in one scene linked against an isolated overlay
  of this fix, a run that faulted after about 21 s ran about 410 s through at
  least 60 wraps (the log capped at 60).  `docs/known-issues.md` had called the old wrap
  correct; that entry is corrected.
- **A render target's type took the texture-filter enum.**
  `sf.type = GCM_TEXTURE_LINEAR` (value 2) told the RSX the render target was
  swizzled.  RPCS3 tolerates the contradiction; a real PS3 hung on a black
  screen at the first flip.  Surfaces now take `GCM_SURFACE_TYPE_LINEAR` /
  `_SWIZZLE`, verified on a CECH-3001B.
- **PRX import headers carried the function count in the attributes field.**
  `nidgen` now emits the default import attributes (`0x0009`) at offset 4 and
  the function count at offset 6, in both ABIs.
- **`std::filesystem` did not link.**  `directory_iterator` and friends pulled
  in `openat`, `fdopendir`, `unlinkat`, `fchmodat`, `symlink`, `readlink`,
  `fchmod` and `pathconf`, none of which the libc defines.  GCC 12's feature
  checks can be compile-only (`gcc_no_link=yes`), and newlib declares all of
  them, so they came out enabled; with `--with-newlib` our crossconfig patch
  never ran.  GCC patch 0036 turns the
  seven unsupported facilities off, so libstdc++ uses path-based fallbacks
  onto calls Lv-2 has, and reports symlinks as `errc::function_not_supported`
  through the `error_code`.  `librt` gains a real `pathconf` (Lv-2 limits,
  pathname lookup, relative paths resolved against `getcwd`, because Lv-2
  `stat` rejects relative paths).  On RPCS3 the filesystem probe passes in
  ILP32 and LP64, built against an isolated rebuilt libstdc++ and `librt` plus
  the patched `remove` object; the full release toolchain build is this
  release's own run.  LP64 images need `sprxlinker --lp64`, which
  `ps3_add_self` already passes.
- **`remove()` never removed a directory.**  newlib's `remove` is unlink-only
  and Lv-2 unlink refuses directories (`EISDIR`).  Newlib patch 0016 falls back
  to `rmdir` on `EISDIR`, on the caller's reent; `ENOTEMPTY` and every other
  error are preserved.  `std::filesystem::remove` inherits the fix.
- **`pkg` truncated long paths and reported success on failure.**  Windows
  paths were stored in 260-byte tables and silently cut to 259 characters, and
  a payload file that could not be opened printed `Cannot open` but still exited
  0 with no package.  Paths are now allocated per entry with no file-count cap,
  Windows uses the wide APIs with extended-length paths, and a payload that
  cannot be opened or stat'ed, or an output write, flush or close failure,
  exits 1 and removes the partial package.  Ordinary packages are
  byte-identical to before.  `tests/sdk/pkg-test.sh` builds `pkg` under
  ASan/UBSan when the compiler supports them.
- **`<sys/lv2_types.h>` shifted a 32-bit value by 32.**  `lv2_ea32_pack`
  checked a pointer's upper half with `(u >> 32)`; with ILP32's 32-bit
  `uintptr_t` that is undefined behaviour, a warning in every unit including the
  header (`<cell/gcm.h>` pulls it in) and an error under
  `-Werror=shift-count-overflow`.  The check now shifts a `uint64_t`, and the
  header's prose describes both data models.  `tests/sdk/lv2-ea32-test.sh`
  covers C11/C++17, ILP32/LP64 and debug/release.
- **The RPCS3 regression harness aborted on an empty TTY log**, losing the
  verdict of any program that died before printing; such a row is now recorded
  as a failure.

### Added

- **`ps3_add_self(... OUTPUT_DIRECTORY dir)` and `PS3_SELF_OUTPUT_DIRECTORY`.**
  The `.elf`, `.self` and `.fake.self` (and `ps3_add_pkg`'s packages) can be
  written outside the source tree; a relative directory resolves under the build
  directory.  The default is unchanged: next to the sample's `CMakeLists.txt`.

### Changed

- **Documentation.**  `hello-spu-job` no longer claims the MEMORY_SIZE
  dispatcher gate still fires (the sample has run end-to-end since the BINARY2
  descriptor fix).  `docs/coverage.md` is regenerated: 4092 of 4796 reference
  SPRX exports (85.3%), up from a stale 72%.  `docs/known-issues.md` records
  PSGL as shipped, naming what is still stubbed (CgFX, the runtime Cg compiler,
  `cgCombinePrograms`, the hardware cursor).

### Known issues

- The active GCM FIFO ring is still the firmware's initial ~28 KB segment
  whatever `cmdSize` `cellGcmInit` receives; with the wrap fixed this costs
  drains, not correctness.

## [v0.13.0] — 2026-09-09

Minor release, driven by an external bug report.  It describes what is on
`main`; the shader-compiler work still on `cg-compiler-dev` is not in it.  The
shader compiler remains under active development — everything listed below
describes cases that are now supported, not complete Cg or standard-library
coverage.

The report is worth reading before the list.  Before this fix,
`<rsx/gcm_sys.h>` declared 75 `gcm*` functions, but 28 lacked definitions in
the installed libraries.  For 27, the canonical `cellGcm*` firmware stub
existed and only the legacy-name shim was missing.  `<cell/gcm.h>`'s inlines
forward to those names, so calling one compiled clean and failed at link,
naming the `gcm*` spelling the caller never typed.  That is the shape worth
naming: nothing in the build ever compared the header against the archive, so
a declaration with nothing behind it was indistinguishable from a working API
until somebody called it.  A guard now makes that comparison.  The
investigation also exposed missing LP64 flags in the five wrapper builds
merged into the stub archives.

### Added

- **The 27 missing `gcm*` definitions.**  `gcmInitDefaultFifoMode`,
  `gcmGetOffsetTable`, `gcmGetTileInfo`, `gcmGetZcullInfo`, `gcmGetDisplayInfo`,
  `gcmSetTile`, `gcmSetZcull`, the tile and zcull unbinds, the report and
  timestamp getters, the report and notify address getters, and the IO-map
  reservation pair.  Each already had its `cellGcm*` firmware stub; only the
  legacy-name shim was missing.  The six that return a pointer declare the
  stub's result as a 32-bit effective address and convert it to a native
  pointer, and `gcmGetOffsetTable` receives the firmware's two 32-bit EAs into
  a fixed-width local and expands them field by field — the caller's structure
  is 16 bytes under `-mlp64` where the firmware writes 8.

  The 28th, `gcmSetUserCommand`, is deliberately still undefined and is an
  explicit, documented exception in the coverage guard.  Our header declares it
  taking a callback pointer; the system headers and RPCS3 both implement
  `cellGcmSetUserCommand` as a command-buffer emitter taking `(context, cause)`.
  Leaving it unlinkable is better than guessing which contract is real.
- **`tests/sdk/gcm-legacy-symbol-coverage-test.sh`.**  It fails when the header
  declares a `gcm*` no source defines, when a declared name does not resolve as
  an *external* symbol in an installed archive, when the ABI flag stops
  reaching any of the five merged-object builds, or when the GCM wrapper
  object reports the wrong pointer width for its ABI.  CI runs the source and
  build-plumbing halves; `build-cell-stub-archives.sh` runs the archive halves
  against the tree it has just installed, and the guard can be pointed at any
  installed prefix by hand.  It carries self-tests: a removed definition and a
  definition demoted to a bare prototype must both be rejected, because a
  coverage check that cannot fail proves nothing.
- **`samples/gcm/hello-ppu-cellgcm-sysinfo`.**  It calls all 27 restored
  functions and makes 12 value checks across them — the display info must
  report the mode the sample just configured, `cellGcmSetFlipStatus` must
  round-trip through its getter, `cellGcmGetReportDataAddress` must stride by
  exactly one report, `cellGcmGetLastFlipTime` must advance across real flips.
  Calls whose results it cannot predict are made and logged but explicitly not
  counted, and the verdict requires all 12 checks to have *run*, so an early
  exit cannot read as a pass.
- **More of the general fragment path's standard library**: `asin`, `acos`,
  `atan`, `atan2`, `smoothstep`, `tan`, `cross`, `faceforward`, `log10`, and
  the `exp`/`exp2`/`log`/`log2` family.  `ddx` and `ddy` cover `float` and
  `float2`; wider derivatives and the vertex profile are still refused.  Direct
  `sqrt` lowers to a single native root rather than a reciprocal of a
  reciprocal square root.  A divide by a dynamic scalar denominator uses `DIVR`
  with scalar or vector numerators; literal reciprocals and constant divisors
  keep their existing folds, and a vector denominator still lowers to per-lane
  reciprocal and multiply.
- **Control flow on the general path.**  Supported forward-only branches
  flatten; join arms that are not provably finite lower to predicated selects
  rather than blends; a guarded `discard` reaches the ucode as `KIL` with its
  path condition as the guard.  Static loops unroll, including negative-step
  ones.  Shapes that are not supported — including a loop still standing after
  unrolling — produce a diagnostic instead of a quiet miscompile.
- **Fragment container metadata the SDK was not carrying.**  A declared
  half-precision `COLOR0` selects H0 through `outputFromH0`, and a half output
  composed in a way that would alias a temporary in R0 is refused rather than
  bound wrongly.  Depth exports through `R1.z` with replacement enabled.
  `TEXCOORD8` and `TEXCOORD9` carry the mask bits the established compiler emits.
- **Wider shader-differential coverage.**  The rig compares every declared
  fragment output including `COLOR1..3` and depth, though MRT and depth
  verdicts stay withheld until their proving controls pass — the gates exist
  and are closed by default, which is not the same as a run having passed
  them.  Vertex programs can be judged on rendered pixels, and a fragment row
  can name its own vertex program.  Automatic binding supplies `sampler2D`
  inputs and float or half scalar and vector fragment uniforms; a type it does
  not support is reported rather than silently left unbound.
- **CI enforces its own test inventory.**  Every tracked `*-test.sh` and
  `*-test.ps1`, and the inventory check itself, must be invoked by a workflow
  or carry a documented exclusion.

### Fixed

- **The five wrapper builds merged into the stub archives were compiled
  without the LP64 flag.**  `build-cell-stub-archives.sh` builds the GCM, IO,
  USB, C-stub and Fiber-stub wrapper objects once per ABI and passed `-mlp64`
  as `CFLAGS` in the environment, which a `CFLAGS :=` assignment in a makefile
  overrides.
  All six resulting objects came out byte-identical to their 32-bit twins while
  every generated object differed — though byte identity on its own does not
  establish a defect in each of them, and an ABI-independent object could
  legitimately be identical.  The GCM one was demonstrated directly: the
  released `gcmInitBody` writes the caller's context pointer with a four-byte
  store into an eight-byte LP64 slot.  The flag now travels as `ABI_CFLAGS`,
  which each makefile folds in explicitly.  Because an object's ELF class and
  `e_flags` do not distinguish the two ABIs, the guard reads the size of a
  `sizeof(void *)` witness array in the GCM wrapper object rather than trying
  to infer the ABI from the container.
- **`rsxInlineTransfer` rebinds the 2D DMA destination per transfer**, so a
  local-to-main blit can no longer leave a later transfer pointing at the
  wrong destination.
- **The fragment-program control word forwards the container's `depthReplace`**
  and uses the established compiler's half-output bind bits rather than PSL1GHT's `0x0e`,
  both through one shared builder with one set of callers.
- **Fragment register allocation follows liveness.**  An ordinary preferred
  register yields to a live occupant; an *output* pin does not, because the
  register the hardware reads as that output is a contract rather than a
  preference — a conflicting allocation is refused by name instead of quietly
  computing the right colour into a register nothing reads.  The register bank
  is numbered from what is live rather than from how much the program defines.
- **A family of incorrect-code-generation and missing-validation defects**:
  two different varyings riding in one fragment instruction, which
  the hardware cannot do because it has one input selector; a per-lane write
  from a vector reading lane 0 instead of its own lane; a scalar literal
  reading the constant block instead of broadcasting; file-scope globals and
  function values sharing value ids; a matrix row index unbounded by the rows
  the matrix owns; repeated stores to one output losing program order.  A
  vertex instruction needing two distinct input registers is now refused;
  materialising one of them in a temporary is follow-up work, not something
  this release does.
- **Diagnostics where the compiler used to continue quietly**: an ambiguous
  `normalize` binding, previously resolved by hash order; unknown vertex
  opcodes; out-of-range vector subscripts; live bitwise operations at profile
  lowering.  The retired shape matcher additionally refuses a `discard` under
  an enclosing guard, an output stored more than once, and work feeding an
  output it would otherwise have omitted.

### Changed

- **The general lowering path is the default**, and the naming follows it.
  `--general-lowering` is accepted and ignored for compatibility and will be
  removed after one release; the NV40 shape matcher that used to be the default
  is retired behind `--legacy-lowering` and kept for comparison.
- **`lowerFragmentProgram` is being decomposed**, moving shape types, matchers
  and helpers into named units behind a read-only view of the shape context,
  with no intended change to emitted bytes.
- **`rsx-cg-compiler` builds under MSVC**, alongside the existing GCC and MinGW
  hosts.  This is the compiler specifically, not a claim about every host tool.
- **Release publishing checks CI for the tagged commit** rather than for the
  latest commit on main, since main can move underneath a tag.  An explicit
  `[ci-override: reason]` marker in the annotated tag message bypasses the
  gate, warning and recording the reason; a malformed marker leaves the gate
  enforced rather than buying a free pass.

## [v0.12.65] — 2026-09-01

Patch release.  Supersedes the v0.12.43, v0.12.46 and v0.12.54 tags, none of
which built; everything attributed to them ships here for the first time.

The three failures were separate one-line defects, and each hid the next: the
dependency fetch aborted before the toolchain step could run, that step's
quoting fault aborted before the portlibs stage could run, and the portlibs
stage then failed on the *same* wrong-content-download defect that had already
been fixed one script over — six recipes each carried their own copy of it.
That last one is the entry worth reading: fixing an instance and not grepping
the tree for the pattern is what turned one defect into two failed releases.

Alongside them: a crash in the packaging tool found by the first external
consumer, and a family of compiler defects that all shared one shape — the code
continued quietly where it should have refused.  The shader compiler's
experimental lowering path now accepts *less* than it did in places, because
much of what it accepted before was silently wrong, and rather more elsewhere:
it compiles every tracked shader the default path compiles, which it did not
before.

### Fixed

- **A dependency mirror answering 200 with the wrong bytes no longer poisons
  any portlibs recipe.**  All six carried their own copy of a fetch loop that
  ended on the first HTTP 200 regardless of content, so a host serving an HTML
  page under a tarball's name stopped the search with two working mirrors —
  including the release-tagged one — sitting untried below it.  Verification now
  happens per URL and lives once, in the script that sources every recipe, so
  six copies cannot drift apart.  Cached files are verified rather than trusted
  on existence, and resume-on-partial is gone with them.
- **The experimental lowering path compiles everything the default path
  compiles.**  Two shaders (a `refract` and a struct-input vertex program) were
  refused by the general path while the default path handled them, so it was
  not the superset it was assumed to be.  Both close here; `refract` also now
  refuses the vector widths its lowering does not implement, rather than
  emitting a program with an uninitialised output lane.
- **Fragment containers declare their parameters.**  51 of 74 general-path
  containers carried unresolved type or resource fields — placeholder inputs,
  missing output semantics — where the reference had none.  A host binding
  parameters by name tolerated this, which is why nothing caught it; a host
  binding by semantic would not have.  Now at parity.
- **The Windows toolchain build no longer fails when the compiler is invoked
  through a launcher.**  The native `make_sprx` build ran `"${CC:-...}"` quoted
  as a single word, but the release jobs export `CC="ccache gcc"`, so the shell
  searched for a program literally named `ccache gcc` and exited 127.  `CC` is a
  command *line*, not a command *name*, and is now split into an argv array.
  The bug could not reproduce locally at all: it requires `CC` to contain a
  space, and locally the fallback expands to a bare `gcc`.
- **A dependency mirror answering 200 with the wrong bytes no longer poisons
  the fetch.**  zlib.net rotated 1.3.1 off its top-level path and served a
  355-byte page under the tarball's name; the download "succeeded", and the two
  mirrors behind it — both holding the correct file — were never tried, because
  verification ran after the whole chain rather than inside it.  Each mirror's
  bytes are now checked as it is fetched, a cached file is verified rather than
  trusted on existence, and release-tagged mirrors are tried first because a
  tagged artifact does not move.  The pin itself was correct throughout and is
  what caught the substitution.
- **Release stamping covers `Cargo.lock`, and no longer needs a hand-edit.**
  `sync-versions.sh` rewrote only `tools/Cargo.toml`, while `tools/Cargo.lock`
  repeats the workspace version once per member — a stale one makes
  `cargo build --locked` disagree with the manifest, and it was stamped by hand
  at each of the last two cuts.  The script now stamps both, and takes an
  explicit `--version` because at a release cut the tag does not exist yet, so
  the version cannot be derived from it.  Lock entries are matched by package
  name read from each member's own manifest — never by "entries that look like
  our version", since third-party crates sit at versions that collide with ours
  (`linux-raw-sys` 0.12.1, `parking_lot` 0.12.5) — and the stamp refuses if any
  member is missing rather than leaving it silently unstamped.
- **The angle-stdlib test fixtures read real inputs.**  They declared their
  input as a semantic-annotated *local*, which binds nothing — the established
  compiler warns "might be used before being initialized" and emits an empty
  attribute mask for the same source.  The fixtures only passed because an
  unresolvable operand used to become vertex attribute zero, so the test was
  exercising `radians`/`degrees` on garbage.

- **`pkg` crashed on any tree more than three directories deep.**  The
  directory walker held two ~520 KB tables *per recursion level* on the stack;
  against mingw's 2 MB reserve the fourth level exhausted it and the tool died
  with `STATUS_STACK_OVERFLOW` before writing anything.  The tables are now
  heap-allocated in both the Windows and POSIX walkers.  Reported with a
  minimal repro by a downstream project whose assets were three levels deep;
  our own 70-package sweep never caught it because our layouts are shallower.
- **Unknown characters no longer vanish in the lexer.**  `%` was never
  tokenised, and `tokenize()` silently dropped anything it did not recognise,
  so a modulo expression reached the parser as a malformed stream and the
  recovery path allocated without bound — 50 GB and climbing on a 62-line
  shader.  Unknown characters are now a hard, located diagnostic.  Note that
  `^`, `~` and single `&`/`|` are *valid Cg* the lexer does not yet implement,
  so shaders using them are now rejected rather than miscompiled; implementing
  them is tracked.
- **A dropped value no longer becomes vertex attribute zero.**  When the
  general lowering path could not resolve an operand it returned an empty
  source, which encodes as "read attribute 0" — so a shader computed against
  the wrong register with no diagnostic and no bit in its input mask.  23 of 27
  in-repo vertex shaders were affected.  `resolve()` now refuses and names the
  operand.
- **Unimplemented IR ops no longer emit the rest of the program.**  They
  pushed a diagnostic and returned while emission continued and exited 0, so a
  shader using `discard`, `sqrt`, `floor` or a comparison silently lost it.
- **`float4(vec3, scalar)` construction from a shader input** was dropped
  entirely, and the wider packed forms wrote the wrong lanes.  The supported
  shape now works; the others refuse.
- **A materialised fragment intermediate no longer clobbers its neighbour.**
  It was written with all lanes regardless of what the consumer needed, so one
  output channel overwrote another — found in pixels by the new readback row.

### Added

- **`radians()` / `degrees()`**, lowered to a single multiply, with constants
  that match the established compiler bit for bit.
- **A shader compile gate** (`scripts/shader-compile-check.py`) that compiles
  every checked-in shader and fails on any regression — and refuses to report
  a pass over an empty corpus.
- **Judged RPCS3 readback rows**: solid, interpolated, arithmetic, angle
  conversion, and a vertex-program geometry row that judges *which pixels are
  covered* against a PPU-computed projection.  These compare against values
  computed independently on the PPU, so they can say a shader is right rather
  than merely self-consistent.
- **A conditional warm-up pass** for the regression harness: a cold PPU cache
  can consume an entire row timeout before a guest instruction runs, which
  would surface as a mystery failure after any compiler change.

### Changed

- `make_sprx` is built natively as well as cross-built, from a single shared
  generator whose drift guards now count occurrences rather than testing for a
  string that was already present.
- The external shader corpus is fetched at pinned commits into an ignored
  directory, with the destination checked against git rather than against its
  name.


## [v0.12.21] — 2026-08-31

Patch release: the PPU toolchain no longer emits an `ld` diagnostic on every
link, an install from source produces a complete tree, and three places that
kept duplicate lists or mismatched promises now derive or state them once.

### Fixed

- **Every link emitted `ld: error in crtend.o(.eh_frame); no .eh_frame_hdr
  table will be created`.** `crtend.o` carried a real FDE *after* the
  `.eh_frame` zero terminator, which ld parses past unconditionally — so the
  diagnostic fired even for `int main(void){return 0;}`, on both multilibs.
  libgcc now builds the ps3 crtstuff with `-fno-asynchronous-unwind-tables`
  (patch `0035`), leaving `crtend.o`'s `.eh_frame` as the 4-byte terminator
  alone (was `0x40`) and `crtbegin.o`'s empty (was `0xa0`). Links are silent:
  0 bytes of stderr where there were 287. User-code unwind tables and C++
  exceptions are untouched — crtstuff's own functions merely lose entries
  that were never usable — and `hello-ppu-c++17` boots green.
  `scripts/check-release-tree.sh` now asserts the terminator-only shape, so a
  regressed toolchain fails the release gate instead of shipping.
- **`sdk/assets/ICON0.PNG` was never installed from source.** The artifact
  manifest promises it and `ps3_add_pkg()` resolves its default icon through
  it, but only the Windows packager ever wrote it: a from-source install
  refused to configure until someone hand-staged the file. `build-sdk.sh`
  installs both copies it owes — `PS3DEV/bin/ICON0.PNG` for PSL1GHT-era
  `ppu_rules` Makefiles and `PS3DK/sdk/assets/ICON0.PNG` for the manifest row
  and the `ps3_add_pkg()` default — and a missing source icon is now fatal at
  install time rather than silently producing an incomplete tree.
- **`list-rust-bins.sh` guessed an implicit binary's name from its directory.**
  Cargo names an implicit binary after `package.name`, which need not match
  the directory; the script would have reported a name the release staging
  never looks for. It now reads `name` from the `[package]` table
  specifically, and errors rather than guessing when a crate with
  `src/main.rs` declares none. No shipped crate is affected today — every
  member declares `[[bin]]` — this is the guard for the one that does not.

### Changed

- **The Rust host-tool binary list is derived, not repeated.** Three
  hand-maintained copies drifted; `scripts/list-rust-bins.sh` is now the
  single source the install and staging paths read.
- **The artifact manifest states the contract it is actually held to.**
  `host_bin` / `host_file` rows were labelled "package validation only" long
  after `release.yml` began enforcing them against the host-tools staging
  directory as well. The category table now names both validators and their
  different roots, and package-only data has its own category.
- **The cairo recipe no longer filters stderr.** The filter existed solely to
  hide the crtend diagnostic; with the respun toolchain the pthread probe
  passes unfiltered and reports `CAIRO_HAS_REAL_PTHREAD 1`, so the recipe now
  sees the configure output a human would.
- **`docs/sdk/pthreads.md`** drops the crtend caveat, which patch `0035`
  resolved.
- **`docs/VERSIONING.md` states the patch-number rule it always meant**: the
  patch number is the count of commits after the previous *minor* tag,
  measured at the tagged commit — not a per-release increment. `version.sh`'s
  running arithmetic is equivalent only while every patch tag obeys that rule,
  so `v0.12.1` (which should have been `v0.12.9`) had left every later number
  eight low; this release is cut at the true count and restores the invariant.

### Added

- **`samples/.../hostrepro.c`** — the host-side condition-variable repro that
  isolated the pthread behaviour, preserved as a note-test beside
  `hello-ppu-pthread` so the reasoning survives with the code.

## [v0.12.1] — 2026-08-30

Patch release: the SDK's own SFO editor replaces the adopted PSL1GHT
generator outright, host-tool installs are complete on both platforms, and
most graphical samples now build installable `.pkg` files.

### Changed

- **`sfo.exe` is now the SDK's own tool.** The Rust SFO editor takes over
  the `sfo` name (`sfo-editor` → `sfo`, `sfo-editor-gui` → `sfo-gui`) and
  the adopted C generator is no longer built or shipped. The CLI accepts
  the retired tool's exact command line (`--title` / `--appid`
  / `-f sfo.xml`, `-l`, `-t`) with byte-identical file output — verified
  on both hosts against the frozen golden fixture — so `ps3_add_pkg`,
  PSL1GHT-era Makefiles, and any script calling `sfo` keep working
  unchanged. `tools/sfo-pkg/sfo.c` stays in the repo solely to regenerate
  the editor's golden fixtures; never regenerate them from an installed
  `sfo.exe`.
- **README teaches the SFO tools**: inspect / validate / set / add /
  remove / flag surgery by registry name (`psvita_remote_play`, `hd_720`,
  …) from the CLI, and the GUI's absent-key "Add" flow for retail SFOs.
- **`.pkg` steps for the installable samples**: every `samples/gcm` and
  `samples/sysutil` target plus the PSL1GHT graphical/input ports now
  build `.pkg` / `.gnpdrm.pkg`, under frozen per-family title-id blocks
  (`GCMX#####`, `SYUT#####`, `PSLG#####`) and one uniform content-id tail
  (`PS3DKSAMPLES0000`) — existing installs are unaffected, since the PS3
  and RPCS3 key installs on the unchanged title-id portion.

### Fixed

- **From-source Linux installs were missing tools**:
  `install-host-tools.sh` installed four of the seven workspace binaries
  — `prx-gen` and the SFO tools never reached `$PS3DEV/bin`. The Linux
  release tools zip had the same gap (`prx-gen`, `spu-elf-to-ppu-obj`).
  Both lists now cover the full workspace, and the release smoke gate
  runs `--version` on all seven.
- **A missing default icon now fails loudly.** `sdk/assets/ICON0.PNG` —
  which every `ps3_add_pkg()` sample defaults to — gained manifest rows,
  and the packager hard-fails instead of silently skipping the copy.
- **`ps3_add_pkg` refuses an APPID that disagrees with the title-id
  inside CONTENTID** (a transposition otherwise ships a package that
  installs under one identity and announces another). Omitting APPID
  still derives it.

### Added

- **`docs/sdk/pthreads.md`**: the pthread shim reference — what it
  provides and the seven places its semantics deliberately diverge from
  hosted POSIX, plus the condition-variable debugging recipe.

### Known notes

- All 70 sample packages are verified to the byte level (headers,
  `PARAM.SFO` identity, unique title-ids) but an interactive installer
  run is unverified in this cut: RPCS3's non-interactive `--installpkg`
  parses the package fully and then idles awaiting its UI. A GUI or
  real-hardware install closes that gap.

## [v0.12.0] — 2026-08-30

Minor release: POSIX threads. Third-party libraries that probe for pthreads
now detect and use this SDK's threading automatically — no per-library
patches — backed by a pthread shim in `librt.a` over the Lv-2 primitives.

### Added

- **POSIX threads shim in `librt.a`**: `pthread_mutex_*`
  (normal + recursive, `trylock`, `timedlock`), `pthread_cond_*`,
  `pthread_once`, thread-specific data (`pthread_key_*`,
  `get/setspecific`), `pthread_create/join/detach/exit/self/equal`, thread
  and mutex/cond attributes, cleanup handlers, and `sched_yield` — all over
  the Lv-2 `sysMutex*` / `sysCond*` / `sys_ppu_thread_*` syscalls. Static
  initialisers (`PTHREAD_MUTEX_INITIALIZER`, `PTHREAD_COND_INITIALIZER`,
  `PTHREAD_ONCE_INIT`, `PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP`) work: an
  Lv-2 object id is not a compile-time constant, so they store a sentinel
  and the kernel object is created on first use.
- **`<pthread.h>` shadow header**: newlib gates the entire body of its
  `pthread.h` behind `_POSIX_THREADS`, which its `<sys/features.h>` defines
  only for RTEMS — on this target the header expanded to nothing. The SDK
  shadow enables it across an `#include_next` (and off again, so
  `struct sigevent` keeps one layout program-wide) and adds the mutex-type
  constants and `settype/gettype` declarations.
- **`libpthread.a`** (linker script, `INPUT(-lrt)`) on the compiler's
  default search path, so configure probes that hardcode `-lpthread` link
  with zero assistance.
- **Samples + regression rows**: `samples/lv2/hello-ppu-tls` (`TLS_OK`) and
  `samples/lv2/hello-ppu-pthread` (`PTHREAD_OK`); battery rows `tls` and
  `pthread-sync` — the battery is now four rows, all RPCS3-verified.
- **Release gate**: manifest rows for `pthread.h` / `libpthread.a` and
  `check-release-tree.sh` symbol assertions for the shim in both ABIs'
  `librt.a`.

### Fixed (release pipeline)

- **lp64 archives were never accounted**: the packager's two-sided check
  globbed only `ppu/lib/*.a`, so anything under `lp64/` could ship
  unpromised — or go missing while its ilp32 twin passed. The accounting
  now covers the `lp64` subdirectories and `lp64/librt.a` is required
  explicitly.

### Changed

- **portlibs build without `-fPIC`** (static archives never needed PIC, and
  `-fPIC` + `__thread` ICEs GCC 12.4 under ILP32) and with the SDK include
  directory (`-isystem`) visible to autoconf ports.
- **cairo** configures with `--enable-pthread=yes` and detects the shim's
  real pthread tier (`CAIRO_HAS_PTHREAD` + `CAIRO_HAS_REAL_PTHREAD`) with
  zero cairo patches; **pixman** builds on its native `TLS __thread` path.
  Both recipes hard-fail if their thread-detection probe ever regresses,
  and reconfigure stale build trees from clean.

### Fixed

- **cairo was compiled mutex-free** (`-DCAIRO_NO_MUTEX`) and **pixman's
  fast-path cache was an unguarded shared global** (`-DPIXMAN_NO_TLS`) —
  data races the moment two threads drew. Both band-aids are gone; cairo
  uses real pthread mutexes and pixman's cache is genuinely thread-local.

### Known issues

- `crtend.o` carries an FDE after its `.eh_frame` zero terminator,
  so every link emits one benign `ld` diagnostic; the cairo
  recipe filters exactly that line until the toolchain respin. POSIX
  divergences of the shim (trylock's `EDEADLK` fold, bind-at-first-wait
  condition variables, no cancellation, bounded thread/key tables) are
  documented and slated for `docs/sdk/pthreads.md`.

## [v0.11.11] — 2026-08-29

Patch release: every PRX container is now verified on RPCS3, the release
pipeline validates itself, and the SPRX path is guarded by the regression
battery.

### Added

- **PRX export round-trip**: `prx-gen exports` reads a built
  module's export table back to YAML; `nidgen entgen` renders a YAML into the
  `<sys/prx_module.h>` macros; `ps3_prx_export_roundtrip(<target>)` compares
  the two canonical forms as a build step and fails with both tables printed
  when they disagree. `nidgen`'s `Export` schema gains `kind:
  function|variable|tlsvar` (default `function`).
- **Paired module containers** (A4): `ps3_add_prx(... SIGN)` now emits both
  `<target>.sprx` (`make_sprx`, real-signed) and `<target>.fake.sprx`
  (`fself`), mirroring `ps3_add_self`'s `.self` + `.fake.self`; a `.self`
  loads the `.sprx`, a `.fake.self` loads the `.fake.sprx`.
- **Regression battery row `sprx-load`**: builds the shipped
  `hello-sprx-export` / `hello-sprx-import` pair (no copies) and asserts
  `PRX_IMPORT_OK` on RPCS3.
- **Release-tree gate** `scripts/check-release-tree.sh`, run by
  `package-windows-release.sh` as its last act: every manifest artefact
  present (aliases resolved), version stamps (`README.txt`, `VERSION`,
  `cell/sdk_version.h`) equal, `ON_TAG` for release cuts, required symbols
  present in both ABIs' archives, no symlinks.
- `release.yml` validates the staged Windows host tools from
  `cmake/ps3-required-artifacts.txt` instead of a frozen list.

### Fixed

- **Real-signed `.sprx` did not load** (`0x80011148`): `make_sprx` labelled
  the container `se_flags=7` while encrypting with the revision-1 key, and
  `prx-gen` wrote the program-header table past the last segment, which a
  SELF round trip drops. `make_sprx` is built from a relabelled copy of
  `make_self.c`; `lv2-prx.ld` reserves the `0x700000A4` program header and
  `prx-gen` fills it in place, keeping the table at `0x40` inside the first
  `PT_LOAD` (the layout system modules use).
- The packaging gate rejected every non-tag build (version suffix and
  `ON_TAG` compared unconditionally); `ON_TAG` is now required only with
  `--require-on-tag`, which packaging passes for clean `vX.Y.Z` versions.

### Changed

- Docs: `docs/design/sprx-generation.md` records the signing routes and the
  verified outcomes; `docs/design/shader-compiler-conformance.md` (design
  for testing `rsx-cg-compiler` against the PSL1GHT #170 feature set).

### Known limitations

- Real-signed `.sprx` is verified on RPCS3 only; hardware acceptance
  untested.
- The battery asserts `.fake.sprx`; the `.prx` (raw `.elf` boot) and real
  `.sprx` (`.self` boot) rows need a per-row boot artefact (follow-up).
- Everything listed under v0.11.0's known limitations still applies.

## [v0.11.15] — 2026-08-29

Patch release: every PRX container is now verified on RPCS3, the release
pipeline validates itself, and the SPRX path is guarded by the regression
battery.

### Added

- **PRX export round-trip**: `prx-gen exports` reads a built
  module's export table back to YAML; `nidgen entgen` renders a YAML into the
  `<sys/prx_module.h>` macros; `ps3_prx_export_roundtrip(<target>)` compares
  the two canonical forms as a build step and fails with both tables printed
  when they disagree. `nidgen`'s `Export` schema gains `kind:
  function|variable|tlsvar` (default `function`).
- **Paired module containers** (A4): `ps3_add_prx(... SIGN)` now emits both
  `<target>.sprx` (`make_sprx`, real-signed) and `<target>.fake.sprx`
  (`fself`), mirroring `ps3_add_self`'s `.self` + `.fake.self`; a `.self`
  loads the `.sprx`, a `.fake.self` loads the `.fake.sprx`.
- **Regression battery row `sprx-load`**: builds the shipped
  `hello-sprx-export` / `hello-sprx-import` pair (no copies) and asserts
  `PRX_IMPORT_OK` on RPCS3.
- **Release-tree gate** `scripts/check-release-tree.sh`, run by
  `package-windows-release.sh` as its last act: every manifest artefact
  present (aliases resolved), version stamps (`README.txt`, `VERSION`,
  `cell/sdk_version.h`) equal, `ON_TAG` for release cuts, required symbols
  present in both ABIs' archives, no symlinks.
- `release.yml` validates the staged Windows host tools from
  `cmake/ps3-required-artifacts.txt` instead of a frozen list.

- **portlibs now build and ship**: `pixman`, `freetype`, `cairo` and `libzip`
  join `zlib` and `libpng`. Their recipes were added after the last green CI
  run and had never completed; four of these libraries have not shipped before.

### Fixed

- **Real-signed `.sprx` did not load** (`0x80011148`): `make_sprx` labelled
  the container `se_flags=7` while encrypting with the revision-1 key, and
  `prx-gen` wrote the program-header table past the last segment, which a
  SELF round trip drops. `make_sprx` is built from a relabelled copy of
  `make_self.c`; `lv2-prx.ld` reserves the `0x700000A4` program header and
  `prx-gen` fills it in place, keeping the table at `0x40` inside the first
  `PT_LOAD` (the layout system modules use).
- The packaging gate rejected every non-tag build (version suffix and
  `ON_TAG` compared unconditionally); `ON_TAG` is now required only with
  `--require-on-tag`, which packaging passes for clean `vX.Y.Z` versions.

### Changed

- Docs: `docs/design/sprx-generation.md` records the signing routes and the
  verified outcomes; `docs/design/shader-compiler-conformance.md` (design
  for testing `rsx-cg-compiler` against the PSL1GHT #170 feature set).

### Known limitations

- `cairo` and `pixman` are built without threading support
  (`CAIRO_NO_MUTEX=1`, `PIXMAN_NO_TLS`): safe for single-threaded use, which is
  all the bundled samples need, but do not call them from two threads.

- Real-signed `.sprx` is verified on RPCS3 only; hardware acceptance
  untested.
- The battery asserts `.fake.sprx`; the `.prx` (raw `.elf` boot) and real
  `.sprx` (`.self` boot) rows need a per-row boot artefact (follow-up).
- Everything listed under v0.11.0's known limitations still applies.

- Known behaviour (unchanged, now documented): `sb.st_mtime` / `st_atime` / `st_ctime` do not compile against the PS3DK `<sys/stat.h>` — the wrapper removes newlib's convenience macros so those names can be struct members (`CellFsStat`, `sysFSStat`). Use `sb.st_mtim.tv_sec` etc. Ports needing the shortcut are patched (libzip).

### Build pipeline (from-source and CI) — nine latent breaks fixed

The `build-toolchain-windows` release job had not completed since 2026-05-30; a fresh-prefix replay found and fixed, in order: PSL1GHT compat patches 0014/0017/0018 now guard their `cell/*.h` includes and wrappers with `__has_include`, so PSL1GHT's own libresc/libsysutil build (they had not since 2026-06-28); `build-psl1ght.sh` resets the vendored tree before applying the series and fails on a rejected hunk (it used to warn and continue); obsolete patch 0005 dropped; PSL1GHT pinned to `f649a08` in `bootstrap.sh` (it cloned master-of-the-day); `build-runtime-lv2.sh` installs the SDK headers before building librt; portlibs: pixman built with `PIXMAN_NO_TLS` (works around an ILP32 `-fPIC` TLS ICE in our GCC — tracked separately), cairo with `CAIRO_NO_MUTEX=1` and library-only, libzip with the `st_mtim.tv_sec` patch and its CMake feature probes pre-seeded (the toolchain file's STATIC_LIBRARY probe mode answers yes to every `check_function_exists` — tracked separately); `build-portlibs.sh` fails on an unknown recipe name. The header-seeding attempt (164e305) did not work and was reverted in the same series.
- Packaging gate: `package-windows-release.sh` decides "is this a release cut" by `git describe --exact-match --tags HEAD`, not by whether the version string is bare — a clean branch build is bare too, so every CI dispatch used to demand `ON_TAG=1` and fail. Tag runs still require it.

## [v0.11.0] — 2026-08-29

First Windows release with PRX/SPRX module support and no Python on the
first-run path. Fresh-extract sample sweep: 198/198 raw and 198/198 after
`setup.cmd` (v0.10.720: 191/196 raw). Runtime regression battery: PASS.

### Added

- **PRX modules.** `ps3_add_prx(<target> NAME <n> VERSION <M.m> [SIGN])`
  builds a loadable Lv-2 module: the target is linked at base 0 with
  `-Wl,-q` against `lv2-prx.ld` and `lv2-prx-crt.o`, then `tools/prx-gen`
  converts the retained relocations into the module relocation segment,
  stamps the module-info block and validates the result (`prx-gen check`).
  Export tables are written with the `<sys/prx_module.h>` macros
  (`PRX_LIBRARY_BEGIN` / `PRX_EXPORT_FUNC` / `PRX_LIBRARY_END`); the crt
  provides `module_start` / `module_stop` defaults.
  `ps3_prx_stub_library(<lib> EXPORTS <yml>)` generates the importer's stub
  archive from the same export list. Reference pair:
  `samples/lv2/hello-sprx-export` + `hello-sprx-import`. Verified on RPCS3:
  load, export resolution by NID, calls through both a start-time hand-off
  and the generated stub. Design: `docs/design/sprx-generation.md`; layout:
  ABI spec §8.
- `make_sprx` (SPRX flavour of `make_self`) is shipped; `ps3_add_prx(... SIGN)`
  produces `<target>.sprx`. Booting a signed module is not yet verified.
- **Native `sfo` / `pkg` host tools** (`tools/sfo-pkg/`, adopted from
  PSL1GHT #162 at 73e34af with our own FIPS 180-4 SHA-1 and a fix for a
  Windows-only path bug that mistyped `EBOOT.BIN`). Output is byte-identical
  to the previous Python tools; `ps3_add_pkg` drives them directly.
- **Regression battery** (`tests/regression/`, `scripts/build-regression.ps1`,
  `scripts/run-regression-rpcs3.ps1`, `.github/workflows/regression-build.yml`):
  boots a POSIX-layer probe on RPCS3 and asserts time, dirent, socket and
  `sbrk` behaviour; RPCS3 instance lock scripts included.
- `setup.cmd` stale-install guard: running it from a fresh extract while
  `PS3DK` still names an older install warns with the exact `setx` line and
  activates the extract you ran it from.
- Upstream PSL1GHT API additions (eca3f99..master): `sysNetGetPeerName`,
  `sysNetGetSockName`, `sysNetSelect`, `sysLv2FsChown` / `Mount` / `Unmount`
  (`<sys/lv2_fs_ext.h>`), `netGetSockInfo` alias.
- librt now implements `getpeername`, `getsockname` and `select()` directly
  via Lv-2 syscalls 703/704/716 (descriptor sets and `timeval` translated to
  the kernel's layouts). Previously `getpeername`/`getsockname` existed only
  in `libnet.a` (via its imports, after `netInitialize()`), and `select()`
  returned `ENOSYS` in every CMake-built program: `librt.a` carried a weak
  stub that the `-lrt`-first link order picked ahead of libnet's real one.
  All three now work without `libnet` on the link line.
- SPU PSGL side (`spu_psgl.h`, `libspuPSGL.a`, `tools/psgl`) and
  `spu-elf-to-ppu-obj.exe` are now shipped.

### Fixed

- librt POSIX restore: `gettimeofday` / `settimeofday` argument widths,
  `utime`, `umask`, `chdir` / `getcwd`, `rewinddir` / `seekdir`, the socket
  family (was `ENOSYS`), `sbrk` reporting `ENOMEM`.
- `rsxContextCallback` inline asm lacked memory/volatile clobbers: GCC ≥ 11
  cached `context->current` across the wrap callback and blitting hung at the
  command-buffer wrap.
- `heapFree` computed a garbage coalesced size; every `rsxFree` faulted.
- Windows zip: stub-archive aliases are real files (no symlink entries); the
  required-artifacts manifest is derived and two-sided.
- `hello-psgl-ffp-shaderlib`: host C compiler is optional.

### Changed

- Runtime-check terminology: "smoke" → "regression" across scripts, tests,
  workflows and docs.
- Packaging validation excludes libraries a sample generates for itself
  (`ps3_prx_stub_library`) and removes stale files from the persistent stage.

### Removed

- `pkg.py`, `sfo.py`, `crypt.c`, `build_pkgcrypt.py` and the `pkgcrypt`
  build-on-install step in `setup.cmd` (the v0.10.x interim that compiled a
  Python C extension against the user's interpreter at activation). Replaced
  by the native tools above; Python is no longer required on Windows.

### Known limitations

- Signed `.sprx` boot unverified; variable/TLS exports from modules
  unsupported.
- `sysLv2FsChown` and `sys_net_get_sockinfo` cannot be verified on RPCS3
  (its HLE reports success without acting); hardware-only.
- `off_t` is 32-bit (no `stat64`); the 64 MiB `sbrk` arena limit stands.
- `cg.dll` is not shipped; `rsx-cg-compiler.exe` is the supported shader
  compiler.

## [v0.10.0] — 2026-05-29

### SDK — network and PSN family

This release ships the full network and PSN surface in a single wave.
Twelve new stub archives cover the entire Cell OS network /
PSN ABI: cellNetCtl (network state notification + configuration
query), cellNet (sys_net POSIX sockets), cellSsl (TLS), cellHttp +
cellHttpUtil (HTTP client and URL / Base64 helpers), and the NP
ecosystem — cellSysutilNpUtil (bandwidth probe), the cellSysutilNp
main module (initialization, basic friends / blocking / presence /
invitations / messages, friendlist, manager, signaling, lookup,
profile, DRM, custom menu, score / leaderboards, commerce, matching),
cellSysutilNpTrophy (achievements), cellSysutilNpSns (Facebook SNS
shim), cellSysutilNpClans (player guilds), cellSysutilNpCommerce2 (PS
Store extended commerce), cellSysutilNpTus (per-title-per-user TUS /
TSS storage), and cellSysutilNp2 (extended NP / NP2 surface with
NP2 auth OAuth + matching2 room / lobby / signaling).

Around 700 new entry points stub-emitted via `nidgen archive` into
the corresponding `lib*_stub.a` archives under both
`stage/ps3dev/ps3dk/ppu/lib/` and the LP64 multilib variant.  All
declarations are width-explicit and apply `ATTRIBUTE_PRXPTR` to
cross-SPRX pointer struct fields so the ABI is stable across the
ILP32 default and LP64 multilib data models.

The public header surface lands under the corresponding sub-trees:

- `sys/socket.h`, `arpa/inet.h`, `netdb.h`, `netinet/in.h` — the
  POSIX BSD-sockets surface, with PS3-specific `AF_INET6 = 24`,
  `SOL_SOCKET = 0xffff`, and the `SO_USECRYPTO` / `SO_USESIGNATURE` /
  `SOCK_DGRAM_P2P` / `SOCK_STREAM_P2P` extensions.
- `cell/libnet.h`, `cell/libnetctl.h`, `cell/sysutil_gameupdate.h`,
  `cell/ssl.h` + `cell/ssl/*`, `cell/http.h` + `cell/http/*`,
  `cell/np.h` + `cell/np/*`, `cell/np2/*` — the cell-style PS3 surface,
  with subdir umbrellas for the larger surfaces.

Twelve paired validation samples ship under `samples/network/`:
`hello-ppu-netctl`, `hello-ppu-libnet`, `hello-ppu-ssl`,
`hello-ppu-http`, `hello-ppu-np-util`, `hello-ppu-np`,
`hello-ppu-np-trophy`, `hello-ppu-np-sns`, `hello-ppu-np-clans`,
`hello-ppu-np-commerce2`, `hello-ppu-np-tus`, and `hello-ppu-np2`.
Each builds clean against both ILP32 default and LP64 multilib and
loads + unloads its module under RPCS3.  Two RPCS3 firmware-side
quirks discovered during the network-stack work are documented in
`docs/known-issues.md`: the `cellSysutilNpSns` module ID is refused
by current firmware, and `cellSysutilNp2` requires `sceNp2Init` /
`sceNp2Term` around the load / unload to avoid an LLE-firmware mlock
crash on hosts with a default `ulimit -l`.

### SDK — codec and graphics

A new `cell/codec.h` umbrella header pulls in the codec sub-headers
so callers can `#include <cell/codec.h>` directly.  The
`hello-ppu-jpg-dec` sample relocates from `samples/sysutil/` to
`samples/codec/` and is expanded toward feature parity with the
established decoder demo.  `hello-ppu-jpg-enc` is added and then
consolidated to a functional encoder that exercises the full
QueryAttr / Open / WaitForInput / EncodePicture2 / WaitForOutput /
GetStreamInfo / Close cycle on an in-code RGB test image, with FNV-1a
hash and JPEG header marker validation.  A `hello-ppu-gcm-basic`
sample landed and was then retired in the same release as a duplicate
of `hello-ppu-cellgcm-triangle`, which already covers the same
flip_immediate triangle hello path with the DRAWING_PAUSED /
SYSTEM_MENU_OPEN sysutil overlay-pause handler and rising-edge START
detection.

### Tools — spu-elf-to-ppu-obj (renamed from jobbin2-wrap)

The independent SPU-payload embedder gains a permanent name —
`spu-elf-to-ppu-obj` — and grows two embed formats: a `--format=elf`
default that emits a PPU object embedding a full SPU ELF for the
SPURS task / job loaders, and a `--format=binary` mode that emits a
raw PPU `.spu_image` blob for `e_flags = 0` / `e_flags = 1` SPU
inputs.  Earlier `jobbin2-wrap` work ships through the same crate:
the independent SPURS jobbin2 wrapper encoder, an `inspect`
subcommand that reports the JQ patch-set on an existing jobbin2
PPU object, the `docs/abi/spurs-jobbin2-wrapper-abi.md` reference
write-up, and a CMake `JOBBIN_WRAP` selector that defaults to the
independent implementation.  The `hello-spurs-jq` sample is refreshed
to drive the new selector.

### Tools — host-tool install rule

`scripts/install-host-tools.sh` is a Linux-host installer that
builds the repo-owned host tools and stages them into `$PS3DEV/bin`
with a `$PS3DK/bin` mirror.  The installed set is `nidgen`,
`coverage-report`, `abi-verify`, `spu-elf-to-ppu-obj`,
`rsx-cg-compiler`, and `sprxlinker`.  `scripts/build-sdk.sh` runs the
installer after the SDK install path so CMake consumers find the
independent tools from the staged toolchain by default; pass
`--no-host-tools` for SDK-only rebuilds.

### SDK — sysutil tier-2 + framework samples

The `samples/fw/` framework sample family expands: a tier-1 base
framework with a null lifecycle target, a tier-2 null-lifecycle and
debug-font framework (with `hello-ppu-fw-tier2` renamed to
`hello-ppu-fw-null-lifecycle` for clarity), a full GCM framework
sample driving cellGcmInit, framebuffer / depth allocation, video
config, `cellDbgFontInitGcm`, and the run loop, and an input
framework + sample (`FWInput` facade + `FWInputDevice` base + 16 pad
buttons / 4 axes / A-Z / 0-9 / arrows channels + `FWCellInput.cpp`
driving cellPad + cellKb).  Nine `sys_memory_*` and `sys_mmapper_*`
LV2 syscall wrappers plus a paired `hello-ppu-lv2-mmapper` sample
cover the kernel memory-allocation and address-mapping surface.  Ten
existing sysutil samples gain per-call expected symbolic-rc comments
and full doc-blocks (subdisplay, three msgdialog variants,
savedata-list with mismatch failure path, music-decode2, imejp,
key2char, font, and gamecontent).

### SDK — SPU sync runtime

Five independent SPU-side sync primitives ship in `libsync.a` /
`libsync_spu.a` for use from SPU code: barrier (5 entry points),
mutex (4), queue (9), reader-writer mutex (6), and lockfree queue
(11) — 35 SPU entry points total covering the synchronization
surfaces SPU code needs without crossing back to PPU.

### SDK — header tree refinements

The PSL1GHT-decoupling work continues across small, focused changes:
a `cellstatus.h` top-level alias, a PPU `cell/atomic.h` surface and
SPU companion, an SPU-canonical `cell/spurs/task.h` and
`CELL_SPU_LS_PARAM` constant, an `extern "C"` rebalance around the
`__SPU__` guard in `cell/spurs/types.h`, a `stdlib.h` wrapper that
exposes `memalign()` on both PPU and SPU, a `stdarg.h` that typedefs
`std::va_list` directly from `__builtin_va_list`, an SPU-side library
install convention that lands canonical artifacts under the
`spu-elf` sysroot, a `libdbgfont_gcm.a` alias to `libdbgfont.a`,
`sysutil_userinfo` and `sysutil_bgdl` header + stub archive surfaces,
a `cell/font` + `cell/libkey2char` + sysutil sysmodule / gamecontent /
syscache addition, a `cellSpurs` control include-path fix, a
`cell/gcm.h` transitive-include assertion, a `cellVideoOut` surface
plus sysparam include + module / syscall / `EBUSY` fills,
`sysutil_music_decode` v1 + v2 ABI corrections and the decode2
surface, a `sysutil_subdisplay` header refinement, a
`sysutil_screenshot` + `sysutil_imejp` alias forwarders pass, and
`sysMemContainerCreate` / `sysMemContainerDestroy` back-compat
aliases.

### Coverage

`docs/coverage.md` regenerates against the post-network-stack install
tree.  Headline numbers: 3451 of 4796 tracked exports covered across
99 libraries — 72.0% total, of which 3356 cover by exact name and 95
via the PSL1GHT alias map.  `libsysutil_np2`, `libsysutil_np_clans`,
`libsysutil_np_commerce2`, `libsysutil_np_tus`, `libsysutil_np_trophy`,
`libsysutil_np_sns`, `libnetctl_stub`, `libnet_stub`, `libssl_stub`,
`libhttp_stub`, and `libhttp_util_stub` all land at 100% in the
per-library matrix.

### Docs

The `README.md` is rewritten — 562 lines down to 426 — with a
concise opening, a current status section using live numbers
(72.0% / 3451 of 4796 exports, 99 libraries, 122 tracked CMake sample
projects with category breakdown, network and NP coverage bullet), a
modernized Direction paragraph, and links out to the dedicated
toolchain-design / roadmap / ABI / coverage docs.  Stale references
to old version pins ("v0.7.x", "91 samples", "87/87
RPCS3-validated", "rsx-cg-compiler 96/97") are removed.  The manual
direct-toolchain-invocation reference (compile / link / strip /
sprxlinker / sign / pkg) is retained inline as the canonical "how to
use this toolchain" reference.

Two new docs are split out of the README:

- `docs/toolchain-design.md` — compiler-version rationale (why PPU
  sits on GCC 12.4.0, why SPU sits on GCC 9.5.0, runtime / binutils /
  newlib / GDB / portlibs pins, and the SPE backend forward-port
  track).
- `docs/roadmap.md` — near-term direction (SDK surface, toolchain,
  runtime / samples, release packaging).

`docs/abi/cellos-lv2-abi-spec.md` gains the README's previous PPU
pointer-model section — ELF64+ILP32 default, `-mlp64` LP64 multilib,
the SPRX boundary stays 32-bit effective-address regardless of caller
data model, and the `ATTRIBUTE_PRXPTR` / explicit-width-typedef
requirement for cross-SPRX struct fields.

`docs/known-issues.md` gains an entry for the SNS module
(`CELL_SYSMODULE_SYSUTIL_NP_SNS = 0xf043`) being firmware-refused on
current PS3 builds.

### Vocabulary

A repository-wide pass replaces uses of "smoke" / "smoke test" /
"smoke gate" with "validation" / "validation test" / "validation
gate" across tracked content for consistency with the rest of the
project's vocabulary.

### Tools — host-tool install rule

- Added `scripts/install-host-tools.sh`, a Linux-host installer that
  builds repo-owned host tools and stages them into `$PS3DEV/bin` with
  a `$PS3DK/bin` mirror.  The installed set is `nidgen`,
  `coverage-report`, `abi-verify`, `spu-elf-to-ppu-obj`,
  `rsx-cg-compiler`, and `sprxlinker`.
- `scripts/build-sdk.sh` now runs the host-tool installer after the SDK
  install path, so CMake consumers find the independent tools from the
  staged toolchain by default.  Use `--no-host-tools` for SDK-only
  rebuilds.

## [v0.9.0] — 2026-05-25

### Toolchain — kernel-target (powerpc64-ps3-kernel-elf)

A second PPU toolchain target ships alongside the userland
`powerpc64-ps3-elf`: `powerpc64-ps3-kernel-elf` produces
classical ELFv1 LP64 PPC64 binaries suitable for CFW LV2 and
COBRA stage-2 payloads, with 24-byte function descriptors,
8-byte TOC slots, and no compact-OPD / SPRX userland
machinery.  Driven by a separate build script
(`scripts/build-ppu-kernel-toolchain.sh`) so userland and
kernel toolchains coexist on one host.

- **`72aec60`** — `kernel-target: binutils alias for
  powerpc64-ps3-kernel-elf`.  Binutils gains the kernel target
  alias so `as`, `ld`, `objcopy`, `objdump`, and `nm` all
  recognise the kernel target name.
- **`3f39568`** — `gcc: kernel-target compiler config +
  ps3kernel64.h + build script`.  GCC config gains a new
  config-machine entry, a `gcc/config/rs6000/ps3kernel64.h`
  target header that pins classical ELFv1 LP64 with 24-byte
  function descriptors, and a `scripts/build-ppu-kernel-toolchain.sh`
  driver that builds the kernel-target gcc + binutils +
  libgcc against the same upstream sources as the userland
  toolchain.
- **`12e995f`** — `libgcc: build kernel-target libgcc +
  un-stub build script item`.  libgcc builds for the kernel
  target with the correct ABI flags so kernel-target code can
  pull `_savegpr_*` / `_restgpr_*` out-of-line helpers when
  generated.
- **`196b2e5`** — `gcc: allow ppc64 out-of-line save/restore
  helpers on PS3 targets`.  Drops an unnecessary block that
  disabled the upstream out-of-line save/restore generation
  path on PS3-flavoured ppc64 targets.
- **`72f0f30`** — `samples: freestanding kernel-toolchain
  smoke (classical ELFv1 payload)`.  A minimal sample under
  `samples/toolchain/hello-ppu-kernel-elfv1` exercises the
  kernel-target compile + link path and produces a classical
  ELFv1 LP64 payload byte-shape that an unmodified CFW LV2 /
  COBRA stage-2 build chain can ingest.

### Toolchain — GCC mlp64 / ILP32-hybrid correctness

A batch of GCC patches that lock in correct codegen across
both data models — TOC width, TLS base selection, DWARF
address size, pointer arithmetic canonicalisation under
ILP32-hybrid, and a shared option file factor.

- **`9a4bda6`** — `gcc: factor mlp64/TARGET_LP64 option into
  shared ps3-lp64.opt`.  Both userland and kernel-target
  configs reference the same option definition so behaviour
  stays in sync.
- **`b830bb9`** — `gcc: pin DWARF2_ADDR_SIZE = 8 for
  cell64lv2 ELF64 wrapper`.  DWARF address size now always
  matches the ELF64 wrapper width regardless of pointer mode;
  debuggers no longer truncate addresses on LP64 binaries
  with ILP32 pointers visible in the source.
- **`83ce544`** — `gcc: pick TLS base register from ELF
  class, not pointer mode`.  TLS access uses the correct base
  register (`r13` on ELF64) independent of whether pointer
  mode is 32-bit or 64-bit.
- **`ae34350`** — `gcc/convert: use unsigned intermediate for
  pointer-to-int cast`.  Pointer-to-int casts under
  ILP32-hybrid go through an unsigned intermediate so a
  high-bit-set 32-bit pointer doesn't sign-extend into an
  arbitrary 64-bit value when widened.
- **`ae87903`** — `gcc/expr: canonicalize POINTER_PLUS_EXPR
  offset under ILP32-hybrid`.  POINTER_PLUS_EXPR offsets are
  truncated to pointer width before the add so 64-bit-typed
  offsets cannot accidentally widen the pointer result.
- **`ea4cf16`** — `gcc/rs6000-logue: save/restore GPRs in
  DImode under TARGET_64BIT`.  Prologue/epilogue save/restore
  of general registers uses DImode under TARGET_64BIT even
  when Pmode is 32-bit, so the full 64-bit register contents
  are preserved across calls.
- **`e7ed864`** — `gcc/rs6000+expr: emit explicit
  pointer-canon unspec on POINTER_PLUS_EXPR under
  ILP32-hybrid`.  POINTER_PLUS_EXPR codegen emits an explicit
  pointer-canonicalisation unspec so RTL passes cannot CSE the
  add with a widened operand and produce a 64-bit pointer in
  an ILP32-hybrid binary.
- **`3d83563`** — `gcc/expr: canonicalize pointer extracted
  from aggregate register under ILP32-hybrid`.  Pointers
  loaded out of aggregate-typed registers are canonicalised to
  pointer width before use, preventing the same widening
  issue at field-extract time.

### Toolchain — auto-link defaults

- **`b7cab94`** — `gcc/cell64lv2: auto-link -lc_stub in
  LIB_LV2_SPEC`.  Every PPU userland link now resolves the
  spu_printf_* family without requiring `-lc_stub` on the
  command line.
- **`688727e`** — `gcc/spu-elf: auto-link -lsputhread in
  LIB_SPEC`.  Every SPU link resolves
  `sys_event_flag_set_bit` and its siblings without requiring
  `-lsputhread`.  A post-install symlink hook puts the
  archive in `spu-elf/lib/`.

### Toolchain — newlib C++ compatibility

- **`4c0bc4e`** — `newlib/stdint: gate SIZE_MAX behind
  __STDC_LIMIT_MACROS in C++`.  C99 §7.18 convention; unblocks
  C++ TUs that declare their own `SIZE_MAX` constant and
  collide with the macro.

### Toolchain — bootstrap + host compatibility

- **`7659be5`** — `scripts: pin host C++11 for GCC 12 libcody
  on rolling hosts`.  Rolling-release hosts with newer host
  GCC build libcody under a default `-std=` that breaks; we
  pin `-std=gnu++11`.
- **`1953c3d`** — `bootstrap: fix newlib tag fetch (drop
  bogus .20231231 suffix)`.  The upstream newlib tag is
  `newlib-4.4.0`, not `newlib-4.4.0.20231231`.

### SDK — sys / runtime surface

- **`3271d52`** — `sdk/sys: ship sys/sys_types.h + sys/types.h
  wrapper`.  `usecond_t` / `second_t` become system-wide
  visible.  `sys/types.h` uses `#include_next` to layer on top
  of newlib's POSIX types.
- **`e397905`** — `runtime: translate POSIX open() flags to
  CellOS LV2 sys_fs_open bits`.  newlib `open()` flag bits
  did not match LV2's `CELL_FS_O_*` bit layout; the runtime
  glue now translates so POSIX file IO routes correctly into
  the LV2 filesystem syscall.
- **`8b2f257`** — `sdk: drop sys-name indirection in
  cell/sysutil_savedata + sysutil_gamecontent`.  Two cell-side
  headers stop forwarding through a vendor-named indirection
  and declare the API surface directly.
- **`8b2150f`** — `sdk: std header wrappers, LV2 timer
  syscalls, cellGcmSetReportLocation`.
  `sdk/include/{stdio,string,stdarg}.h` are thin SDK wrappers
  that `#include_next` the toolchain C headers and, under
  `__cplusplus`, inject the minimal `namespace std`
  using-declarations (`std::memset`, `std::vfprintf`,
  `std::vsnprintf`, `std::vsprintf`, `std::va_list`) that
  legacy C++98 sources need when they include `<stdio.h>` /
  `<string.h>` directly instead of the `<cXXX>` form.
  `va_start` / `va_end` stay as GCC macros and become visible
  via the stdio wrapper.  `sys/timer.h` replaces the previous
  static-inline alias to libc `usleep` with direct LV2 syscall
  entries — `sys_timer_usleep -> lv2syscall1(141, usec)`,
  `sys_timer_sleep -> lv2syscall1(142, sec)`; `sys/sys_time.h`
  pulls `sys/timer.h` so consumers including only
  `<sys/sys_time.h>` see the declarations.  `rsxSetReportLocation`
  (librsx) emits `NV4097_SET_CONTEXT_DMA_REPORT` (method
  `0x01A8`) with the DMA handle selected on location:
  `GCM_LOCATION_CELL` maps to `0xBAD68000` (main memory),
  other locations map to `0x66626660` (local video).
  `cellGcmSetReportLocation` in `cell/gcm/gcm_command_c.h`
  forwards to the rsx primitive, with a C++ no-context
  overload in `gcm_cmd_overloads.h`.

### SDK — cell/gcm

- **`c597665`** — `sdk/cell/gcm: Cell OS naming aliases
  and no-context wrappers`.  A large batch of cell-side
  aliases over existing rsx primitives plus C++ no-context
  overloads — `CELL_GCM_KEEP` / `INCR` / `COMPMODE_C32_2X1` /
  `MRT_MAXCOUNT` / `SCULL_SFUNC_NOTEQUAL` / `TRANSFER_*`
  family; `cellGcmSet{ZMinMaxControl,CurrentBuffer,DefaultCommandBuffer,FlipStatus}`
  + `cellGcmGetLastFlipTime`; 13 C++ no-context overloads;
  the owned `CellGcmReportData` struct.
- **`a0aad9f`** — `sdk/cell: ship gcm_pm.h (API surface
  only)`.  `CellGcmPerfMonDomain` (6 named clocks), opaque
  per-domain typedefs, 4 prototypes, error code.  Per-domain
  event-ID enums deliberately not shipped until independent
  sourced.
- **`efe671c`** — `sdk/cell/gcm: texture border color, zcull
  stats, user-clip constants`.  Cell-side wrappers + C++
  no-context overloads for three GCM command surfaces that
  consume existing rsx primitives:
  `cellGcmSetTextureBorderColor(ctx, index, color)` forwards
  to `rsxTextureBorderColor` (`NV4097_SET_TEXTURE_BORDER_COLOR`,
  method `0x1A1C`); the zcull-stats trio
  (`cellGcmSetZcullStatsEnable` / `cellGcmSetZcullLimit` /
  `cellGcmSetClearZcullSurface`) forwards to the existing
  `rsxSetZCull*` primitives; and the new
  `CELL_GCM_ZCULL_STATS` / `STATS1` / `STATS2` / `STATS3`
  constant aliases plus `CELL_GCM_USER_CLIP_PLANE_DISABLE` /
  `ENABLE_LT` / `ENABLE_GE` aliases land in `gcm_enum.h`.

### SDK — cell/spurs SPU-side surface

- **`5e7737d`** — `sdk/cell/spurs: slim SPU umbrella + 4
  sub-headers`.  A new SPU-flavored `cell/spurs.h` umbrella
  lives under `sdk/include-spu/` and is installed to the SPU
  sysroot, exposing only the SPU-safe subset (shared types,
  error codes, job descriptors, semaphore SPU primitives, and
  the four new sub-headers below).  The PPU umbrella stays
  the full 17-header surface.  Four new sub-headers ship the
  previously-missing spurs API surface:
  `cell/spurs/task_exit_code.h` (`CellSpursTaskExitCode` +
  alignment constant), `cell/spurs/policy_module.h`
  (`CellSpursModulePollStatus`),
  `cell/spurs/lv2_event_queue.h`
  (`cellSpursAttachLv2EventQueue` /
  `cellSpursDetachLv2EventQueue` prototypes), and
  `cell/spurs/lfqueue.h` (opaque `CellSpursLFQueue` type).
  A defense-in-depth `#ifndef __SPU__` guard around the PPU
  inline `cellSpursSendSignal` wrapper in `task.h` keeps it
  from leaking into SPU compiles via the PPU umbrella.
  `sdk/Makefile` gains a new `SPU_ONLY_HEADERS` list +
  matching `install-spu-only-headers` target and a
  `clean-stale-spu-spurs` step that purges leftover PPU-only
  sub-headers (`task.h`, `workload.h`, `barrier.h`,
  `event_flag.h`, `queue.h`) from the SPU sysroot on every
  install.

### SDK — cell/dbgfont Console API

- **`5f237cc`** — `sdk/cell/dbgfont: Console API impl +
  sys/system_types.h forwarder`.  A real virtual-console
  subsystem authored in `libdbgfont` ships the
  `cellDbgFontConsole*` API.  Each console owns an 8-slot
  pool; each slot holds a ring buffer of 64 lines x 256
  chars.  `cellDbgFontConsoleOpen` / `Close` / `Vprintf` /
  `Printf` manage the slot lifecycle.  Slot 0 is reserved as
  `CELL_DBGFONT_STDOUT_ID` and is auto-created by
  `cellDbgFontInitGcm` with sensible defaults (24 lines
  visible, white, top-left).  `cellDbgFontDrawGcm` renders
  every active console's ring buffer through the existing
  `cellDbgFontPuts` path so the console text shares the
  overlay font atlas and shader; `cellDbgFontExitGcm` closes
  every slot.  The public `CELL_DBGFONT_VERTEX_SIZE` constant
  is corrected from 32 to 36 to match actual per-vertex
  storage (DbgPos 12 + DbgUV 8 + DbgColor 16); existing
  overlay-only consumers auto-correct via the public-constant
  change with no regression.  Dead `DBGFONT_MAX_VERTICES`
  constant is removed.  `sys/system_types.h` ships as a
  catch-all system-types forwarder over `sys/types.h`,
  `sys/sys_types.h`, and `ppu-types.h`.

### rsx-cg-compiler

- **`20062e8`** — `rsx-cg-compiler: texRECT / texDepth2D /
  h{3,4}tex2D + SamplerRect type`.  Symbol-table overloads
  for the texture-rectangle and half-precision texture
  intrinsics, the `SamplerRect` type, IR plumbing, and NV40
  emit pass-through.

### Tools — sprx-linker

- **`2885595`** — `sprx-linker: tolerate absent
  .sys_proc_prx_param section`.  Initial fix to allow
  freestanding ELFs to pass through the post-link pass.
- **`6596088`** — `sprx-linker: distinguish freestanding ELF
  from dropped param section`.  Fix-forward: gate the
  pass-through on `.sceStub.text` absence so real link bugs
  still error loudly.

### Samples

- **`81f279b`** — `samples/spurs: add hello-spu-spurs-umbrella
  regression gate`.  The SPU TU includes `<cell/spurs.h>` as
  the primary spurs include and exercises all four new
  sub-header surfaces (`CellSpursTaskExitCode` +
  `CELL_SPURS_TASK_EXIT_CODE_ALIGN/SIZE`,
  `CellSpursModulePollStatus`, `CellSpursLFQueue`) with
  `_Static_assert` checks plus runtime references that
  prevent dead-code elimination.  PPU side creates an LV2
  event queue and exercises `cellSpursAttachLv2EventQueue` /
  `cellSpursDetachLv2EventQueue`.  Runtime path: SPURS
  Spurs2 + class-0 Taskset spawns the embedded SPU task,
  which DMA-writes `0xC0FFEE` into a PPU flag buffer and
  exits via `cellSpursTaskExit`; PPU prints `SUCCESS` on
  flag match.
- Bundled in `efe671c`:
  `samples/gcm/hello-ppu-gcm-zcull-clip-border` exercises the
  texture-border-color path with `BORDER` wrap +
  out-of-range UVs, the zcull stats / limit / clear-surface
  trio, and the user-clip-plane `ENABLE_LT` mode through
  `cellGcmSetUserClipPlaneControl`.
- Bundled in `5f237cc`:
  `samples/dbgfont/hello-ppu-dbgfont-console` exercises the
  Console API end-to-end with the auto-created stdout console
  (white, top-left) plus a custom console at `(0.5, 0.55)`
  with scale `0.75` in green, rendering both through the same
  draw call.

### Documentation

- **`b73772b`** — `docs(readme): refresh for ELF64+ILP32
  default, LP64 multilib, SDK growth`.  Top-level README
  rewritten to describe the current ELF64+ILP32-hybrid
  default + `-mlp64` opt-in shape, the native SDK surface,
  and the kernel-target toolchain.

## [v0.8.0] — 2026-05-23

### Toolchain — LP64 multilib runtime

`-mlp64` is now runtime-functional alongside the ILP32 hybrid
default.  The toolchain sample tier (`hello-ppu-c++17`,
`hello-ppu-abi-check`, `gcm-config-abi`, `hello-ppu-backfill`,
`compact-opd-probe`, `hello-ppu-mlp64-types`,
`hello-ppu-mlp64-tagged-pointer`) all RPCS3-RAN-CLEAN under LP64;
a broader 10-sample cross-category sweep (audio / codec / lv2 /
gcm / sysutil) is RAN-CLEAN with no LP64-specific regressions
against the ILP32 baseline.

- **`7bd5098`** — `LP64 SPRX trampoline: reference tail-call shape
  + 4B fstub stride`.  Three coordinated pieces ship the
  ABI-correct LP64 SPRX dispatch: nidgen's LP64 trampoline now
  emits the bare tail-call form (`std r2,40(r1); lis r12,...;
  lwz r12,...; lwz r0,0(r12); lwz r2,4(r12); mtctr r0; bctr`,
  matching the Cell Lv-2 §5.1 LP64 normative shape); the LP64
  `.data.sceFStub` slot stride is 4 bytes regardless of data
  model (compact-OPD descriptor pointers stay 32-bit under both
  ABIs), with the trampoline loading the slot via `lwz`; and the
  sprxlinker post-link pass gains a `--lp64` flag that rewrites
  the compiler-emitted `nop` after every `bl .sceStub.text` call
  site to `ld r2, 40(r1)`, completing the cross-DSO TOC restore
  that the LP64 tail-call shape delegates to the caller.  The
  ILP32 wrapping `bctrl` trampoline is unchanged.
- **`dad3c20`** — `librsx: native multilib SUBLIB (off-PSL1GHT)`.
  The PSL1GHT `librsx.a` was ILP32-only; under `-mlp64` the
  linker silently fell through to the ILP32 archive, producing
  an ABI-mismatched binary that crashed during static-init.
  `sdk/librsx` is now a first-class SUBLIBS entry that builds
  both data models side-by-side; the matching headers move to
  `sdk/include/rsx/` (with the necessary supporting headers
  `sys/heap.h`, `ppu-types.h`, `ppu-asm.h`) so the SDK is
  self-contained.  `rsxFree` carries an explicit contract:
  allocator-only, caller-owned unbind, process-exit frees
  usually unnecessary — same semantics as the reference
  `cellGcmUtilFree`.

### Toolchain — installed-stage atomicity + freshness gate

- **`9446214`** — `sdk install: atomic owner of stage + freshness
  gate in ps3-self`.  `make -C sdk install` is now the single
  user-facing contract that produces a consistent installed
  stage in one invocation: headers, `cell/sdk_version.h`,
  `VERSION`, every nidgen-emitted stub archive (both ABIs),
  `libsysutil.a` symlink aliases pointing at `libsysutil_stub.a`
  in both ABI dirs, native multilib `liblv2.a`, and a final
  `$(PS3DK)/.ps3dk-install-manifest`.  `cmake/ps3-self.cmake`
  fails CMake configure when the manifest is missing or the
  installed `sysutil/video.h` sha256 doesn't match the source
  tree — sample builds never silently consume a stale
  installed SDK.  `make -C sdk verify-install` is a fast
  no-rebuild assertion of the same invariants.
- **`0af2a6f`** — `build-cell-stub-archives: always rebuild
  release nidgen`.  The script always runs
  `cargo build --release` for nidgen instead of only when the
  binary is missing; a stale-but-present release nidgen would
  otherwise silently mask stubgen changes.  Cargo handles
  incremental builds so the no-source-change case is fast.

### Toolchain — diagnostic + bisection infrastructure

- **`a4de38f`** — `librt-bisect-harness: verifiably-injecting
  per-arm librt + per-arm SDK`.  The bisect harness was
  silently linking the host stage `librt.a` regardless of the
  swap configuration because the arm-prefix gcc symlink let
  `/proc/self/exe` canonicalise back to the host install.
  `prepare_temp_prefixes` now copies `ppu/lib/gcc` and
  `ppu/powerpc64-ps3-elf/lib`, symlinks
  `ppu/powerpc64-ps3-elf/{bin,include}`, and the harness
  exports `GCC_EXEC_PREFIX` for cmake configure + build.  An
  in-harness `die()` on `gcc -print-file-name=librt.a`
  resolving outside the arm prefix prevents future regression.
  A per-arm `make -C sdk install` keeps cell/* headers and
  nidgen stub archives current.  A msgdialog-only CMakeLists
  injection is gated on the sample name so other samples'
  link lines stay untouched.

### Toolchain — ABI verifier expansion

- **`55f395f`** — `abi-verify: e_flags 0 + .toc data-model
  invariants + sceStub shape decode`.  The verifier now
  enforces three additional Lv-2 invariants and the binutils
  emit is brought into sync: `e_flags = 0x00000000` exactly
  (the previous `0x01000000` was a stale legacy value); `.toc`
  reloc/stride must be uniformly `R_PPC64_ADDR32`/4-byte under
  ILP32 or `R_PPC64_ADDR64`/8-byte under LP64 with no
  cross-data-model mixing; and `.sceStub.text` trampolines are
  decoded per-symbol and matched against the normative shape
  for each data model (ILP32 frame-less wrapping `bctrl`, LP64
  bare tail-call `bctr`).  Anything else fails the check.
  `docs/abi/cellos-lv2-abi-spec.md §5.1` and the matching
  sections in `section-reference.md` and
  `toolchain-architecture.md` carry the contract directly.

### SDK — native off-PSL1GHT surface

- **`6e5cbf2`** — `sdk: native off-PSL1GHT sysutil/video/liblv2
  + native librt + rollout tooling`.  Lands the native
  `<sysutil/video.h>` compat shim (a thin static-inline adapter
  layer mapping the legacy `videoConfigure` /
  `videoGetState` / `videoGetResolution` calls + types onto
  the native `cellVideoOut*` nidgen stubs) and the
  `scripts/rollout-off-psl1ght-sysutil.sh` cutover tool that
  symlink-flips `libsysutil.a -> libsysutil_stub.a` in both ABI
  dirs and installs the native multilib `liblv2.a` alongside.
  The cutover preserves existing sample link lines while
  closing the previously-absent `lp64/libsysutil.a` and
  `lp64/liblv2.a` gaps.
- **`e0befbc`** — `samples/gcm: link sysutil_stub on
  alpha-mask, blend, chain`.  Three gcm samples called
  `cellSysutilRegisterCallback` / `cellSysutilCheckCallback`
  / `cellVideoOut*` directly but only linked the
  PSL1GHT-forwarder `-lsysutil`; the native nidgen-emitted
  symbols live in `libsysutil_stub.a`.  Add the stub library
  to the link line, matching the existing
  `samples/sysutil/hello-ppu-osk` pattern.
- **`a4e06c6`** — `samples/gcm: skip rsxFree at process exit on
  the smoke-render set`.  Seven smoke-render samples called
  `rsxFree` on render-target buffers at process exit while
  RSX still considered them bound; `rsxFree` is allocator-only
  (no implicit unbind / Finish / invalidate) so this freed
  metadata that the heap subsequently walked during teardown,
  ending in an access violation in the allocator.  Removing
  the process-exit `rsxFree` (and matching `free(host_addr)`)
  on success paths fixes the crash; the comment block points
  callers at the canonical structured display-safe teardown
  pattern (Finish; set ref; black-out surface; flip; waitFlip;
  Finish; waitFlip; onFinish-free) when one is actually
  needed.

### Samples — LP64 bisection harnesses

- **`a25be3d`** + **`901b1ea`** — `samples/toolchain: add
  hello-ppu-lp64-video-out-probe + hello-ppu-lp64-syscall-probe`.
  Small parameterized LP64 bisect harnesses that exercise the
  cellGcm + sysutil/video init prefix and the libsysbase
  syscall path respectively, so future LP64 regressions can be
  re-bisected against known harnesses rather than re-derived
  from scratch.

### Validation

- 87/87 of the v0.7.x RPCS3-validated sample set continues to
  pass under the default ILP32 hybrid path post-rollout (zero
  emulator fatal markers; 17 RAN-CLEAN + 3 display-loop across
  the 20 deferred gcm samples closed out for this release).
- Under `-mlp64`, the toolchain sample tier is 7/7 RAN-CLEAN,
  and the cross-category broader sweep (audio / codec / lv2 /
  gcm / sysutil) is RAN-CLEAN or RENDER-LOOP with no fatal
  markers post librsx + rsxFree-discipline fixes.

## [v0.7.1] — 2026-05-10

### CI

- **`scripts/bootstrap.sh`** — switch the GCC clone source from
  `gcc.gnu.org/git/gcc.git` to `github.com/gcc-mirror/gcc.git`.
  Under load gcc.gnu.org has answered HTTP requests at 15-30 s
  each; the GitHub mirror answers at ~250 ms (~100x faster) and
  is the official mirror maintained by the GCC team.  Tag names
  match (`releases/gcc-12.4.0`, `releases/gcc-9.5.0`).  This
  alone closes the `RPC failed; HTTP 502 ... fatal: the remote
  end hung up unexpectedly` failure that was blocking the
  Release workflow's `bootstrap upstream sources` step.
- **`scripts/bootstrap.sh`** — add retry-with-backoff (3 attempts,
  15 s and 30 s delays) around every git clone / fetch operation,
  plus `http.postBuffer = 1 GB`, `http.lowSpeedLimit = 1000`, and
  `http.lowSpeedTime = 600`.  Rides through transient slowness on
  the sourceware.org-hosted binutils-gdb and newlib-cygwin clones
  (no GitHub mirrors exist for those repos in their combined-tree
  form) without aborting.  Equivalent to the implicit retry the
  `actions/checkout` action does for our own repo.

## [v0.7.0] — 2026-05-10

### Toolchain — ELF64 + ILP32 hybrid ABI as default

PPU userland output is now ELF64 + ILP32 (32-bit C pointers in a
64-bit ELF wrapper) by default, matching the platform ABI.  LP64 is
retained as a `-mlp64` multilib opt-in so that LP64 inputs still
build, but every conforming Lv-2 PPU executable emitted by the
default driver path now follows the ILP32 contract throughout —
compact 8-byte `.opd`, ADDR32 TOC slots, ILP32 SPRX trampolines.

> **Note — `-mlp64` runtime is in progress (planned feature).**  The
> `-mlp64` opt-in compiles and links today (GCC patches 0010-0021
> emit LP64 user code; multilib `libc` / `libstdc++` / `libsysbase`
> install under `powerpc64-ps3-elf/lib/lp64/`), but the runtime
> linkage tree — `lv2-crt0.o`, `lv2-crti.o`, `lv2-crtn.o`,
> `lv2-sprx.o`, and the nidgen-emitted SPRX stub archives — is not
> yet built as a multilib variant.  Default `-mlp64` link silently
> falls through to the ILP32 crt + ILP32 stubs, and the resulting
> binary crashes in pre-main libc init.  Tracked as planned work;
> the default ILP32 path is the daily-use shape today.

- **GCC 12.4.0 patch 0021** — `rs6000.cc` `output_toc` rewritten to
  emit a 4-byte TOC slot when `Pmode == SImode` and the existing
  8-byte slot only when `Pmode == DImode`.  Closes the silent
  stale-build bug where a big-endian `lwz @toc@l(r2)` against an
  8-byte slot returned the high half (always zero).
- **GCC 12.4.0 patch 0022** — `cell64lv2.h` `TARGET_OS_CPP_BUILTINS`
  defines `__ILP32__` + `_ILP32` in the default-mode else branch
  (mirroring the existing `__LP64__` + `_LP64` path under
  `TARGET_LP64`).  Closes the portability gap where third-party
  configure probes branching on `__ILP32__` / `__LP64__` saw
  neither macro and fell through to a wrong default.
- **nidgen `stubgen.rs`** — emits the frame-less SPRX trampoline
  shape under the ILP32 hybrid: caller LR saved to `caller_sp+24`
  (callee-TOC scratch slot, reserved by ELFv1 for the trampoline's
  use), caller TOC saved to `caller_sp+40` (reserved scratch),
  **no `stwu`**.  Frame-less is load-bearing for `>8`-arg SPRX
  exports (`cellSpursJobChainAttributeInitialize` and
  `cellSpursCreateJobQueue` in libspurs) — any SP shift across
  the `bctrl` moves caller stack-spilled args out from under the
  SPRX callee, which then rejects with
  `CELL_SPURS_JOB_ERROR_INVAL` / `CELL_SPURS_JOB_ERROR_ALIGN`.
  See [docs/abi/cellos-lv2-abi-spec.md §5.1](docs/abi/cellos-lv2-abi-spec.md).
- **nidgen `db.rs` + YAML** — new `aliases:` field on each export.
  `liblv2_stub.yaml` carries 113 PSL1GHT-style aliases
  (`sysGetRandomNumber` etc.) so legacy code links against the same
  trampoline as the canonical Cell name (`sys_get_random_number`).
- **newlib patch 0013-libsysbase-drop-lwmutex-wrappers** — strips
  `libgloss/libsysbase/lock.c` to a comment-only placeholder.  The
  `__syscalls`-indirection wrappers conflicted with nidgen's direct
  SPRX trampolines for the same NIDs.
- **PSL1GHT patch 0012-liblv2-drop-sprx-duplicate-trampolines** —
  removes `sprx.o` from `liblv2.a`'s OBJS list so the ~100
  `sysPrxForUser` entries that overlap with nidgen no longer emit a
  parallel `.lib.stub` Stub record.
- **build-ppu-toolchain.sh** — defensive force-rebuild of
  `libgloss / newlib / libstdc++` when a patch under
  `patches/{gcc-12.x,newlib-4.x}` is newer than the install marker.
  Catches the stale-target-libs class of bug that hid pre-main
  libc init regressions.

### Toolchain — abi-verify enforcement of new spec invariants

`tools/abi-verify` extended with three new checks implementing rules
that landed in
[docs/abi/cellos-lv2-abi-spec.md §4 + §5.1](docs/abi/cellos-lv2-abi-spec.md)
during the ABI rewrite but were previously unenforced:

- **`.toc` data-model + stride consistency** — when the section is
  present, all relocations must be `R_PPC64_ADDR32` with 4-byte
  stride (ILP32) or all `R_PPC64_ADDR64` with 8-byte stride (LP64).
  Mixed reloc types or stride/data-model mismatch fails.
- **No `R_PPC64_ADDR64` in `.toc` under ILP32** — stated
  independently as a regression guard.
- **Frame-less `.sceStub.text` trampoline shape** — section bytes
  are scanned for the `stwu r1, X(r1)` instruction (top 16 bits
  `0x9421`); any occurrence fails with the offset reported.
  Catches accidental re-introduction of the framed shape that
  broke libspurs `>8`-arg exports.

Six new unit tests in `tools/abi-verify/src/lib.rs` cover both
pass and fail paths for each invariant.

### Samples

- **`samples/toolchain/hello-ppu-mlp64-types`** — `sizeof` probe.
  Prints `sizeof` of every width-sensitive primitive (`void *`,
  `long`, `intmax_t`, `uintptr_t`, `intptr_t`, `ptrdiff_t`,
  `size_t`, `time_t`, `off_t`) plus the state of `__LP64__` /
  `__ILP32__` macros.  CMakeLists builds two `.fake.self` artefacts
  side by side: default ILP32 hybrid and `-mlp64` opt-in.
- **`samples/toolchain/hello-ppu-mlp64-tagged-pointer`** —
  high-bit pointer-tagging demonstration.  Packs a 16-bit type tag
  into the top 16 bits of a pointer and recovers via mask + shift.
  Requires `sizeof(uintptr_t) >= 8`; under default ILP32 the shift
  is undefined behaviour on a 32-bit type and the sample reports
  `FAIL` (the demonstration).  Under `-mlp64` the round-trip
  succeeds and reports `PASS`.

### CI

- **`.github/workflows/release.yml`** — Stage 0 ordering hardened
  for the new build dependency graph.  `cell stub archives` now
  runs after the PSL1GHT runtime and before portlibs (fixes
  `ld: cannot find -llv2_stub` from zlib's `example` / `minigzip`
  link tests, since GCC's `LIB_LV2_SPEC` now auto-pulls
  `-llv2_stub`).  A new `SDK headers` step runs between the
  PSL1GHT runtime and cell stub archives so
  `build-cell-stub-archives.sh`'s `libgcm_sys_legacy` wrapper
  compile finds `<sys/lv2_types.h>` and friends.
- **`scripts/build-sdk.sh`** — `--headers-only` flag added.  Runs
  only `install-headers` / `install-spu-headers` /
  `install-shared-spurs-spu-headers` / `install-version`; used by
  the CI workflow's new `SDK headers` step.

### ABI documentation

- `docs/abi/cellos-lv2-abi-spec.md` §4 rewritten for the ILP32
  hybrid pointer model.
- `docs/abi/cellos-lv2-abi-spec.md` §5.1 added — normative
  frame-less SPRX trampoline shape (LR @ `caller_sp+24`, TOC @
  `caller_sp+40`, no frame allocation), with the ELFv1 linkage-area
  rationale baked in.
- `docs/abi/section-reference.md` §5 trampoline sketch updated to
  match the frame-less form.
- `docs/abi/toolchain-architecture.md` conformance table extended
  for the `__ILP32__` macro fix and the frame-less SPRX trampoline,
  and an in-progress note for the `-mlp64` runtime added.

### Validation

- 87/87 PS3DK samples build clean under default ILP32.
- 67/87 samples RPCS3-validated PASS across toolchain / lv2 / spu
  / audio / codec / spurs / sysutil.  The gcm category (20 samples)
  was green in prior sessions and is deferred.
- `hello-ppu-c++17` runs the C++17 standard library end-to-end in
  RPCS3.
- `hello-ppu-mlp64-types-ilp32` confirms the `__ILP32__` macro
  fix: TTY now reports `__LP64__=0 / __ILP32__=1` in default mode
  (was `0 / 0`).
- libspurs `>8`-arg SPRX exports validated end-to-end:
  `hello-ppu-spurs-job-chain`, `hello-spu-job`,
  `hello-spurs-jq` all PASS with the frame-less trampoline.  Soak
  across 64 SPRX-call samples spanning every category — zero
  regressions from the trampoline-shape change.
- `tools/abi-verify` cargo tests: 8/8 PASS (2 original opd-stride
  + 6 new for the §4 + §5.1 invariants).

## [v0.6.0] — 2026-05-05

### SDK — multimedia, codec, and sysutil surface expansion

18 stub-archive libraries promoted from 0% to 100% coverage, each
with cell-named headers under `sdk/include/cell/`, install-tree
archive (`libfoo_stub.a` at the canonical path), smoke sample under
`samples/`, and tracked ABI reference under `docs/sdk/`:

- **Cooperative threading + USB device driver**
  (`docs/sdk/libfiber.md`, `libusbd.md`):
  `libfiber` (47 entry points + `cellFiberPpuInitialize` wrapper) and
  `libusbd` (35 entry points + 35 legacy `usb*`-named forwarders;
  inverted symlink so `libusb.a` resolves to the new
  `libusbd_stub.a`).
- **Demux + audio decode framework + video post-processing**
  (`libpamf.md`, `libadec.md`, `libvpost.md`): `libpamf` (23),
  `libadec` (9), `libvpost` (5).
- **Audio codecs** (`libatrac3plus.md`, `libatrac3multi.md`,
  `libcelpenc.md`, `libcelp8enc.md`): `libatrac3plus` (23),
  `libatrac3multi` (24), `libcelpenc` (9), `libcelp8enc` (9).
- **Multimedia playback + recording framework** (`libsail.md`,
  `libsail_rec.md`): `libsail` (119; 17 sub-headers under
  `sdk/include/cell/sail/` for the player + source + descriptor +
  adapter + renderer + feeder surface) and `libsail_rec` (58; muxer +
  recorder + composer).
- **Image codec encoders + GIF decoder** (`libpngenc.md`,
  `libjpgenc.md`, `libgifdec.md`): `libpngenc` (9 + shared
  `pngcom.h` ancillary chunks), `libjpgenc` (10), `libgifdec` (12).
- **Sysutil + LV2 supplement** (`libdmux.md`,
  `libsysutil_oskdialog_ext.md`, `libsysutil_search.md`,
  `libcrashdump.md`): `libdmux` (20), `libsysutil_oskdialog_ext` (17),
  `libsysutil_search` (21), `libcrashdump` (2).
- **`docs/sdk/README.md`** indexes the per-library reference docs.
  Each per-library doc lists the function table, error codes,
  initialisation lifecycle, and Notable ABI quirks (`size_t`-as-
  `uint32_t` in caller-allocated structs, required sysmodule load
  order, async init pump, callback non-NULL contracts,
  late-firmware-only entries) so shipped behaviour is documented
  directly.

`sdk/include/cell/sysmodule.h` grows the constants required to load
each library (DMUX/DMUX_PAMF/DMUX_AL, ATRAC3+ / ATRAC3MULTI,
ADEC_CELP / ADEC_CELP8, FIBER, SAIL_REC, GIF_DEC, plus the existing
PAMF / ATRAC3PLUS already present).  PRXPTR audit applied across all
new headers — pointer fields in caller-allocated structs that cross
the SPRX boundary carry `ATTRIBUTE_PRXPTR`, and width-sensitive
typedefs (`size_t`, `time_t`) declared as `uint32_t` to match the
in-SPRX layout.

### SDK — `cellGcmSetFragmentProgramParameter` correctness fixes

Two crashes in the FP-uniform patcher predating the matrix work, both
RPCS3 access-violation regressions:

- **Writes against `.rodata`.**  The patcher used to write FP uniform
  values into the read-only embedded `CgBinaryProgram` blob bundled
  with the .text section, instead of into the writable RSX local
  memory copy at `cfg.localAddress + addrOffset`.  Resolved
  `addrOffset` against the GCM config's `localAddress` so all writes
  land in RSX-visible memory.
- **`embeddedConst==0` early-bail.**  A zero `embeddedConst` offset
  means the parameter has no embedded constants to patch (samplers
  are the canonical case).  The previous check only validated the
  computed pointer (`prog + 0 == prog != NULL`) and proceeded to
  read the .fpo file header as if it were an embed count.  Gate on
  the offset itself, not the computed pointer.

### SDK — `cellGcmSetFragmentProgramParameter` matrix uniforms

Float `matrix4x4` uniforms in fragment programs were silently no-op'd
in the previous implementation: a matrix parent
`CgBinaryParameter` has `embeddedConst=0` and the row leaves at
`pp+1..pp+N` carry the actual ucode patch points, but the patcher
checked the parent's `embeddedConst` and bailed.  Walk the row leaves
gated by `pp->res == 0x0CB8` (the uniform/parameter resource code) to
avoid overmatching shapes — the same matrix type codes appear on
varyings, output colors, and function entries with different `res`
values, and a row-walk on those would land in unrelated parameters'
embed lists and corrupt the FP ucode.  Per-leaf
`var == 0x1006` (CG_UNIFORM) gate inside the walk acts as a defensive
backstop for shaders whose parameter table happens to deviate from
the parent-then-rows layout.

### Samples — `hello-ppu-cellgcm-render-to-texture`

Render-target switch smoke: allocates an off-screen surface from the
RSX local-memory bump allocator, switches the active render target via
`cellGcmSetSurface`, clears it, and reads the cleared bytes back
through the PPU mapping at `cfg.localAddress + offset` to verify the
clear actually landed.  Validates the single-target RTT path
end-to-end (surface registers + clear + pipeline drain + shared-memory
addressing) and documents the PPU/RSX address-space split inline as
shipped reference.

### `rsx-cg-compiler` — VP/FP byte-match expansion

The byte-diff suite against the established Cg compiler at `--O2 --fastmath`
grows from 65/65 to **96/96** byte-identical:

- **FP — compound-discard lowering.**  Two-pass emit (analysis + emit)
  for `IROp::Discard`: the analysis pass records all discard sites with
  their gating conditions; the emit pass walks each site, resolves
  compound `LogicalAnd` conditions to leaf `CmpBinding` entries, and
  emits the full TEX → CMP → MULXC → KIL sequence with correct lane
  masks, `NVFXSR_NONE` CC registers, and post-discard MOV/MULR
  swizzle.  Both `discard_tex_alpha_f` (compound condition) and
  `discard_tex_varying_f` (simple condition with post-discard
  output) now byte-match the established Cg compiler at the full container level.
- **FP — dual-texture discard ordering.**  When a fragment program
  contains two discard sequences gated by tex-LHS comparisons,
  the uniform-load MOV for the *second* discard must precede its
  TEX instruction.  A new `isSubsequentDiscard` flag and
  `emittedTexResults` tracking set ensure the exact instruction
  schedule the reference Cg compiler produces.
- **FP — `VecConstructTexMul` split-write shape.**  Recognises
  `oColor.xyz = tex.xyz * varying.x; oColor.w = tex.w * varying.y`
  and emits a split-write StoreOutput (two MOVs with per-lane masks)
  instead of a single MOV, matching the established Cg compiler's decomposition of
  post-discard output mixing.
- **FP — implicit varying-binding inference.**  Front-end's default-
  binding pass assigns sequential `TEXCOORD<N>` slots to unbound FP
  entry-point inputs in declaration order, skipping any `TEXCOORD<N>`
  already taken by a sibling parameter.  A new `Semantic.inferred`
  flag plumbs through AST → IR → container so the .fpo carries the
  resource code (`0x0c94 + N`) in the parameter table while
  suppressing the semantic *string*.  Closes the gap that blocked
  any FP shader written without explicit per-parameter semantics.
- **FP — alpha-mask if-else lowering.**  Recognises the
  `if (tex.a <= K) oColor = float4(0,0,0,0); else oColor = colorVarying;`
  shape and lowers it to the canonical 3-instruction form:
  `TEX R1.<lane>, f[TC<m>], TEX<m>` + `SLE COND R1.<lane>, c[0].x`
  (with inline scalar literal) + `MOV(EQ.xxxx) R0, f[falseBranch]`.
  The literal-vec4 THEN-branch is *elided* — R0's implicit
  `(0,0,0,0)` default at FP entry plays its role.  Three coupled
  emitter changes land together: pre-stout hoistable-op promotion in
  the if-converter, `CmpBinding::LhsKind::TexResult` in the cmp
  handler, and the tex-LHS schedule in Select StoreOutput emit.
- **FP — `isReferenced=0` for unused entry params.**  `emitFragmentProgramEx`
  now walks every IR instruction's operand list once and records a
  `referencedParamIndices` set on `FpAttributes`; the container reads
  that set instead of defaulting to 1.  Output params (StoreOutput
  keys off semantic, not operand) stay at 1 unconditionally.
- **VP — narrow-type passthroughs.**  `float2` / `float3` outputs emit
  a partial-mask MOV with last-lane-replicated source swizzle
  (e.g. `oTexCoord = inTexCoord` lowers to `MOV o[7].xy, v[8].xyxx`)
  instead of a full `.xyzw` mask.
- **VP — generic `float4(scalar, ..., literal)` constructors.**  Lanes
  are classified as `InputLane` / `ConstLane` / `Literal` and emit
  one MOV per source group, with literals packed top-down from
  `c[467]` into a per-shader pool.  The container emits matching
  `internal-constant-N` parameter-table entries
  (`var=0x1007`, `paramno=0xFFFFFFFE`) with a 16-byte float[4] block
  embedded in the strings region pointed at by `defaultValue` —
  exactly the layout the established compiler produces.
- **VP — chained `mul(matrix, X)` with temp ping-pong.**  Prior
  matvecmul results materialise into temp registers; the temp is
  recycled after the next chain step so we ping-pong R0 → R1 → R0
  instead of cascading R0 → R1 → R2.  Includes a DPH-fold path 2
  for `mul(M, float4(in.x, in.y, 0, 1))` when the W lane is a
  literal `1.0f`.
- **VP/FP — `: register(BANK<N>)` explicit register binding.**  Front-
  end parses the trailing `register(...)` clause on uniform / param
  declarations and threads an `explicitRegisterBank` + `explicitRegisterIndex`
  field through AST → IR → container so the param table writes the
  user-requested const-bank slot instead of the default allocator pick.

### GCM — cellGcm path coverage and shader-pipeline migration

- **`libgcm_cmd` cellGcmCg* / cellGcmSet* helpers.**
  `cellGcmSetVertexProgramParameter`,
  `cellGcmSetFragmentProgramParameter`, and the missing CG parameter-
  mutator entry points implemented in `sdk/libgcm_cmd/src/gcm_cg.c`.
- **`cellGcmSetVertexProgram` literal-pool upload.**  The inline
  emitter in `gcm_cg_bridge.h` now walks the param table for entries
  flagged with `paramno == 0xFFFFFFFE` (the internal-constant marker)
  and uploads each one through `NV40TCL_VP_UPLOAD_CONST_ID`.
  Without this, shaders that read literal values via the const bank
  (e.g. `float4(in.x, in.y, 0, 1)`) draw against stale const-bank
  state.
- **GCM samples migrated to rsx-cg-compiler.**  `hello-ppu-cellgcm-{blend,
  cube, textured-cube, triangle, quad, sysmenu}` switch off cgcomp +
  the legacy `rsx*Program*` walkers and onto rsx-cg-compiler +
  the cellGcmCg* / cellGcmSet* path that parses the
  `CgBinaryProgram` layout.  Vertex-attribute indices come from
  `cellGcmCgGetParameterResource(...) - CG_ATTR0` instead of hard-
  coded `GCM_VERTEX_ATTRIB_*` slots.  `vp-loop` stays on cgcomp
  pending MAD-fusion + interleaved emit ordering.
- **`hello-ppu-cellgcm-alpha-mask` validation sample.**  Exercises
  rsx-cg-compiler's two newest FP emitter features end-to-end
  through `ps3_add_cg_shader_rsxcgc` + `cellGcmCgInitProgram` —
  per-corner-coloured fullscreen quad with a circular alpha-mask
  hole punched from a 64×64 procedural texture.
- **`libdbgfont` compiles shaders at build time.**  Drops the
  committed `dbgfont_shaders.c` blob in favour of a Makefile pipeline
  that re-derives `.vpo` / `.fpo` from `.vcg` / `.fcg` sources via
  rsx-cg-compiler → bin2s → as → ar.  `dbgfont.c` switches off the
  legacy `rsx*Program*` walkers and onto the cellGcmCg* / cellGcmSet*
  API.  The fragment shader is rewritten off the split-write else
  (`oColor.rgb = ...; oColor.a = ...`) and onto a single
  `oColor = color` write so rsx-cg-compiler's alpha-mask if-convert
  matches the established compiler byte-for-byte.

### SDK — SPURS JOB CHAIN runtime

End-to-end `cellSpursJobMain2` bring-up: `samples/spurs/hello-spu-job`
runs cleanly in RPCS3.

- **SPU toolchain — `-mspurs-job` / `-mspurs-job-initialize` /
  `-mspurs-task` driver flags.**  Patches against binutils 2.42 +
  GCC 9.5.0 add a `spu_elf_set_spurs_job_type()` setter on the SPU
  ELF backend, three new `--spurs-job*` long options on `ld`, and
  matching `-m` driver flags in GCC's `spu.opt` whose `LINK_SPEC` rules
  forward them.  Stock SPU GCC + binutils emit `e_flags=0` (treated as
  "unspecified" and rejected by jobbin2 packaging); the new flags emit
  `e_flags=1` / `2` / `3` natively, retiring the post-link byte-hack.
- **`sdk/libspurs_job/`** ships a `_start` trampoline (the canonical
  4-instruction xori-pair signature followed by `bin2` magic at
  LS 0x20 — required by the JM2 dispatcher's deferred validator),
  `cellSpursJobInitialize` PIC bss-clear, `spurs_job.ld` linker
  script with `.before_text` at LS 0 and 16-byte end-padding, plus
  install drops to `$(PS3DK)/spu/{lib,ldscripts,include/cell/spurs}`.
- **`cmake/ps3-self.cmake`** grows a `JOBBIN` flag on `ps3_add_spu_image`
  that runs `spu-elf-objcopy -O binary` on the linked SPU ELF and
  bin2s-embeds the resulting flat raw image (the dispatcher consumes
  raw bytes, not an ELF wrapper — embedding the linked ELF parks
  `\x7fELF` at LS 0 and trips `JOB_DESCRIPTOR`).
- **PPU header surface.**  14 new headers under `cell/spurs/`:
  `error.h`, `exception_types.h`, `job_chain.h`, `job_chain_types.h`,
  `job_commands.h`, `job_descriptor.h`, `job_guard.h`, `version.h`,
  plus `cell/sync/barrier.h`, `cell/padfilter.h`,
  `sys/spu_initialize.h`, `sys/spu_utility.h`.
- **`docs/abi/spurs-job-entry-point.md`** is the normative ABI spec:
  ELF identity (e_flags semantics), section layout, `_start`
  trampoline byte signature, register-passing convention, required
  symbols, `binaryInfo[0..3]` as the high-32 bits of the 64-bit
  `eaBinary` union (NOT a magic word), the LS 0x20 `bin2` magic.

### SDK — SPURS JOB QUEUE runtime

`samples/spurs/hello-spurs-jq` runs end-to-end: 6 jobs, 2 SPUs,
semaphore-driven sync, clean shutdown.

- **`sdk/libspurs_jq/`** ships the cooperative-scheduler entry-point
  surface (53 entry points covering info / open / close / push
  variants / port lifecycle / scheduler / hash-check / trace-dump /
  semaphore / wait-signal), a `cellSpursJobMain2` wrapper that runs
  `__initialize → cellSpursJobQueueMain (user) → __finalize`, and
  the with-CRT `_start` trampoline carrying the `JOBCRT Ver13` magic
  at offset 0x20 of `.before_text` plus ADDR32 relocations to
  `_end` / `__bss_start` (the JQ kernel reads BSS clear range from
  these).  A `__job_start` wrapper runs
  `_cellSpursJobCrtAuxInitialize → _init → cellSpursJobMain2 →
  __do_atexit → _fini → _cellSpursJobCrtAuxFinalize` on every
  per-job invocation.
- **`cmake/ps3-self.cmake` `JOBBIN_WRAP` flag** runs
  `spu_elf-to-ppu_obj.exe --format=jobbin2` (under wine) on the linked
  SPU ELF, producing the wrapped `jobbin2` blob (256-byte ELF header
  prefix + LS image bytes — required by the JQ dispatcher; flat raw
  images are rejected) plus a `.spu_image.jobheader` template the
  user copies into `s_job.header`.  Default toolchain lookup probes
  the user-provided host-win32 install paths; both are env / cache-
  var overridable.
- **PPU + SPU job-queue header surface** under `cell/spurs/`:
  `job_queue_define.h` (bracket macros + DPRINTF + RETURN_IF),
  `job_queue_types.h` (opaque containers + enums + pipeline-info +
  exception-handler typedefs), `job_queue.h`, `job_queue2.h`.
- **`--start-group` / `--end-group`** wrapping in `ps3_add_spu_image`
  for multi-lib link lines so cross-archive references (e.g.
  libspurs_job's `_start` referencing libspurs_jq's `cellSpursJobMain2`)
  resolve in one pass.  Single-lib lists go through unwrapped.

### SDK — libspurs SPU runtime expansion

Eleven new SPU-side libspurs entry points added to `libspurs_task.a`,
each byte-equivalent to the system `libspurs.a`:

- **Module getters (round 1):** `cellSpursGetSpursAddress`,
  `cellSpursGetCurrentSpuId`, `cellSpursGetTagId`,
  `cellSpursGetWorkloadId`, `cellSpursGetSpuCount`.  Plain volatile
  LS reads at the kernel-populated offsets
  (`0x1c0` / `0x1c8` / `0x1cc` / `0x1dc` / `0x176`).  SPU GCC 9.5
  emits the byte-equivalent `lqa + (rotqbyi) + bi $0` shape.  New
  `samples/spurs/hello-spurs-getters` validates each against the
  runtime spurs pointer / `numSpus`.
- **Dispatch helpers (round 2):** `cellSpursModuleExit`,
  `cellSpursModulePoll`, `cellSpursModulePollStatus`, `cellSpursPoll`,
  `cellSpursGetElfAddress`, `_cellSpursGetIWLTaskId`.  Plain C with
  volatile LS reads + indirect-call casts; build requires
  `-fno-schedule-insns2` for byte-correct sizes.
- **Sync primitives (round 3):** `cellSpursSemaphoreP` (480 B),
  `cellSpursSemaphoreV` (432 B), `cellSpursSendSignal` (464 B),
  `_cellSpursTaskCanCallBlockWait` (152 B),
  `_cellSpursGetWorkloadFlag` (48 B),
  `_cellSpursSendWorkloadSignal` (168 B).  Hand-written `.S` files
  byte-matched against the system `libspurs.a` object disassembly
  via `cmp -l` of `.text` byte slices.  `samples/spurs/hello-spurs-semaphore`
  exercises the producer/consumer P/V path; status reports DONE
  rather than SUCCESS because the BLOCK service round-trip is
  RPCS3-HLE-blocked (taskset PM syscall HLE is `Broken (TODO)`).
- **`docs/abi/libspurs-sync-primitives.md`** captures the binary
  contract: calling convention, cache-line layout, error codes,
  caller obligations re: context save area + `lsPattern`.

### SDK — libsputhread SPU lv2-syscall expansion

Six SPU lv2-syscall wrappers added to `libsputhread.a`, byte-equivalent
to the system library:

- `sys_spu_thread_send_event` / `throw_event` / `receive_event` /
  `tryreceive_event` (event-port; `ch28+ch30` mailbox shape;
  `+0x40000000` marker on throw; stop `0x110` / `0x111` on receive
  variants).
- `sys_spu_thread_group_yield` (stop `0x100`),
  `sys_spu_thread_switch_system_module` (stop `0x120`).
- Public surface: `<sys/spu_event.h>` declares the four event-port
  entry points + `EVENT_DATA0_MASK` / `EVENT_PORT_MAX_NUM`;
  `<sys/spu_thread.h>` grows declarations for `group_yield` +
  `switch_system_module`.
- `samples/lv2/hello-event-port-spu/` drives a six-step round-trip
  in RPCS3.

Two byte-match gotchas surfaced and are documented inline: SPU GAS
folds `nop $127` to `nop $0` (use `.long 0x4020007f` for byte-
identical output); `hbrr` branch-hint must sit on the line of the
actual branch, not the line before, for the encoded immediate to
match the system encoding.

### SDK — SPU C++ SIMD class wrappers

14 `simd::` class headers under `sdk/include-spu/{simd,bits/simd_*.h}`:
`bool{2,4,8,16}`, `{u}char16`, `{u}short8`, `{u}int4`, `{u}llong2`,
`float4`, `double2` — each with the full operator set (arith, compare
→ `boolN`, shifts, select, gather/any/all, `[]_idx` lvalue proxy).
Implementation deltas vs. the canonical surface: scalar-extract
fallback for integer `/` and `%` (correctness over throughput);
`spu_cmpgt` / `spu_cmpeq` directly on `vec_double2` (GCC 9.5 builtin
handles double compares natively, no `libsimdmath` cmp dep);
`divf4` / `divd2` for float/double divide.  `samples/spu/hello-spu-simd`
exercises every operator class; nine result groups print expected
values in RPCS3.

### SDK — Cell OS source-compat headers

Surfaced while attempting to build code originally written for older
SDKs unmodified against our toolchain.  None of these are CellOS ABI
changes — they're naming / layout aliases over what we already ship:

- `cell/gcm.h` (was authored in-tree, never installed),
  `simdmath.h` top-level forwarder, `sys/cdefs.h` wrapper exposing
  `CDECL_BEGIN` / `CDECL_END` / `NAMESPACE_LV2_BEGIN` / `_END`,
  `sys/sce_cdefs.h` standalone copy, `sys/event.h` umbrella over
  the LV2 sync split headers, `sysutil/sysutil_common.h` request-id
  defines, `cell/keyboard.h` + `cell/mouse.h` cellKb* / cellMouse*
  alias surfaces over `libio.a`'s PSL1GHT-named entries, four new
  validation samples.
- **`sdk/include-spu/`** picks up `cell/dma.h` (thin DMA helpers
  wrapper), `cell/sync.h`, `cell/sync/barrier.h`, plus
  `vectormath/cpp/vectormath_soa.h` for the Spurs SPU include set
  and a top-level `sdk_version.h` forwarder.  New
  `samples/spu/hello-spu-dma` exercises the surface.
- **SDK header content updates** — enums, structs, inline functions,
  and type aliases added to existing `cell/cell_video_out.h`,
  `cell/cgb.h`, `cell/dbgfont.h`, `cell/gcm.h`,
  `cell/gcm/gcm_cg_bridge.h`, `cell/gcm/gcm_command_c.h`,
  `cell/gcm/gcm_enum.h`, `cell/keyboard.h`, `sys/event.h`,
  `sys/process.h`, `sys/spu_thread.h`, `sys/sys_time.h`,
  `sysutil/sysutil_common.h`, `vectormath/cpp/vectormath_soa.h` so
  existing Cell OS code parses without local edits.

### Tooling — NID stub generator

- **`nidgen` SPRX stub trampoline shape.**  Switches from a frame-
  ful `bctr` tail-call to a frame-less wrapping shape (`bctrl`
  preserving `LR @ sp+24` and `r2 @ sp+40`, no `stdu`).  The
  system `bctr` tail-call breaks on intra-DSO `bl` because PPU
  GCC doesn't restore the TOC after the call; the wrapping shape
  fixes calls with more than 8 arguments through any SPRX boundary
  (libspurs `job_chain` etc.).

### Documentation

- **README** grows a "True 64-bit PPU ABI" section under "Toolchain
  components" explaining the choice to ship a true PPU64 toolchain
  rather than the historical PPU32 setup, and the porting
  implications for code originally written assuming 4-byte naked
  pointers.  Names `ATTRIBUTE_PRXPTR` as the migration path for
  cross-SPRX struct fields and `-fpermissive` as the bridge for
  old-sample `(int)void *` casts.
- **`tools/rsx-cg-compiler/docs/KNOWN_ISSUES.md`** refreshed:
  implicit-varying inference + alpha-mask if-else marked DONE; new
  entries for FP `tex2D` emit gaps and FP arithmetic-lowering for
  non-passthrough writes.
- **`docs/known-issues.md`** updated — known-issue entries
  retired/added across the GCM / SPURS / shader-compiler boundary.

### Tooling — `sprxlinker` cross-build

`scripts/build-host-tools-windows.sh` now vendors libelf 0.8.13
(fossies.org primary, sources.openwrt.org fallback) as a static
cross-built dep and produces a fully-static `sprxlinker.exe`
(412 KB PE32+ x86-64) alongside the other host tools.  Drops the
"skip locally" workaround that punted to the MSYS2 CI path; WSL2 /
native Linux runs of the script now stage the full host-tool set.
Cross-compile quirks documented inline: `ac_exeext` sed-patch for
autoconf-2.13's missing `EXEEXT` support, `-std=gnu89` to keep
GCC 14+ from rejecting the configure probe's K&R `main()`,
`ac_cv_sizeof_{long_long,___int64}=8` overrides so 64-bit ELF
support stays enabled when cross-compiling.

### Build / install layout — canonical stub-archive names

Stub archives now install under their canonical `_stub` filenames
(`libgcm_sys_stub.a`, `libio_stub.a`, `libsysmodule_stub.a`,
`libusbd_stub.a`, etc.) so reference Makefiles that link against
`-lgcm_sys_stub` resolve out of the box.  PSL1GHT-style legacy names
(`libgcm_sys.a`, `libio.a`, `libusb.a`) are retained as symlinks back
to the `_stub` archive, so existing PSL1GHT consumers keep building
without changes.  `cell_video_out.h` switches its forwarders off
PSL1GHT's `videoGetState` etc. and onto `extern` declarations of the
`cellVideoOut*` SPRX trampolines that resolve through
`libsysutil_stub.a`; `sdk.makedef-ppu-gcc.mk` drops its `-lsysutil`
auto-link as part of the same cleanup.

### CI / release infrastructure

- **`build-host-tools-windows.sh`** auto-fetches the PSL1GHT source
  before the geohot/fself build — previously the geohot step ran
  before `ensure_psl1ght_source` and died with "PSL1GHT geohot tools
  source missing" on a clean CI checkout.
- **Windows release packager** stages the complete host-tool set
  (PSL1GHT host tools, geohot/fself, rsx-cg-compiler, sprxlinker,
  `package_finalize`) plus required Python helpers.  `cg.dll` is
  treated as optional rather than required.
- **`release.yml`** grows the matching staging steps, fixes the
  optional-asset path (single missing optional asset no longer fails
  the run), and pulls Python helpers into the Windows release.
- **`extract-release-notes.sh`** new helper pulls the changelog
  entries for the version being released and feeds them straight into
  the GitHub Release body, so tags ship with the matching changelog
  section without manual copy-paste.
- **`CCACHE_DIR=~/.ccache`** pinned across PPU/SPU/cross toolchain
  jobs.  ccache 4.x on the runner defaults to
  `$XDG_CACHE_HOME/ccache` (`~/.cache/ccache`), so builds populated a
  path the `actions/cache@v5` step never saw and the cache step
  skipped saving with "Path Validation".  Pinning the directory keeps
  cache hits across runs.

### Other

- **`hello-spu-job` / `hello-spurs-jq` timeout-exit polish.**
  `sys_process_exit` on JQ halt or sentinel-poll timeout so RPCS3
  closes cleanly when a test fails (no PS-button-out needed).
- **`NOTICE`** updated for the NV_fragment_program reference
  attribution.
- **`tools/docs/coverage.md`** — symbol coverage report committed
  under tracked docs.  Generated by `coverage-report`, diff-by-name
  against the install tree, backed by
  `tools/nidgen/nids/aliases.yaml` for renames.
- **`AGENTS.md`**: project context for automated contributors — the
  same locked-in decisions, status snapshot, workspace layout, and
  house rules.
- **`libdaisy_stub.yaml`** sets `archive_name: daisy` so the
  cell-stub-archive build produces `libdaisy_stub.a` at the canonical
  install path instead of falling back to the library field.

## [v0.4.0] — 2026-04-27

### SDK surface — four new cell-named libraries land at 100% coverage

Headline: 4 stub-only libraries promoted from 0% to 100% in this
release, plus one fully-rounded out.  Aggregate coverage across the
tracked reference export set climbs **46.2% -> ~52.0%** (+254 covered
exports across 5 libraries).

- **libsysutil_stub (cellSysutil PRX) — 174/174.**  Full PRX surface
  through nidgen archive flow; covers `cellVideoOut*` late-SDK
  extensions (DeviceInfo, callbacks, monitor type, cursor-color
  range), `cellMsgDialogOpenSimulViewWarning`, `cellSysCache*`,
  `cellSysconf*`, `cellStorageData*`, `cellSysutilAvc*` (legacy
  voice-chat panel), `cellSysutil*BgmPlayback*`, `cellOskDialog*`
  extension entries, `cellSysutilGame{Exit,PowerOff,Reboot}_I`,
  `cellSysutilGameDataExit/AssignVmc`.  Eight new
  `samples/sysutil/hello-ppu-{videoout-info, syscache, bgm, osk,
  avc, sysconf, storagedata, msgdialog-3d}` exercise the surface.
  AVC signatures cross-checked against the only available
  derived reference (RPCS3's `cellSysutilAvc.{h,cpp}`)
  since the late-firmware headers stripped them.

- **librtc_stub (cellRtc) — 33/33.**  Real-time clock surface:
  calendar conversion (`CellRtcDateTime` <-> `CellRtcTick`),
  arithmetic (add/sub days/hours/seconds), day-of-week / leap-year
  helpers, parse/format ISO-style strings.  New
  `samples/sysutil/hello-ppu-rtc` exercises the round-trip path.

- **libsync_stub (cellSync) — 42/42.**  User-space sync primitives:
  `CellSyncMutex`, `CellSyncBarrier`, `CellSyncRwm`,
  `CellSyncSemaphore`, `CellSyncQueue`, plus the LFQueue family.
  `CellSyncQueue` requires 32-byte and 128-byte alignment to satisfy
  SPRX-side asserts; documented in `cell/sync.h`.  New
  `samples/sysutil/hello-ppu-sync` round-trips each primitive.

- **libsync2_stub (cellSync2) — 32/32.**  Thread-pluggable sync
  layer over any thread library.  RPCS3's HLE is partial — basic
  create/destroy/lock paths work, the thread-pluggability layer is
  incomplete.

- **libsysutil_savedata_extra_stub — 27/27** (and the existing
  `libsysutil_savedata_stub` direct-extern surface filled in).
  39 new entry points exposed as plain externs in
  `cell/sysutil_savedata.h` (legacy v1 entries, the
  `cellSysutilSaveDataExtra` family, `cellSaveDataEnableOverlay`).
  New `samples/sysutil/hello-ppu-savedata-link` is a link-time
  test that pulls every declared symbol so name typos surface as
  link errors rather than runtime ones.  Link line for downstreams:
  `-lsysutil_savedata_stub -lsysutil_savedata_extra_stub -lsysutil`.

### Bug fix — RPCS3 vertex-program upload desync

PSL1GHT's `rsxLoadVertexProgramBlock` historically batched 8
instructions per UPLOAD_INST method packet (count=32 method words).
RPCS3 desyncs on the second consecutive count=32 packet — once a VP
crosses 16 instructions the FIFO trips with `RSX: FIFO error:
possible desync event (last cmd = 0x1c0000d)`.  Real hardware
accepts both shapes; the small-packet form (count=4, one per VP
instruction) is what every established sample program uses, so it's
the empirically-safe option.

- `patches/psl1ght/0009-librsx-vp-upload-count4.patch` rewrites
  `rsxLoadVertexProgramBlock` to emit one count=4 packet per insn.
- `sdk/libgcm_cmd/src/rsx_legacy/commands_impl.h` — matching change
  in the rsx-legacy code path so libgcm_cmd-built emitters stay
  aligned with PSL1GHT.
- `sdk/include/cell/gcm/gcm_cg_bridge.h::cellGcmSetVertexProgram`
  inline emitter rewritten to the same shape; reservation
  recomputed (`3 + N*5 + 6` words instead of `3 + loop*33 + ...`).
- `samples/gcm/hello-ppu-cellgcm-vp-loop` reproduces the failure
  on unpatched PSL1GHT and renders cleanly on patched.

### GCM samples — XMB-pause render-loop yield

PS-menu sluggishness during GCM samples (the symptom previously
tracked as a `hello-ppu-cellgcm-triangle` known-issue) was caused
by the render loop contending with the XMB for the FIFO.  Five
existing GCM samples (chain, laneelision, loops, triangle,
rsx-clear) now switch on the sysutil callback's `DRAWING_BEGIN` /
`SYSTEM_MENU_OPEN` events to set a paused flag, drain the current
frame, and idle until `DRAWING_END` / `SYSTEM_MENU_CLOSE` clear it.
PS-button navigation is now smooth.  The previously-deferred
known issue has been retired from `docs/known-issues.md`.

### Build helpers — `ps3_add_pkg`, `ps3_add_cg_shader_rsxcgc`

- `ps3_add_pkg(target)` wraps `make_self_npdrm` + `sfo.py` + `pkg.py`
  end-to-end, using a default `PARAM.SFO` from
  `cmake/templates/sfo.xml` and an ICON0 from `sdk/assets/`.
- `ps3_add_cg_shader_rsxcgc(target file)` compiles via
  rsx-cg-compiler instead of cgcomp.  Mandatory for samples
  calling `cellGcmCgInitProgram` / `cellGcmCgGetUCode` —
  rsx-cg-compiler emits the `CgBinaryProgram` layout (magic
  0x1b5b/0x1b5c) those helpers walk; cgcomp's `"VP\0\0"` header
  crashes the helper at +28.
- Three GCM samples updated to use the new helpers.  New
  `samples/gcm/hello-ppu-cellgcm-{drawenv,textured-cube,vp-loop}`
  build PKGs and exercise the new paths end-to-end.
- `cmake/ps3-self.cmake` captures `CMAKE_CURRENT_LIST_DIR` at file
  load time so default asset paths resolve relative to the
  toolchain root rather than the caller's CMakeLists.
- `scripts/package-windows-release.sh` stages `cmake/`, `templates/`,
  and `sdk/assets/ICON0.PNG` inside the release tarball so the
  `ps3_add_pkg` defaults work for users who unpack and run
  `cmake -S sample`.

### Other

- `cell/sysmodule.h` — add `CELL_SYSMODULE_SYNC2 = 0x0055`.
- `tools/Cargo.lock` synced to workspace 0.4.0 (was missed in the
  v0.3.0 round).
- Comment-only sweep: rename "smoke test" -> "validation" across
  12 samples and 5 docs to match what the samples actually are
  (end-to-end functional validation, not minimal smoke-tests).

## [v0.3.0] — 2026-04-26

### Sample build system — Makefile → CMake

Every sample under `samples/` now builds via standalone CMake projects;
the per-sample PSL1GHT-style Makefiles + `ppu_rules` / `spu_rules`
include path are gone.  Highlights:

- New `cmake/ps3-ppu-toolchain.cmake` and `cmake/ps3-spu-toolchain.cmake`
  cross-compilation toolchain files.  Each reads `$PS3DEV` / `$PS3DK`
  from the environment, points CMake at the cross-compiler, sets
  defaults that match the legacy `MACHDEP` flag set, and adds the
  SDK include / library search paths.
- New `cmake/ps3-self.cmake` helper module exposing four primitives:
  - `ps3_add_self(<target>)` — strip → sprxlinker → make_self / fself
    post-build chain.  Final `.elf` / `.self` / `.fake.self` artefacts
    land at the sample source directory next to `CMakeLists.txt`,
    matching the legacy Makefile placement.  Build intermediates stay
    in `cmake-build/`.
  - `ps3_bin2s(<target> <file>)` — embed an arbitrary binary blob into
    the target via the `bin2s` host tool plus a generated header that
    declares the three externs (`<id>` / `<id>_end` / `<id>_size`).
  - `ps3_add_spu_image(<target> NAME <name> SOURCES <files…>
    [LIBS <libs…>])` — compiles SPU sources via `spu-elf-gcc`, embeds
    the resulting LS image into the PPU executable, and surfaces it
    under the `<name>_bin*` symbol set.  Replaces the legacy `spu/`
    sub-Makefile pattern.
  - `ps3_add_cg_shader(<target> <file>)` — drives `cgcomp` for `.vcg`
    / `.fcg` shaders, then embeds the compiled blob.
- 39 samples ported, including the GCM Cg-shader and Spurs-task
  samples that previously depended on bespoke Makefile-only data and
  SPU sub-trees.
- README, samples README, and the direct-toolchain (no-CMake)
  fallback path all refreshed for the new build flow.

### Windows-host toolchain release pipeline

End-to-end cross-build of the PPU + SPU toolchains from Linux to
`x86_64-w64-mingw32` is now wired into the release workflow:

- New `--host=x86_64-w64-mingw32` mode for
  `scripts/build-ppu-toolchain.sh` and `scripts/build-spu-toolchain.sh`.
  The first pass builds the native Linux compiler so target libraries
  (libgcc, newlib, libstdc++) are available; the second pass reuses
  those target libraries while re-bootstrapping a Windows-hosted
  binutils + GCC + GDB.
- New `scripts/build-host-tools-windows.sh` cross-builds the host
  utilities (`make_self`, `make_self_npdrm`, `package_finalize`,
  `fself`, `rsx-cg-compiler`, plus their static `zlib` / `gmp` /
  `openssl` deps) for Windows.
- New `scripts/package-windows-release.sh` collects the
  Linux-cross-built compilers, the Windows-cross-built host tools,
  and the SDK runtime into a self-contained
  `ps3-sdk-vX.Y.Z-windows-x86_64.zip` plus a `setup.cmd` that exports
  `%PS3DEV%` / `%PS3DK%` / `%PSL1GHT%` and prepends `bin\`,
  `ppu\bin\`, and `spu\bin\` to `%PATH%`.
- `release.yml` grew a `build-toolchain-windows` job (with optional
  opt-in via the `run_toolchain_windows` boolean for non-tag
  `workflow_dispatch` runs) that drives the full cross-build +
  packaging flow on tag pushes.  Native Linux PPU/SPU toolchain
  builds split into two parallel CI jobs sharing a `ccache` cache;
  binutils-mingw and gcc-mingw run as discrete jobs whose outputs
  the `build-toolchain-windows` job stitches together.

### `rsx-cg-compiler` — shader byte-match coverage

The byte-diff suite against `the reference Cg compiler` at `--O2 --fastmath` grows from
59/59 to **65/65** byte-identical:

- **Repeated-add scale-fold (full vec4)** generalises the pattern
  matcher to N=2..64.  The N≤3 path keeps the short MOVH+MAD shape;
  longer chains lower to `MOVH H0; MULR R1 = H0*2; (MADR R1 += H0*2)
  × (K-1); [FENCBR if K odd]; (ADD/MAD) R0[END]`.  Final write picks
  ADD vs MAD by carry parity.  Scalar-lane N≥4 stays capped at 3 —
  `the reference Cg compiler` switches to a DP2R shape there which is documented in
  `KNOWN_ISSUES.md`.
- **Multi-instruction if-only-with-default + N-insn THEN diamonds**
  predicate end-to-end via a new `IROp::PredCarry`.
  `nv40_if_convert` Shape 3 detects the `entry{stout default; brc}
  → then{(compute, stout) × N} → ret` shape and synthesises a chain
  of `PredCarry` ops; the FP emit handler walks the chain, emits
  the SGTRC compare + per-link `MOVR carry; <OP>(NE.x)` pair,
  alternates dst R-temps to land at R0, picks the H-promote register
  to dodge the R0 alias, and inserts FENCBR before the last
  predicated OP for chain length ≥ 2.

### Build correctness — runtime fixes

- `cmake/ps3-ppu-toolchain.cmake` pre-links `librt` so libc's
  `init_metalock` ctor runs before librt's `__glob_file_init` ctor.
  Both share `__attribute__((constructor(105)))` and the legacy
  Makefiles got the right order from explicit `-lrt` in `$(LIBS)`;
  the CMake path inherited only the GCC spec's `--start-group`
  injection, which pulled libc first and made the init path call
  `strdup` → `malloc` → `__libc_auto_lock_allocate` on a still-zero
  metaLock → `abort()`.  Fix lands `init_metalock` at the correct
  `.ctors` slot.
- `cmake/ps3-ppu-toolchain.cmake` drops `-Wl,--gc-sections`.  The
  flag stripped BSS arrays the GCM/sysutil callback path reaches
  via 32-bit EAs (`cellGcmSetFlipHandler` etc.) — the linker has no
  static reference to trace, so the sections were silently
  collected.  PSL1GHT's `ppu_rules` never passed `--gc-sections` for
  the same reason; the SPU side keeps it (LS-image case is bounded).
  Visible symptom on `hello-ppu-cellgcm-cube`: `.bss` collapsed from
  0x40638 to 0x538, and the SELF black-screened in RPCS3.
- `samples/spu/hello-spu` SPU side now reads
  `sysSpuThreadArgument.arg0` (passed via `$3`) instead of `arg1`
  (`$4`) for the done-flag EA, and exits via libsputhread's
  `sys_spu_thread_exit()` — which traps with the LV2-recognised
  `stop 0x102` — instead of the spu-elf default crt0's `stop
  0x2000`, which RPCS3 rejects as a fatal STOP code.
- `samples/sysutil/hello-ppu-png` `configure_file()`s
  `sdk/assets/ICON0.PNG` into `pkg_files/USRDIR/ps3dk.png` at
  CMake-generation time, so direct-boot of the `.self` resolves the
  asset (which the legacy Makefile pkg-build chain copied as a side
  effect, lost in the CMake migration).
- `sdk/libgcm_sys_legacy` callback trampoline saves the caller's
  TOC via the PPC64 ELFv1 stack save area instead of clobbering
  `r31`.  The old form lost the TOC when the wrapped GCM callback
  itself made a function call.
- `scripts/build-ppu-toolchain.sh` patches the bundled GDB
  py-readline build for Python 3.13+ hosts (where the previous
  `_PyOS_ReadlineTState` symbol moved).

### SDK runtime install layout

- `$PS3DK` is now the unified runtime install root for everything
  PSL1GHT and our own SDK ship: `ppu/`, `spu/`, `bin/`, `lib/`,
  `include/`, `samples/`, plus a top-level `setup.cmd`.  The legacy
  `$PSL1GHT` directory remains as a back-compat alias for downstream
  homebrew that still reads it.
- New `scripts/build-runtime-lv2.sh` step inside
  `scripts/build-psl1ght.sh` builds the LV2 CRT objects (`lv2-crt0.o`
  / `lv2-crti.o` / `lv2-crtn.o` / `lv2-sprx.o`) and the linker
  script (`lv2.ld`) into `$PS3DK/ppu/lib/` so the GCC driver's
  `STARTFILE_LV2_SPEC %s` search resolves them ahead of any
  PSL1GHT-stock copies still on disk.
- Default sample `ICON0.PNG` redrawn.

### CI / release infrastructure

- `release.yml` honours a manual workspace-version override on
  `workflow_dispatch` runs so test releases tagged off branches
  don't fail the version-stamp check.
- MSYS2 setup retries up to 3× on transient HTTP 502s during the
  Windows host-tools build.
- Portlibs build falls back through three zlib mirrors (`zlib.net`,
  GitHub release, Sourceforge) so a transient one-mirror outage no
  longer aborts the SDK build.
- `release.yml` pins `CC=<host>-gcc` / `CXX=<host>-g++` alongside
  `CC_FOR_BUILD=gcc` / `CXX_FOR_BUILD=g++` for the mingw cross-build,
  defeating the workflow's global `CC=ccache gcc` setting that
  otherwise leaked into the cross-host probe and made
  `binutils --host=mingw` configure error out at "C compiler cannot
  create executables".
- Bootstrap `git clone` no longer uses `--filter=blob:none` (saves
  the periodic re-clone when later `git archive` calls hit the
  partial-clone slow path).
- `apt` / `dnf` / `pacman` host-deps lists refreshed: `libssl-dev`,
  `libelf-dev` for PSL1GHT host tools.
- Shell scripts marked executable in the git index so fresh clones
  stay runnable on Linux without an explicit `chmod`.
- `vita-cg-compiler` clone references dropped from
  `scripts/bootstrap.sh`; the upstream donor for early `rsx-cg-compiler`
  bring-up is no longer cloned at bootstrap time.

### Known issues

- `samples/gcm/hello-ppu-cellgcm-{triangle,loops,chain,laneelision}`
  render correctly in RPCS3 but stutter PS-button menu navigation —
  same per-frame VP-ucode upload + missing sysutil
  `DRAWING_BEGIN/END` handling carried forward from v0.2.0.

## [v0.2.0] — 2026-04-25

### `rsx-cg-compiler` — major shader-feature expansion

The Cg→NV40 compiler grew from the v0.1.0 stage-4 baseline (46/46
byte-match against the established Cg compiler) to **57/57** byte-match.
Highlights:

- **Static for-loop unroll** in the IR builder.  Recognises
  `for (int i = K; i CMP L; i += k) { … }` shapes (DeclStmt or
  ExprStmt init, increment by ±k, no break/continue), simulates the
  trip count up to a 64-iter cap, and re-runs the body straight-line
  with `nameToValue_[i]` rebound to a fresh integer constant per
  iteration.  Pairs with a hand-wired DCE pass between IR build and
  the existing if-convert pass so dead-store iterations clean up.
- **FP arithmetic-chain ADDR** support.  The NV40 emit path now
  handles `temp + uniform` / `temp + varying` / `temp + temp`
  arithmetic, not just the `(varying, uniform)` lone-add shape.
  Chained `vcol + a + b + c`-style runtime-uniform sums emit the
  full N-instruction MOVH-preload + `R0 = R0 + c[k]` link sequence
  byte-exact against the established compiler.
- **Repeated-add scalar-lane scale fold** (`acc=0; for (i<3) acc+=x;`
  → `MUL 3.0, x`).  CSE collapses the per-iteration swizzle reads;
  algebraic-simplification drops the `0 + x` head; a new scale-fold
  pattern matcher recognises the chained `Add(scale, x)` shape and
  emits a single MAD/MUL with the literal coefficient.
- **VecConstruct lane-elision MOVR** — generalised to 1-, 2-, and
  3-unique-value shapes including zero-skip, `scaledLane` X / Y / Z /
  W, and the FENCBR-bracketed sequence the established compiler emits
  when the scaled lane lives at non-canonical positions.
- **Three new GCM validation samples** that exercise the above features
  end-to-end on hardware:
  `samples/gcm/hello-ppu-cellgcm-{loops,chain,laneelision}` — each
  defaults to `USE_RSX_CG_COMPILER=1` and renders a visibly distinct
  triangle that proves both byte-match and execution.
- New `tools/rsx-cg-compiler/docs/KNOWN_ISSUES.md` documents the
  remaining deferred byte-match cases (variable-trip-count loops,
  multi-instruction if-else diamonds, varying-default if-only).

### SDK surface — `cellFs`

- New `cell/cell_fs.h` + `cell/fs/cell_fs_file_api.h` +
  `cell/fs/cell_fs_errno.h`.  Ships every type
  (`CellFsStat` / `CellFsDirent` / `CellFsUtimbuf` /
  `CellFsDirectoryEntry` / `CellFsRingBuffer` / `CellFsAio` /
  `CellFsDiscReadRetryType`), every `CELL_FS_*` macro, every
  `CELL_FS_ERROR_E*` errno alias (including PS3-specific values like
  `EFPOS` / `ENOTMOUNTED` / `ENOTSDATA` / `EAUTHFATAL` not in
  newlib), and 49 documented `cellFs*` declarations covering file /
  dir / stat / block / truncate / IO-buffer / offset-IO / sdata /
  disc-retry / streaming-read / async-IO surface.
- New `tools/nidgen/nids/cellFs.yaml` (curated) carries all 59 SPRX
  exports — the 49 documented signatures plus 10 NID-only entries
  for symbols stripped from late-firmware public headers but still exported by
  the SPRX (`cellFsAllocateFileArea*WithInitialData`,
  `cellFsTruncate2`, `cellFsArcadeHddSerialNumber`,
  `cellFsRegisterConversionCallback`,
  `cellFsSdataOpenWithVersion`, `cellFsUnregisterL10nCallbacks`,
  etc.).
- `libfs_stub.a` builds via `scripts/build-cell-stub-archives.sh`.
  Coverage: `libfs_stub` jumps **0% → 100%** in
  [docs/coverage.md](docs/coverage.md).
- Verified end-to-end: `samples/sysutil/hello-ppu-cellfs/` round-
  trips a payload through `cellFsOpen → Write → Close → Stat →
  Open(RDONLY) → Read → Close → Unlink` against `/dev_hdd0/tmp/`.
  Every step returns `CELL_FS_OK` in RPCS3; `cellFsStat` reports
  the right `st_size` + `st_mode` (`CELL_FS_S_IFREG | rw-rw-rw-`),
  confirming the struct layout marshals correctly across the SPRX
  boundary.

### Sample suite

Sample count: **34 → 38** green (incl. the four new samples above).

### Known issues

- `samples/gcm/hello-ppu-cellgcm-{triangle,loops,chain,laneelision}`
  render correctly in RPCS3 but stutter the PS-button menu navigation.
  Likely traces to the per-frame VP-ucode upload + missing sysutil
  `DRAWING_BEGIN/END` handling in the canonical flip-immediate
  template (investigation notes are kept outside the repository).

## [v0.1.0] — 2026-04-24

First public, version-tagged snapshot.  Status:

- **PPU toolchain (Phase 1):** binutils 2.42, GCC 12.4.0, newlib 4.4.0,
  GDB 14.2.  Targets `powerpc64-ps3-elf`.  C++17 PPU host runs in RPCS3.
- **SPU toolchain (Phase 2a):** GCC 9.5.0 + binutils 2.42 + newlib 4.4.
  Targets `spu-elf`.  C/C++17 SPU validation samples pass.
- **PSL1GHT (Phase 3):** v3 RFC tree builds clean against the new
  toolchain; one local patch (`patches/psl1ght/0008`) tightens parsing
  for strict C99/C++17.
- **SDK runtime libraries:**
  - `libgcm_cmd`, `libdbgfont`, `libgcm_sys_legacy`, `libio_legacy`,
    `libc_stub`, `liblv2_stub` shipped under `$PS3DK/ppu/lib/`.
  - `libspurs` PPU surface (Spurs2 / Taskset / Taskset2 / event-flag /
    queue / semaphore / barrier / task / workload).
  - `libspurs_task` SPU runtime + linker script — `hello-spurs-task`
    runs end-to-end in RPCS3 (PPU spawns embedded SPU task, SPU DMAs
    a flag back, Taskset Shutdown+Join clean).
  - `libsputhread` SPU lv2-syscall wrappers (event_flag_*, spu_thread_*)
    byte-exact with the system library; full `hello-event-flag-spu`
    end-to-end run.
  - `libc_stub` carries a working `spu_printf` that bypasses RPCS3's
    broken `libc.spu_thread_printf` path.
- **SDK headers:** `cell/{audio,cell_audio_out,cell_video_out,dbgfont,
  gcm,msg_dialog,pad,pngdec,spurs,sysutil,...}` plus `cell/spurs/*`
  sub-surfaces.  Decoupled from PSL1GHT's `ppu-lv2.h` for the parts our
  own samples consume; PSL1GHT remains the back-compat glue layer for
  legacy homebrew.
- **Tools:**
  - `nidgen` — FNID/NID database + reference-format stub archive emitter.
  - `coverage-report` — API-list vs install-tree coverage matrix.
  - `abi-verify` — CellOS Lv-2 ABI conformance checker.  All 8 invariants
    pass on `hello-ppu-abi-check`.
  - `sprx-linker` — fork of `make_self`/`make_fself` companion.
  - `rsx-cg-compiler` — Cg → RSX (NV40) compiler.  46/46 byte-match
    against `the reference Cg compiler` for the stage-4 test corpus.
- **ABI:**
  - Compact 8-byte `.opd` descriptors (`ADDR32 + TLSGD-ABS`) replacing
    the 24-byte ELFv1 layout.  Two-read indirect-call sequence verified
    end-to-end in RPCS3 against decrypted reference SELFs.
  - `ATTRIBUTE_PRXPTR` (32-bit EA) applied to all pointer fields in
    `cell/*` structs that cross the SPRX boundary.
- **Cell OS source builds:** unmodified `basic.cpp` (RSX triangle) and
  `5spu_spurs_without_context` (Spurs class surface) compile against
  this SDK using stock `the reference Cg compiler` shaders, and run in RPCS3.
- **Versioning infrastructure:** this changelog, `scripts/version.sh`,
  `cell/sdk_version.h` install hook, GitHub Releases workflow.

### Release contents

This is a **source-plus-host-tools** release.  Pre-built PPU/SPU
toolchains and the SDK runtime libraries are not yet shipped; users
still bootstrap them via `scripts/bootstrap.sh` + the per-phase build
scripts.  See `docs/VERSIONING.md` for the path to a full
out-of-the-box tarball (target: v0.2.x runtime, v0.3.x toolchain,
v0.4.x Windows host).

Assets attached to this release:

- `ps3-sdk-src-v0.1.0.tar.xz` — curated source tree (`git archive`).
- `ps3-sdk-tools-v0.1.0-linux-x86_64.tar.xz` — host tool binaries:
  `nidgen`, `abi-verify`, `coverage-report`, `sprxlinker`,
  `rsx-cg-compiler`.  Drop into `$PS3DEV/bin/` or anywhere on `$PATH`.
  Dynamic-linked against system libelf/zlib/zstd.
- `ps3-sdk-tools-v0.1.0-windows-x86_64.zip` — the same five host tool
  binaries built for Windows via MSYS2 mingw64.  Statically linked
  against the MinGW-w64 runtime, libelf, zlib, and zstd, so each `.exe`
  is self-contained — no MSYS2 install required on the user's machine.
- Companion `*.sha256` files for each archive.

### Known limitations

- Phase 2b (forward-port SPU back-end to GCC 12+) deferred.
- Phase 4 portlibs surface partially populated.
- Phase 5 Canadian-cross to `x86_64-w64-mingw32` not yet wired.
- GDB 14.2 is PPU-only; SPU combined-debug is orphaned upstream.
- `spu_printf` TTY visibility on RPCS3 still routes through the
  PSL1GHT-shape path; native channel-protocol path works on real HW.

[Unreleased]: https://github.com/FirebirdTA01/PS3_Custom_Toolchain/compare/v0.3.0...HEAD
[v0.3.0]: https://github.com/FirebirdTA01/PS3_Custom_Toolchain/compare/v0.2.0...v0.3.0
[v0.2.0]: https://github.com/FirebirdTA01/PS3_Custom_Toolchain/compare/v0.1.0...v0.2.0
[v0.1.0]: https://github.com/FirebirdTA01/PS3_Custom_Toolchain/releases/tag/v0.1.0
