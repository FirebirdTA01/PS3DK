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
- **Undocumented internal symbols:** The 129 `_cellSnd3*` /
  `cellSnd3VoiceGetEndFlag` / `cellSnd3SMFSetPlayPitch` symbols across
  Batches 1-5 have no public specification; their signatures, private
  `PS3DK_SND3_*` backend constants, and behaviour are our own clean-room
  design documented below. Of the 50 public `cellSnd3*` / `cellSnd3SMF*`
  declarations in `<cell/snd3.h>` (exact signatures from the platform
  documentation), 46 are implemented and 4 (`cellSnd3BindSoundData`,
  `cellSnd3GetVoice`, `cellSnd3GetVoiceByID`, `cellSnd3SMFBind`) are documented
  unsupported compatibility stubs that return `CELL_SND3_ERROR_SYNTH` without
  reading or writing through the opaque `CellSnd3DataCtx` /
  `CellSnd3VoiceBitCtx` / `CellSnd3SmfCtx` pointers.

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

## Batch 2 — Voice Management Internals (34 symbols)

Implemented in `sdk/libsnd3/voice.c` on top of our PPU software synthesizer
(`com.c`), HD3 parser (`sdhd3.c`), and pitch/velocity utilities (`util.c`).
Internal voice states use private `PS3DK_SND3_VOICESTATUS_*` constants (not
public `CELL_SND3_VOICESTATUS_*` ABI values). Entry points that accept `hd3`
and `bd3` buffers take explicit `hd3_size` and `bd3_size` lengths and validate
all HD3 structures and BD3 VAG `(offset, size)` extents with overflow-safe
64-bit bounds checks before dereferencing (leaving output pointers untouched on
error).

