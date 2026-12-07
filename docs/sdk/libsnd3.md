# `libsnd3` — Sound Bank, Queue, and Software Synthesizer

`libsnd3.a` is a PPU static archive (`<cell/snd3.h>`, `<common/sdhd3.h>`,
`<cell/snd3/snd3_internal.h>`) built for both ILP32 and LP64.

## Backend Architecture (Important Differences from Platform `libsynth2`)

Our `_cellSnd3Com*` backend is **our own PPU software synthesizer**, not the
platform's `libsynth2` / SPU design. Applications targeting this library should
be aware of what that means in practice:

- **Output path:** `_cellSnd3ComSynth` renders 2-channel or 4-channel
  floating-point PCM directly into caller-provided buffers on the PPU. It does
  not call `libsynth2`, spawn SPU threads, or open a `cellAudio` port;
  applications either submit those float buffers to `cellAudio` themselves or
  process/inspect them directly in memory.
- **Timing and PPU CPU cost:** Synthesis runs **synchronously on the calling
  PPU thread** during each `_cellSnd3ComSynth` call (256 samples per tick at
  48 kHz) rather than asynchronously on an SPU. Execution time therefore scales
  linearly with the number of active voices on the PPU thread.
- **Effects:** Global wet effects are implemented as a simple stereo/quad
  delay-and-feedback ring buffer on the PPU rather than SPU2 hardware reverb
  DSP.

## ABI Constants and Clean-Room Semantics

- **Documented values kept verbatim:**
  - The 16 error codes `CELL_SND3_ERROR_PARAM` (`0x80310301`) through
    `CELL_SND3_ERROR_OUTPUTMODE` (`0x80310310`) from the platform
    documentation.
  - `CellSnd3KeyOnParam` and `CellSnd3RequestQueueCtx` layouts from the
    platform documentation (`CellSnd3RequestQueueCtx` marks `frontQueue` and
    `rearQueue` with `ATTRIBUTE_PRXPTR` so the record is 16 bytes with offsets
    0, 4, 8, 12 on both ILP32 and LP64 PPU builds, while keeping the
    `-DATTRIBUTE_PRXPTR=` host opt-out).
  - The big-endian HD3/BD3 binary structures (`'P3HD'`, `'P3PG'`, `'P3TN'`,
    `'P3VA'`, version `0x00010000`, `TONE_NOISE = 0xffffffff`, 128 program
    slots) from the platform HD3/BD3 format documentation.
- **Omitted public ABI macros / sized structs:** The platform documentation
  names several public constants and sized wrapper structs without publishing
  their numeric values, and no public source documents them:
  `CELL_SND3_DATA_CTX_SIZE`, `CELL_SND3_SMF_CTX_SIZE`, `CELL_SND3_MAX_CORE`
  (and therefore `CellSnd3DataCtx`, `CellSnd3SmfCtx`, `CellSnd3VoiceBitCtx`),
  `CELL_SND3_OFF`, `CELL_SND3_ON`, `CELL_SND3_INFINITY`, `CELL_SND3_MEM_INT`,
  `CELL_SND3_MEM_EXT`, `CELL_SND3_OUTPUT_2CH`, `CELL_SND3_OUTPUT_4CH`,
  `CELL_SND3_VOICESTATUS_*`, and `CELL_SND3_PLAYSTATUS_*`. Rather than
  inventing ABI values that could disagree with platform headers, they are
  omitted from `<cell/snd3.h>` until authoritative values are available.
- **Undocumented internal symbols:** The 32 `_cellSnd3*` symbols below have no
  public specification; their signatures, private `PS3DK_SND3_*` backend
  constants, and behaviour are our own clean-room design documented below.

## Batch 1 — Foundation Internals (32 symbols)

### 1. HD3 Sound-Bank Parser (`sdk/libsnd3/sdhd3.c`, 4 symbols)

All header offsets and fields are read big-endian byte-by-byte, so validation
works identically on PPU and little-endian hosts. Each entry point takes an
explicit `hd3_size` buffer length: callers must pass a `hd3` pointer with at
least `hd3_size` readable bytes, and the parser validates every header,
attribute block (`8 + attrSize`), offset, stride, and index range using
overflow-safe 64-bit bounds arithmetic against both the enclosing attribute
block and `hd3_size` before dereferencing (leaving output pointers untouched on
error).