| Symbol | Signature | Behaviour & Return Codes |
|---|---|---|
| `_cellSnd3VoiceInit` | `int32_t _cellSnd3VoiceInit(uint32_t max_voice)` | Initialises `1..PS3DK_SND3_MAX_VOICES` voice slots, reconciling each slot against live backend end flags (`BUSY` if still sounding, `IDLE` otherwise). Returns `CELL_OK` or `CELL_SND3_ERROR_PARAM`. |
| `_cellSnd3VoiceSetReservedVoice` | `int32_t _cellSnd3VoiceSetReservedVoice(uint32_t voice, uint32_t reserve)` | Marks `voice` as `RESERVED` (`reserve != 0`) or returns it to managed ownership (`0`), reconciling live backend activity (`BUSY` if still sounding, `IDLE` otherwise). |
| `_cellSnd3VoiceSetReserveMode` | `int32_t _cellSnd3VoiceSetReserveMode(uint32_t voice, uint32_t reserve_mode)` | Checked reserve setter (`reserve_mode` must be `0` or `1`). |
| `_cellSnd3VoiceAllocVoice` | `int32_t _cellSnd3VoiceAllocVoice(uint32_t priority, uint32_t group, uint32_t *voice_out)` | Silences any active voice in `group` (`!= 0`), then picks the lowest-envelope managed voice in candidate state order (`IDLE` -> `RELEASE` -> `NOTEOFF` -> `SUSTAIN` -> `BUSY` -> `NOTEOFFSUSTAIN` -> `NOTEONSUSTAIN` -> `NOTEON` -> `CONTINUE`) whose priority `<= priority`. |
| `_cellSnd3VoiceGetNoteOnCommon` | `int32_t _cellSnd3VoiceGetNoteOnCommon(const void *hd3, size_t hd3_size, const void *bd3, size_t bd3_size, uint32_t tone_index, uint32_t note, const CellSnd3KeyOnParam *param, Ps3dkSnd3VoiceNoteCommon *out)` | Resolves tone and VAG entries from `hd3`/`bd3` (bounds-checked against `hd3_size` and `bd3_size`), validates note range, and computes initial pitch, velocity, pan, panEx, ADSR, and noise mode. |
| `_cellSnd3VoiceNoteOnByTone` | `int32_t _cellSnd3VoiceNoteOnByTone(uint32_t voice, const void *hd3, size_t hd3_size, const void *bd3, size_t bd3_size, uint32_t tone_index, uint32_t note, uint32_t key_on_id, const CellSnd3KeyOnParam *param)` | Triggers `voice` directly at `note` using `tone_index`, enforcing `group != 0` mutual exclusion and queuing `NOTEON`/`CONTINUE` for the next refresh. |
| `_cellSnd3VoiceKeyOnByTone` | `int32_t _cellSnd3VoiceKeyOnByTone(uint32_t voice, const void *hd3, size_t hd3_size, const void *bd3, size_t bd3_size, uint32_t tone_index, uint32_t key_on_id, const CellSnd3KeyOnParam *param)` | Triggers `voice` directly at the tone's own `centerNote`. |
| `_cellSnd3VoiceNoteOn` | `int32_t _cellSnd3VoiceNoteOn(const void *hd3, size_t hd3_size, const void *bd3, size_t bd3_size, uint32_t program, uint32_t note, uint32_t key_on_id, uint32_t smf_id, uint32_t midi_ch, const CellSnd3KeyOnParam *param, uint32_t *voice_out)` | Checks backend readiness and voice-count parity before any allocation or state change, looks up `program`, allocates voice(s) for matching tones covering `note`, records `smf_id`/`midi_ch`/`key_on_id`, and writes `*voice_out`. If a later tone encounters a backend error, returns that error without writing `*voice_out` (any earlier tones already queued in the call remain pending until the next refresh or caller cleanup). |
| `_cellSnd3VoiceKeyoff` | `int32_t _cellSnd3VoiceKeyoff(uint32_t voice)` | Queues key-off on managed `voice`, honouring sustain hold (`SUSTAIN`/`NOTEONSUSTAIN`) or releasing (`NOTEOFF`/`NOTEOFFSUSTAIN`, including clearing `SUSTAIN`/`NOTEONSUSTAIN` once sustain hold is off). |
| `_cellSnd3VoiceNoteOff` | `int32_t _cellSnd3VoiceNoteOff(uint32_t smf_id, uint32_t midi_ch, uint32_t note)` | Applies `_cellSnd3VoiceKeyoff` to all active managed voices matching `(smf_id, midi_ch, note)`. |
| `_cellSnd3VoiceAllKeyOff` | `int32_t _cellSnd3VoiceAllKeyOff(void)` | Clears sustain hold and keys off every active managed voice (including active `SUSTAIN` and pending `NOTEONSUSTAIN` voices). |
| `_cellSnd3VoiceSetPitch` / `_cellSnd3VoiceSetVoicePitch` | `int32_t _cellSnd3VoiceSet[Voice]Pitch(uint32_t voice, uint16_t pitch)` | Updates base pitch (`0..0x3fff`) and forwards to `_cellSnd3ComSetPitch` (`SetVoicePitch` rejects `RESERVED` voices; backend errors propagate without committing). |
| `_cellSnd3VoiceSetPitchBend` | `int32_t _cellSnd3VoiceSetPitchBend(uint32_t voice, int32_t bend)` | Applies 14-bit MIDI pitch bend (`0..16383`, center `8192`) scaled by the tone's bend range; propagates backend errors without committing. |
| `_cellSnd3VoiceSetVelocity` / `_cellSnd3VoiceSetVoiceVelocity` | `int32_t _cellSnd3VoiceSet[Voice]Velocity(uint32_t voice, uint8_t vel)` | Updates velocity (`0..127`) and recomputes 2ch/4ch backend gains; propagates backend errors without committing. |
| `_cellSnd3VoiceSetPan` / `_cellSnd3VoiceSetPanpot` | `int32_t _cellSnd3VoiceSetPan[pot](uint32_t voice, uint8_t pan)` | Updates left-right panpot (`0..127`) and recomputes backend gains; propagates backend errors without committing. |
| `_cellSnd3VoiceSetPanEx` / `_cellSnd3VoiceSetPanpotEx` | `int32_t _cellSnd3VoiceSetPan[pot]Ex(uint32_t voice, uint8_t pan_ex)` | Updates front-rear panpot (`0..127`) and pushes 4-channel gains via `_cellSnd3ComSetVolumeEx`; propagates backend errors without committing. |
| `_cellSnd3VoiceSetSustain` / `_cellSnd3VoiceSetSustainHold` | `int32_t _cellSnd3VoiceSetSustain[Hold](uint32_t voice, uint32_t hold)` | Sets sustain hold (`0`/`1`); clearing hold transitions `SUSTAIN` to `NOTEOFF` and pending `NOTEONSUSTAIN` to `NOTEOFFSUSTAIN`. |
| `_cellSnd3VoiceRefresh` | `int32_t _cellSnd3VoiceRefresh(void)` | Verifies backend readiness/voice count and commits pending `NOTEON`/`CONTINUE`/`NOTEONSUSTAIN`/`NOTEOFFSUSTAIN`/`NOTEOFF` transitions to `_cellSnd3Com*` (cancelling a first note directly to `IDLE` while keying off an already-sounding backend voice on a cancelled retrigger; propagates backend errors without committing failed transitions). |
| `_cellSnd3VoiceRefreshEnv` | `int32_t _cellSnd3VoiceRefreshEnv(void)` | Verifies backend readiness/voice count, polls backend envelopes and end flags, and transitions finished voices back to `IDLE`; propagates backend errors without fabricating `IDLE`. |
| `_cellSnd3VoiceGetStatus` / `_cellSnd3VoiceGetVoiceStatus` | `int32_t _cellSnd3VoiceGet[Voice]Status(...)` | Queries the current private `PS3DK_SND3_VOICESTATUS_*` state of `voice`. |
| `_cellSnd3VoiceGetEnvelope` | `int32_t _cellSnd3VoiceGetEnvelope(uint32_t voice, uint16_t *env_out)` | Reads current backend envelope amplitude (`0..0x7fff`). |
| `_cellSnd3VoiceGetEndFlag` / `cellSnd3VoiceGetEndFlag` | `int32_t [_]cellSnd3VoiceGetEndFlag(...)` | Queries whether `voice` has reached end/idle (`0` active, `1` ended). |
| `_cellSnd3VoiceGetVoiceByID` | `int32_t _cellSnd3VoiceGetVoiceByID(uint32_t key_on_id, uint32_t *voices_out, uint32_t max_out, uint32_t *count_out)` | Enumerates active managed voices matching `key_on_id`. |
| `_cellSnd3VoiceGetVoiceByGroup` | `int32_t _cellSnd3VoiceGetVoiceByGroup(uint32_t group, uint32_t *voices_out, uint32_t max_out, uint32_t *count_out)` | Enumerates active managed voices in mutual-exclusion `group` (`1..127`). |
| `_cellSnd3VoiceGetVoiceByMidi` | `int32_t _cellSnd3VoiceGetVoiceByMidi(uint32_t midi_ch, uint32_t note, uint32_t *voices_out, uint32_t max_out, uint32_t *count_out)` | Enumerates active managed voices matching `(midi_ch, note)`. |
| `_cellSnd3VoiceGetVoiceByChannel` | `int32_t _cellSnd3VoiceGetVoiceByChannel(uint32_t midi_ch, uint32_t *voices_out, uint32_t max_out, uint32_t *count_out)` | Enumerates active managed voices on MIDI channel `midi_ch` (`0..15`). |
| `_cellSnd3VoiceGetVoiceByChannel2` | `int32_t _cellSnd3VoiceGetVoiceByChannel2(uint32_t smf_id, uint32_t midi_ch, uint32_t *voices_out, uint32_t max_out, uint32_t *count_out)` | Enumerates active managed voices matching `(smf_id, midi_ch)`. |

## Batch 3 — Public Core API & Bounded Bank/Query Helpers (32 implemented + 3 unsupported compatibility stubs)

Implemented in `sdk/libsnd3/core.c`: 28 documented public `cellSnd3*` core
functions declared in `<cell/snd3.h>` plus 4 bounded internal helpers
`_cellSnd3BindSoundData`, `_cellSnd3UnbindSoundData`, `_cellSnd3GetVoice`,
`_cellSnd3GetVoiceByID` declared in `<cell/snd3/snd3_internal.h>`. The 3
remaining public declarations taking opaque context pointers
(`cellSnd3BindSoundData`, `cellSnd3GetVoice`, `cellSnd3GetVoiceByID`) are
exported only as **unsupported compatibility stubs** (not counted as
implemented).

- **Deferred request-queue execution:** Sound trigger and voice-control calls
  validate arguments eagerly (including HD3 bank/tone/program validity and
  voice reservation) and enqueue compact command records into the active write
  buffer via `_cellSnd3QueAddQue`. `cellSnd3Synthesis` (2ch) and
  `cellSnd3SynthesisEx` (4ch) verify backend readiness and voice-count parity
  before swapping the queue, drain queued commands in FIFO order, call
  `_cellSnd3VoiceRefresh`, render 256 samples via `_cellSnd3ComSynth`, and poll
  `_cellSnd3VoiceRefreshEnv`. On any backend, queue, or output-mode error,
  caller PCM buffers remain untouched.