| Symbol | Signature | Behaviour & Return Codes |
|---|---|---|
| `_cellSnd3Sdhd3GetVersion` | `int32_t _cellSnd3Sdhd3GetVersion(const void *hd3, size_t hd3_size, uint32_t *version)` | Validates `'P3HD'` magic, block size (`8 + attrSize`), and `hd3_size`, then writes the 32-bit big-endian version word (`0x00010000` for HD3 v1.0). Returns `CELL_OK`, `CELL_SND3_ERROR_PARAM`, or `CELL_SND3_ERROR_FORMAT`. |
| `_cellSnd3Sdhd3GetProgramParam` | `int32_t _cellSnd3Sdhd3GetProgramParam(const void *hd3, size_t hd3_size, uint32_t programNumber, const CellHd3ProgramParamCtx **out)` | Follows `attr_offset[0]` (`'P3PG'`), bounds-checks the `'P3PG'` block and variable-length `CellHd3ProgramParamCtx` (`16 + 4 * toneParamCtx_count`) inside it, rejects `0xffffffff` unused entries, and writes `*out`. |
| `_cellSnd3Sdhd3GetToneParam` | `int32_t _cellSnd3Sdhd3GetToneParam(const void *hd3, size_t hd3_size, uint32_t toneIndex, const CellHd3ToneParamCtx **out)` | Follows `attr_offset[1]` (`'P3TN'`), overflow-checks `index_low..index_high` and `stride` against the `'P3TN'` block and `hd3_size`, rejects all-`0xffffffff` unused slots (while preserving `TONE_NOISE`), and writes `*out`. |
| `_cellSnd3Sdhd3GetVagParam` | `int32_t _cellSnd3Sdhd3GetVagParam(const void *hd3, size_t hd3_size, uint32_t vagIndex, const CellHd3VagParamCtx **out)` | Follows `attr_offset[2]` (`'P3VA'`), overflow-checks `index_low..index_high` and `stride` against the `'P3VA'` block and `hd3_size`, rejects unused slots, and writes `*out`. |

### 2. Pitch, Velocity Curve, and Memory Utility (`sdk/libsnd3/util.c`, 6 symbols)

Self-contained with no `libm` dependency. Pitch uses 16-bit fixed-point ratio
encoding (`0x1000` = 1.0x, 128 fine units per semitone, clamped to `0..0x3fff`).

| Symbol | Signature | Behaviour & Return Codes |
|---|---|---|
| `_cellSnd3N2pNote2Pitch` | `int32_t _cellSnd3N2pNote2Pitch(uint16_t center_note, uint16_t center_fine, uint16_t note, int16_t fine, uint16_t *pitch)` | Converts note + fine offset relative to `(center_note, center_fine)` into a 16-bit pitch ratio. Returns `CELL_OK` or `CELL_SND3_ERROR_PARAM`. |
| `_cellSnd3N2pPitch2Note` | `int32_t _cellSnd3N2pPitch2Note(uint16_t center_note, uint16_t center_fine, uint16_t pitch, uint16_t *note, uint16_t *fine)` | Exact monotone inverse of `_cellSnd3N2pNote2Pitch` via binary search over fine-tune offsets. Returns `CELL_OK` or `CELL_SND3_ERROR_PARAM`. |
| `_cellSnd3CalcAddPitch` | `int32_t _cellSnd3CalcAddPitch(uint16_t base_pitch, int32_t add_pitch, uint16_t *out_pitch)` | Adds signed `add_pitch` to `base_pitch`, clamping to `0..0x3fff`. Returns `CELL_OK` or `CELL_SND3_ERROR_PARAM`. |
| `_cellSnd3SetExpVel` | `int32_t _cellSnd3SetExpVel(uint32_t mode)` | Selects velocity response curve: `0` = linear, `1` = quadratic/exponential (default). Returns `CELL_OK` or `CELL_SND3_ERROR_PARAM`. |
| `_cellSnd3GetExpVel` | `uint32_t _cellSnd3GetExpVel(uint8_t vel)` | Maps MIDI velocity `0..127` to gain `0..0x3fff` using the active curve. |
| `_cellSnd3Memcpy` | `void *_cellSnd3Memcpy(void *dst, const void *src, size_t n)` | Internal byte copy helper; safe no-op when `dst == NULL`, `src == NULL`, or `n == 0`. |