- **Generation-tagged bank handles:** Each `_cellSnd3BindSoundData` call assigns
  a monotonic 64-bit generation tag to the bound slot (`0..127`) and each queued
  trigger captures that generation. Unbinding a slot clears its generation, so
  stale queued commands for a previously bound bank are skipped safely even if
  another bank is immediately rebound into the same `hd3ID` slot before
  `cellSnd3Synthesis`.
- **Per-tone metadata on layered programs:** `cellSnd3NoteOn` dispatches each
  covering tone of a program directly, recording each newly allocated voice's
  own base pitch, tone panpot, tone `panEx`, and sustain hold without altering
  any earlier pending voice that happens to share the same `(midiChannel,
  keyOnID)`. `cellSnd3VoiceSetPitch` computes `base_pitch + addPitch` relative
  to the voice's own note/key base pitch (so `addPitch == 0` restores it).
- **Unsupported opaque-context compatibility stubs:** Because
  `CELL_SND3_DATA_CTX_SIZE` and `CELL_SND3_MAX_CORE` are unpublished (and our
  PPU software synthesizer has no `libsynth2` local memory backing
  `synthMemOffset`), `CellSnd3DataCtx` and `CellSnd3VoiceBitCtx` remain opaque
  forward declarations. `cellSnd3BindSoundData`, `cellSnd3GetVoice`, and
  `cellSnd3GetVoiceByID` validate initialization and non-NULL/range arguments
  and then return `CELL_SND3_ERROR_SYNTH` **without dereferencing or writing
  through the opaque pointer**. Callers use the bounded helpers
  `_cellSnd3BindSoundData`, `_cellSnd3GetVoice`, and `_cellSnd3GetVoiceByID`
  instead.
- **Private mode/flag constants:** Mode and boolean arguments use private
  `PS3DK_SND3_OUTPUT_2CH` (`0`), `PS3DK_SND3_OUTPUT_4CH` (`1`),
  `PS3DK_SND3_OFF` (`0`), and `PS3DK_SND3_ON` (`1`) rather than guessing
  unpublished public `CELL_SND3_*` macro values.

| Group | Symbols | Notes |
|---|---|---|
| Lifecycle & output | `cellSnd3Init`, `cellSnd3Exit`, `cellSnd3SetOutputMode`, `cellSnd3Synthesis`, `cellSnd3SynthesisEx` | `cellSnd3Init` rolls back cleanly on partial failure and supplies a 4 KiB default queue when `queue == NULL`; `cellSnd3Exit` always tears down core state and propagates backend/queue errors. |
| Sound banks (implemented) | `cellSnd3UnbindSoundData`, `_cellSnd3BindSoundData`, `_cellSnd3UnbindSoundData` | 128-slot bank table (`CELL_SND3_ERROR_SOUNDDATAFULL` when full); generation-tagged so unbinding (or unbinding + rebinding the same slot) before synthesis skips stale queued commands safely. |
| Triggers & release | `cellSnd3NoteOnByTone`, `cellSnd3KeyOnByTone`, `cellSnd3VoiceNoteOnByTone`, `cellSnd3VoiceKeyOnByTone`, `cellSnd3NoteOn`, `cellSnd3NoteOff`, `cellSnd3KeyOffByID`, `cellSnd3SetSustainHold` | `cellSnd3NoteOn` captures per-tone pitch/pan/panEx/sustain for every voice allocated by a layered program without clobbering earlier pending notes sharing `keyOnID`; `cellSnd3NoteOff` matches `(midiChannel, midiNote, keyOnID)` exactly; `cellSnd3KeyOnByTone`/`VoiceKeyOnByTone` take explicit pitch (`0x0001..0x4000`, clamped to `0x3fff`). |
| Voice controls & queries (implemented) | `cellSnd3VoiceSetReserveMode`, `cellSnd3VoiceSetSustainHold`, `cellSnd3VoiceKeyOff`, `cellSnd3VoiceAllKeyOff`, `cellSnd3VoiceSetPitch`, `cellSnd3VoiceSetVelocity`, `cellSnd3VoiceSetPanpot`, `cellSnd3VoiceSetPanpotEx`, `cellSnd3VoiceSetPitchBend`, `cellSnd3VoiceGetEnvelope`, `cellSnd3VoiceGetStatus`, `_cellSnd3GetVoice`, `_cellSnd3GetVoiceByID` | `cellSnd3VoiceSetPitch` adds signed `addPitch` to the voice's note/key base pitch with 64-bit clamping (`0x0001..0x3fff`); `Panpot`/`PanpotEx` offset the voice's own tone panpot (`PanpotEx` requires 4ch mode); `PitchBend` applies to note-triggered voices. |
| Effects & pitch math | `cellSnd3SetEffectType`, `cellSnd3Note2Pitch`, `cellSnd3Pitch2Note` | `cellSnd3Pitch2Note` packs `(note << 8) | fine`; both pitch utilities work before `cellSnd3Init`. |
| Unsupported compatibility stubs (3) | `cellSnd3BindSoundData`, `cellSnd3GetVoice`, `cellSnd3GetVoiceByID` | Not counted as implemented: opaque `CellSnd3DataCtx` / `CellSnd3VoiceBitCtx` sizes are unpublished; return `CELL_SND3_ERROR_SYNTH` without touching caller memory. Use `_cellSnd3BindSoundData`, `_cellSnd3GetVoice`, `_cellSnd3GetVoiceByID`. |

## Batch 4 — SMF Sequencer Core Internals (26 symbols)

Implemented in `sdk/libsnd3/smf.c` (25 internal `_cellSnd3Smf*` sequencer core
functions plus undocumented `cellSnd3SMFSetPlayPitch`, all declared in
`<cell/snd3/snd3_internal.h>`). All 26 symbols are implemented; private
`PS3DK_SND3_MAX_SMFS` (`127`), `PS3DK_SND3_SMF_MAX_TRACKS` (`32`),
`PS3DK_SND3_SMF_INFINITY` (`0xffffffff`), and `PS3DK_SND3_PLAYSTATUS_*`
(`READY`, `PLAY`, `STOP`, `ERROR`) are our own clean-room constants rather than
guessed public ABI values.

- **Overflow-safe Format 0 & Format 1 SMF parsing:** `_cellSnd3SmfBindSmf`
  takes an explicit `(smf, smf_size)` buffer length and validates `MThd`,
  header length, format (`0` or `1`), track count (`1..32`, format 0 requires
  `1`), positive TPQN division (rejecting SMPTE), every `MTrk` chunk extent,
  and initial VLQ framing with overflow-safe 64-bit bounds checks. Runtime
  stream errors (truncated VLQ, >4-byte VLQ, missing running status, oversized
  Meta/SysEx lengths, truncated channel events) stop the SMF, release its
  voices, transition to `PS3DK_SND3_PLAYSTATUS_ERROR`, and return
  `CELL_SND3_ERROR_SMF`.
- **Exact fixed-point tick scheduling with bounded per-tick work:**
  `_cellSnd3SmfAtick` advances playback by one 256-sample granularity tick at
  48 kHz (`16000 / 3` microseconds) in exact `1 / (3 * tpqn)` microsecond units
  with zero floating-point drift while uncapped, applying mid-song Meta `0x51`
  Set Tempo updates immediately. To prevent pathological tiny high-TPQN /
  min-tempo loops or dense bursts from stalling a tick, per-tick work is
  bounded by a resumable cap of `4096` dispatched events and `4` full-song loop
  wraps per SMF per audio tick: when either cap is reached, the current tick
  returns `CELL_OK`, discards any excess sub-tick remainder, and resumes from
  the next unread event or loop pass on the following tick. `cellSnd3Synthesis`
  and `cellSnd3SynthesisEx` automatically tick all playing SMFs after draining
  the request queue and before `_cellSnd3VoiceRefresh`, propagating any
  `_cellSnd3SmfAtick` failure (including `CELL_SND3_ERROR_SMF`,
  `CELL_SND3_ERROR_HD3ID`, and backend errors) immediately with caller PCM
  buffers left untouched.