### 3. Double-Buffered Request Queue (`sdk/libsnd3/queue.c`, 6 symbols)

Frames each command as `{uint32_t cmd_id, uint32_t payload_size, uint8_t payload[]}`
(4-byte padded) inside the caller's `frontQueue` / `rearQueue` pair.

| Symbol | Signature | Behaviour & Return Codes |
|---|---|---|
| `_cellSnd3QueBindRequestQue` | `int32_t _cellSnd3QueBindRequestQue(const CellSnd3RequestQueueCtx *queue)` | Binds caller's front and rear buffers (each >= 8 bytes). Returns `CELL_OK`, `CELL_SND3_ERROR_PARAM`, or `CELL_SND3_ERROR_ALREADY`. |
| `_cellSnd3QueUnbindRequestQue` | `int32_t _cellSnd3QueUnbindRequestQue(void)` | Detaches bound buffers and resets queue cursors. Returns `CELL_OK` or `CELL_SND3_ERROR_NOTINIT`. |
| `_cellSnd3QueChangeActiveQue` | `int32_t _cellSnd3QueChangeActiveQue(void)` | Swaps write and read buffers so queued commands become readable and the new write buffer starts empty. Returns `CELL_OK` or `CELL_SND3_ERROR_NOTINIT`. |
| `_cellSnd3QueAddQue` | `int32_t _cellSnd3QueAddQue(uint32_t cmd_id, const void *payload, uint32_t payload_size)` | Appends one command to the active write buffer. Returns `CELL_OK`, `CELL_SND3_ERROR_NOTINIT`, `CELL_SND3_ERROR_PARAM`, or `CELL_SND3_ERROR_REQUESTQUEFULL`. |
| `_cellSnd3QueReadQue` | `int32_t _cellSnd3QueReadQue(uint32_t *cmd_id, void *payload_buf, uint32_t buf_size, uint32_t *out_size)` | Reads the next command from the active read buffer. Returns `CELL_OK` when a record was read, `1` when empty, or negative `CELL_SND3_ERROR_*`. |
| `_cellSnd3QueCheckQue` | `uint32_t _cellSnd3QueCheckQue(void)` | Returns the number of unread commands remaining in the active read buffer (0 if unbound). |

### 4. PPU Software Synthesizer Backend (`sdk/libsnd3/com.c`, 16 symbols)

Self-contained 4-bit PSX/VAG ADPCM + ADSR + 16-bit LFSR noise + stereo/quad
delay-line software synthesizer running synchronously on the PPU at 48 kHz
(`PS3DK_SND3_SAMPLES_PER_TICK` = 256 samples/tick).