- **Generation-tagged bank association, voice isolation, and `keyOnID`
  cross-control:** Every bound SMF captures the generation tag of its `hd3_id`
  sound bank; unbinding or rebinding that bank slot invalidates playback with
  `CELL_SND3_ERROR_HD3ID` (clearing sustain & silencing active voices and
  entering `PLAYSTATUS_ERROR`) until re-associated via `_cellSnd3SmfSetHdId`.
  SMF operations (`Stop`, `Pause`, mute, live controls, and SMF Note Off)
  filter by the SMF slot's private `smf_tag`, so SMF operations never affect
  manual `cellSnd3NoteOn` voices (`smf_id == 0`) even on the same MIDI channel.
  Conversely, `_cellSnd3SmfGetKeyonID` intentionally exposes each `(smf_id,
  midi_ch)` channel's `keyOnID` (`0x534d0000 | (smf_id << 4) | midi_ch`) so
  callers can inspect active SMF voices via `_cellSnd3GetVoice` /
  `_cellSnd3GetVoiceByID` and—when desired—explicitly cross-control them with
  `cellSnd3NoteOff` / `cellSnd3KeyOffByID` / `cellSnd3SetSustainHold` using
  that key; manual notes using distinct application `keyOnID` values remain
  isolated in both directions.
- **Sustain-safe Pause/Stop/Mute, backend preflight, and layered per-tone
  metadata:** Pausing, stopping, unbinding, or muting a channel forcibly clears
  MIDI CC 64 sustain hold and keys off active voices on the affected
  channel(s). Layered multi-tone programs capture per-voice note velocity, base
  pitch, tone pan, and tone `panEx` so live `SetPlayVelocity`, `SetPlayPanpot`,
  `SetPlayPanpotEx`, and `SetPlayPitch` preserve each tone's offsets. Every
  runtime mutator (`Play`, `PlayEx`, `Pause`, `Resume`, `Stop`, `Atick`,
  `SetHdId`, `AddTempo`, mute setters, and live performance setters) preflights
  backend readiness and voice-count parity before mutating SMF state; live
  setters then apply sequential per-voice updates (no mid-loop rollback).
  Teardown entry points (`_cellSnd3SmfUnbindSmf`, `_cellSnd3SmfInit`, and
  `cellSnd3Exit`) are explicit cleanup exceptions that always clear SMF slot
  state even after an external backend shutdown.

| Group | Symbols | Notes |
|---|---|---|
| Lifecycle & banks | `_cellSnd3SmfInit`, `_cellSnd3SmfBindSmf`, `_cellSnd3SmfUnbindSmf`, `_cellSnd3SmfSetHdId`, `_cellSnd3SmfAtick` | 127 SMF slots (`CELL_SND3_ERROR_SMFFULL` when full); `cellSnd3Init`/`Exit` initialise and reset SMF state automatically; `_cellSnd3SmfSetHdId` updates the bank generation and recovers `PLAYSTATUS_ERROR` -> `PLAYSTATUS_READY`; `_cellSnd3SmfUnbindSmf` always clears the slot as a teardown exception. |
| Transport & status | `_cellSnd3SmfPlay`, `_cellSnd3SmfPlayEx`, `_cellSnd3SmfStop`, `_cellSnd3SmfPause`, `_cellSnd3SmfResume`, `_cellSnd3SmfGetPlayStatus`, `_cellSnd3SmfGetKeyonID` | `_cellSnd3SmfPlay` requires 2ch mode; `_cellSnd3SmfPlayEx` requires 4ch mode; `play_count >= 1` or `PS3DK_SND3_SMF_INFINITY`; Pause/Stop/Play/Resume preflight backend readiness before changing state; Pause clears sustain and silences into `STOP`, Resume continues from paused tick. |
| Live performance controls | `_cellSnd3SmfSetPlayVelocity`, `_cellSnd3SmfGetPlayVelocity`, `_cellSnd3SmfSetPlayPanpot`, `_cellSnd3SmfGetPlayPanpot`, `_cellSnd3SmfSetPlayPanpotEx`, `_cellSnd3SmfGetPlayPanpotEx`, `_cellSnd3SmfSetPlayPitch`, `cellSnd3SMFSetPlayPitch` | Preflight backend readiness before mutating state, then apply sequential per-voice updates (no mid-loop rollback); `PanpotEx` requires 4ch mode; `cellSnd3SMFSetPlayPitch` delegates directly to `_cellSnd3SmfSetPlayPitch`. |
| Tempo & channel mute | `_cellSnd3SmfAddTempo`, `_cellSnd3SmfGetTempo`, `_cellSnd3SmfSetChannelMute`, `_cellSnd3SmfResetChannelMute`, `_cellSnd3SmfSetChannelMuteBit`, `_cellSnd3SmfGetChannelMuteBit` | Preflight backend readiness before mutating state; signed tempo delta in microseconds/quarter-note clamped to `1..0x00ffffff`; mute bit `ch == 1` mutes MIDI channel `ch` (silencing active/sustained voices immediately and suppressing new notes until unmuted). |

## Batch 5 — Public SMF API & Internal Core/SMF Wrappers (51 implemented + 1 unsupported compatibility stub)

Implemented in `sdk/libsnd3/core.c` (with per-slot SMF generation tracking in
`sdk/libsnd3/smf.c`), completing all 179 exported symbols of `libsnd3.a`
(**175 implemented symbols + 4 documented unsupported opaque-context
compatibility stubs**; note all 13 public `cellSnd3Voice*` functions were
already shipped in Batch 3):

- **18 implemented public `cellSnd3SMF*` functions (`<cell/snd3.h>`):**
  - Transport and live setters (`cellSnd3SMFPlay`, `cellSnd3SMFPlayEx`,
    `cellSnd3SMFPause`, `cellSnd3SMFResume`, `cellSnd3SMFStop`,
    `cellSnd3SMFAddTempo`, `cellSnd3SMFSetPlayVelocity`,
    `cellSnd3SMFSetPlayPanpot`, `cellSnd3SMFSetPlayPanpotEx`,
    `cellSnd3SMFSetPlayChannel`) preflight backend readiness and validate
    arguments eagerly, capture the SMF slot's monotonic 64-bit generation tag,
    and enqueue commands into the request queue for execution during
    `cellSnd3Synthesis` / `cellSnd3SynthesisEx`.
  - Getters (`cellSnd3SMFGetTempo`, `cellSnd3SMFGetPlayVelocity`,
    `cellSnd3SMFGetPlayPanpot`, `cellSnd3SMFGetPlayPanpotEx`,
    `cellSnd3SMFGetPlayStatus`, `cellSnd3SMFGetPlayChannel`,
    `cellSnd3SMFGetKeyOnID`) return the current applied state immediately
    (unchanged until queued setters are drained during synthesis).
  - `cellSnd3SMFSetPlayChannel` and `cellSnd3SMFGetPlayChannel` use documented
    `playChannelBit` polarity (bits `0..15` = MIDI channels `1..16`, `1` =
    playing / unmuted, `0` = muted; default `0xffff`), translating to the
    internal mute bitmask.
  - `cellSnd3SMFUnbind` tears down the slot (cleanup exception) and returns the
    assigned `smfID` (`>= 0`) on success per the platform documentation.
  - Generation-tagged slot reuse ensures stale queued SMF commands for an
    unbound (or unbound + rebound) slot are skipped safely (`SMFID`), while
    dispatch errors (`HD3ID`, `OUTPUTMODE`, `NOTINIT`, `VOICENUM`, `SMF`,
    `FORMAT`, `SYNTH`) propagate out of `cellSnd3Synthesis` /
    `cellSnd3SynthesisEx` with caller PCM buffers untouched.  A queued SMF
    command's error is returned only after the rest of the queue is drained,
    so commands queued after it (key-offs among them) still apply; `NOTINIT`,
    `FORMAT` and `SYNTH` still stop the drain at once.
- **1 unsupported opaque-context compatibility stub (not counted as
  implemented):** `cellSnd3SMFBind` takes opaque `CellSnd3SmfCtx *` (whose
  platform size macro `CELL_SND3_SMF_CTX_SIZE` is unpublished) and omits the
  SMF buffer length; it validates initialization and non-NULL pointers and
  returns `CELL_SND3_ERROR_SYNTH` without reading or writing through `smfCtx`
  or `smf`. Callers bind bounded `(smf, smf_size, hd3_id)` buffers via
  `_cellSnd3SmfBindSmf` or `_cellSnd3SMFBind`.