| Symbol | Signature | Behaviour & Return Codes |
|---|---|---|
| `_cellSnd3ComInit` | `int32_t _cellSnd3ComInit(uint32_t max_voice, uint32_t samples_flags)` | Initialises `1..PS3DK_SND3_MAX_VOICES` (128) voices with granularity `256` (low 16 bits of `samples_flags`). Returns `CELL_OK`, `CELL_SND3_ERROR_PARAM`, or `CELL_SND3_ERROR_ALREADY`. |
| `_cellSnd3ComExit` | `int32_t _cellSnd3ComExit(void)` | Shuts down synthesizer and zeroes all voice and effect state. Returns `CELL_OK` or `CELL_SND3_ERROR_NOTINIT`. |
| `_cellSnd3ComSetVoice` | `int32_t _cellSnd3ComSetVoice(uint32_t voice, const void *vag_data, uint32_t vag_size, uint32_t sample_rate)` | Binds VAG ADPCM waveform data and source sample rate (`0` defaults to 48000 Hz) to `voice`. |
| `_cellSnd3ComSetADSR` | `int32_t _cellSnd3ComSetADSR(uint32_t voice, uint32_t adsr1, uint32_t adsr2)` | Configures attack/decay/sustain/release parameters for `voice` (`0, 0` selects musical defaults). |
| `_cellSnd3ComSetPitch` | `int32_t _cellSnd3ComSetPitch(uint32_t voice, uint16_t pitch)` | Sets 16-bit pitch ratio (`0x1000` = 1.0x, clamped to `0x3fff`). |
| `_cellSnd3ComSetVolume` | `int32_t _cellSnd3ComSetVolume(uint32_t voice, uint16_t vol_l, uint16_t vol_r)` | Sets 2-channel left/right gain (`0..0x3fff`, zeroes rear gains). |
| `_cellSnd3ComSetVolumeEx` | `int32_t _cellSnd3ComSetVolumeEx(uint32_t voice, uint16_t vol_fl, uint16_t vol_fr, uint16_t vol_rl, uint16_t vol_rr)` | Sets 4-channel front/rear gain (`0..0x3fff`). |
| `_cellSnd3ComSetKeyOn` | `int32_t _cellSnd3ComSetKeyOn(uint32_t voice)` | Resets ADPCM state, enters Attack phase, clears `end_flag`, activates `voice`. |
| `_cellSnd3ComSetKeyOff` | `int32_t _cellSnd3ComSetKeyOff(uint32_t voice)` | Transitions active `voice` into Release phase. |
| `_cellSnd3ComSetNoise` | `int32_t _cellSnd3ComSetNoise(uint32_t voice, uint32_t enable, uint32_t clock)` | Enables/disables LFSR noise generator (`clock` `0..63`) on `voice`. |
| `_cellSnd3ComGetEnvelope` | `int32_t _cellSnd3ComGetEnvelope(uint32_t voice, uint16_t *env)` | Writes current envelope amplitude (`0..0x7fff`). |
| `_cellSnd3ComGetEndFlag` | `int32_t _cellSnd3ComGetEndFlag(uint32_t voice, uint32_t *end_flag)` | Writes `0` while active or `1` when ended/idle. |
| `_cellSnd3ComSetEffectType` | `int32_t _cellSnd3ComSetEffectType(uint32_t effect_type, uint32_t delay, uint32_t feedback)` | Configures global delay/feedback wet effect preset (`0..PS3DK_SND3_EFFECT_MAX`, `delay`/`feedback` `0..127`). |
| `_cellSnd3ComSetEffectVolume` | `int32_t _cellSnd3ComSetEffectVolume(int16_t vol_l, int16_t vol_r)` | Sets 2-channel wet effect return gain. |
| `_cellSnd3ComSetEffectVolumeEx` | `int32_t _cellSnd3ComSetEffectVolumeEx(int16_t vol_fl, int16_t vol_fr, int16_t vol_rl, int16_t vol_rr)` | Sets 4-channel wet effect return gain. |
| `_cellSnd3ComSynth` | `int32_t _cellSnd3ComSynth(float *out_l, float *out_r, float *out_rl, float *out_rr, uint32_t samples)` | Renders `samples` (`1..256`) float PCM frames synchronously on the PPU into `out_l`/`out_r` (and optional `out_rl`/`out_rr` when both non-NULL), clamped to `[-1.0, 1.0]`. |

## Verification

- **Host + PPU test:** `tests/sdk/libsnd3-1-test.sh` (invoked in
  `.github/workflows/ci.yml`) builds and executes both the 70-check sample suite
  and the focused parser/queue overflow control suite
  (`tests/sdk/libsnd3-1-host.c`) directly on the host when `cc` is present
  (using `-DATTRIBUTE_PRXPTR=`), and when `PS3DEV` is set verifies ILP32/LP64
  `libsnd3.a` symbols, C11/C++17 compilation with 16-byte
  `CellSnd3RequestQueueCtx` static layout asserts, and a mutant self-check
  confirming a plain pointer member fails under `-mlp64`.
- **Console-safe CPU-only sample:** `samples/audio/hello-snd3-1` exercises all
  32 symbols purely in memory (HD3 parse, pitch/velocity math, queue swap &
  round-trip, VAG ADPCM + noise + ADSR + 2ch/4ch + delay synthesis into float
  buffers) with no audio port usage, printing `SND3_1_OK checks=<N>` /
  `SND3_1_FAIL`.