- **20 internal `_cellSnd3SMF*` wrappers (`<cell/snd3/snd3_internal.h>`):**
  Direct non-queued wrappers over the SMF core engine (`_cellSnd3SMFBind` takes
  bounded `(smf, smf_size, hd3_id)`, `_cellSnd3SMFUnbind` returns `CELL_OK`,
  and `_cellSnd3SMFSetPlayChannel` / `_cellSnd3SMFGetPlayChannel` use
  `playChannelBit` polarity).
- **13 internal `_cellSnd3*` core wrappers (`<cell/snd3/snd3_internal.h>`):**
  Direct wrappers delegating to the implemented core API (`_cellSnd3Init`,
  `_cellSnd3Exit`, `_cellSnd3SetOutputMode`, `_cellSnd3Synthesis` supporting
  both 2ch when rear pointers are NULL and 4ch when non-NULL,
  `_cellSnd3NoteOnByTone`, `_cellSnd3KeyOnByTone`, `_cellSnd3NoteOn`,
  `_cellSnd3NoteOff`, `_cellSnd3KeyOffByID`, `_cellSnd3SetSustainHold`,
  `_cellSnd3SetEffectType`, `_cellSnd3Note2Pitch`, `_cellSnd3Pitch2Note`).

## Verification

- **Host + PPU tests:** `tests/sdk/libsnd3-1-test.sh`,
  `tests/sdk/libsnd3-2-test.sh`, `tests/sdk/libsnd3-3-test.sh`,
  `tests/sdk/libsnd3-4-test.sh`, and `tests/sdk/libsnd3-5-test.sh` (all invoked
  in `.github/workflows/ci.yml`) build and execute the sample suites and
  focused fault-control suites (`tests/sdk/libsnd3-1-host.c` through
  `tests/sdk/libsnd3-5-host.c`) directly on the host when `cc` is present
  (using `-DATTRIBUTE_PRXPTR=`), and when `PS3DEV` is set verify ILP32/LP64
  `libsnd3.a` symbols, C11/C++17 compilation with 16-byte
  `CellSnd3RequestQueueCtx` static layout asserts, documented public signature
  pins, and the LP64 plain-pointer mutant self-check.
- **Console-safe samples:** each checks its batch in memory (the host suites
  build the same checks), then, in PPU builds only (console or RPCS3), plays a short melody
  through a cellAudio port (`samples/audio/common/`).
  - `samples/audio/hello-snd3-1` exercises all 32 Batch 1 foundation symbols
    in memory, printing `SND3_1_OK checks=<N>`.
  - `samples/audio/hello-snd3-2` exercises all 34 Batch 2 voice-management
    symbols (reservation, priority/state stealing, group mutual exclusion,
    sustain hold, pitch bend, pan/panEx, lookups, and synthesis tick refresh)
    in memory, printing `SND3_2_OK checks=<N>`.
  - `samples/audio/hello-snd3-3` exercises all 32 implemented Batch 3 core API
    symbols (init/exit, caller request queue, 2ch/4ch synthesis, bounded bank
    binding and voice queries, queued triggers/controls/sustain/effects) and
    checks that the 3 unsupported opaque-context compatibility stubs return
    `CELL_SND3_ERROR_SYNTH` without touching caller memory, in memory,
    printing `SND3_3_OK checks=<N>`.
  - `samples/audio/hello-snd3-4` exercises all 26 Batch 4 SMF sequencer core
    symbols (Format 0 & Format 1 playback in 2ch and 4ch modes, pause/resume
    with CC 64 sustain pedal, stop, looping, tempo delta, live velocity/pan/
    panEx/pitch, channel mute controls, keyOnID lookup, and `SetHdId`) purely
    in memory, printing `SND3_4_OK checks=<N>`.
  - `samples/audio/hello-snd3-5` exercises all 51 implemented Batch 5 symbols
    (18 public queued/immediate `cellSnd3SMF*` functions, 20 internal
    `_cellSnd3SMF*` wrappers, and 13 internal `_cellSnd3*` core wrappers) plus
    the non-mutating `cellSnd3SMFBind` compatibility stub in memory, printing
    `SND3_5_OK checks=<N>`; its melody starts through the public
    `cellSnd3SMFPlay`.
