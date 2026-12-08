/* cell/snd3/snd3_internal.h -- low-level internal entry points of libsnd3.a.
 *
 * Note on semantics: these 129 internal symbols (Batches 1-5) are undocumented
 * internal entry points of libsnd3.a with no public specification.  The
 * signatures, private PS3DK_SND3_* backend constants, and PPU
 * software-synthesizer behaviour declared here are our own clean-room design
 * (documented in docs/sdk/libsnd3.md), not the platform's libsynth2/SPU
 * backend.
 */
#ifndef __PS3DK_CELL_SND3_INTERNAL_H__
#define __PS3DK_CELL_SND3_INTERNAL_H__

#include <stddef.h>
#include <stdint.h>
#include <common/sdhd3.h>

#ifdef __cplusplus
extern "C" {
#endif

struct CellSnd3KeyOnParam;
struct CellSnd3RequestQueueCtx;

/* Private constants for our PPU software synthesizer backend (not public
 * CELL_SND3_* ABI macros).  The 256-sample granularity is from the platform
 * documentation. */
#define PS3DK_SND3_MAX_VOICES        128u
#define PS3DK_SND3_SAMPLES_PER_TICK  256u
#define PS3DK_SND3_MAX_BANKS         128u
#define PS3DK_SND3_OFF               0u
#define PS3DK_SND3_ON                1u
#define PS3DK_SND3_OUTPUT_2CH        0u
#define PS3DK_SND3_OUTPUT_4CH        1u
#define PS3DK_SND3_EFFECT_OFF        0u
#define PS3DK_SND3_EFFECT_DELAY      8u
#define PS3DK_SND3_EFFECT_MAX        9u

/* Private voice-state values for our voice manager (not public ABI macros). */
#define PS3DK_SND3_VOICESTATUS_RESERVED       0u
#define PS3DK_SND3_VOICESTATUS_IDLE           1u
#define PS3DK_SND3_VOICESTATUS_NOTEON         2u
#define PS3DK_SND3_VOICESTATUS_BUSY           3u
#define PS3DK_SND3_VOICESTATUS_NOTEOFF        4u
#define PS3DK_SND3_VOICESTATUS_RELEASE        5u
#define PS3DK_SND3_VOICESTATUS_CONTINUE       6u
#define PS3DK_SND3_VOICESTATUS_SUSTAIN        7u
#define PS3DK_SND3_VOICESTATUS_NOTEOFFSUSTAIN 8u
#define PS3DK_SND3_VOICESTATUS_NOTEONSUSTAIN  9u

/* Private SMF sequencer limits & play states (not public CELL_SND3_* ABI macros). */
#define PS3DK_SND3_MAX_SMFS            127u
#define PS3DK_SND3_SMF_MAX_TRACKS      32u
#define PS3DK_SND3_SMF_INFINITY        0xffffffffu
#define PS3DK_SND3_PLAYSTATUS_READY    0u
#define PS3DK_SND3_PLAYSTATUS_PLAY     1u
#define PS3DK_SND3_PLAYSTATUS_STOP     2u
#define PS3DK_SND3_PLAYSTATUS_ERROR    3u

/* Resolved tone + VAG parameters prepared for voice triggering. */
typedef struct Ps3dkSnd3VoiceNoteCommon {
    const void *vag_data;
    uint32_t    vag_size;
    uint32_t    sample_rate;
    uint32_t    is_noise;
    uint32_t    priority;
    uint32_t    group;
    uint32_t    adsr1;
    uint32_t    adsr2;
    uint32_t    bend_lower;
    uint32_t    bend_upper;
    uint16_t    pitch;
    uint16_t    tone_volume;   /* 0 .. 4096 */
    uint8_t     velocity;      /* 0 .. 127 */
    uint8_t     pan;           /* 0 .. 127 */
    uint8_t     pan_ex;        /* 0 .. 127 */
    uint8_t     effect_switch; /* 0 or 1 */
} Ps3dkSnd3VoiceNoteCommon;

/* ---- HD3 sound-bank parser (sdhd3.c) ------------------------------------
 * Precondition: `hd3` must point to at least `hd3_size` readable bytes.
 * Every header, attribute block (8 + attrSize), offset, stride, and index
 * span is checked with overflow-safe 64-bit bounds arithmetic against both
 * the enclosing attribute block and `hd3_size` before dereferencing.
 * Output pointers are left untouched on any error. */

/* Validate an HD3 header ('P3HD') and write its 32-bit version word. */
int32_t _cellSnd3Sdhd3GetVersion(const void *hd3, size_t hd3_size,
                                 uint32_t *version);

/* Look up program `programNumber` (0..127) inside the 'P3PG' attribute. */
int32_t _cellSnd3Sdhd3GetProgramParam(const void *hd3, size_t hd3_size,
                                      uint32_t programNumber,
                                      const CellHd3ProgramParamCtx **out);

/* Look up tone `toneIndex` inside the 'P3TN' attribute. */
int32_t _cellSnd3Sdhd3GetToneParam(const void *hd3, size_t hd3_size,
                                   uint32_t toneIndex,
                                   const CellHd3ToneParamCtx **out);

/* Look up VAG entry `vagIndex` inside the 'P3VA' attribute. */
int32_t _cellSnd3Sdhd3GetVagParam(const void *hd3, size_t hd3_size,
                                  uint32_t vagIndex,
                                  const CellHd3VagParamCtx **out);

/* ---- Pitch, velocity curve, and memory utility (util.c) ----------------- */

/* Convert (center_note, center_fine, note, fine) to a 16-bit pitch ratio
 * (0x1000 == 1.0x, 128 fine units per semitone, clamped to 0..0x3fff). */
int32_t _cellSnd3N2pNote2Pitch(uint16_t center_note, uint16_t center_fine,
                               uint16_t note, int16_t fine, uint16_t *pitch);

/* Inverse of _cellSnd3N2pNote2Pitch: recover (note, fine) from `pitch`. */
int32_t _cellSnd3N2pPitch2Note(uint16_t center_note, uint16_t center_fine,
                               uint16_t pitch, uint16_t *note, uint16_t *fine);

/* Add signed delta `add_pitch` to `base_pitch` with clamping to 0..0x3fff. */
int32_t _cellSnd3CalcAddPitch(uint16_t base_pitch, int32_t add_pitch,
                              uint16_t *out_pitch);

/* Select velocity curve: 0 = linear, 1 = quadratic/exponential. */
int32_t _cellSnd3SetExpVel(uint32_t mode);

/* Map MIDI velocity 0..127 to synthesizer gain 0..0x3fff. */
uint32_t _cellSnd3GetExpVel(uint8_t vel);

/* Byte-copy helper used internally by libsnd3. */
void *_cellSnd3Memcpy(void *dst, const void *src, size_t n);

/* ---- Double-buffered command request queue (queue.c) -------------------- */

/* Bind caller-supplied front and rear queue buffers. */
int32_t _cellSnd3QueBindRequestQue(const struct CellSnd3RequestQueueCtx *queue);

/* Detach the active request queue buffers. */
int32_t _cellSnd3QueUnbindRequestQue(void);

/* Swap front/rear buffers: previously queued writes become readable and the
 * new write buffer is reset to empty. */
int32_t _cellSnd3QueChangeActiveQue(void);

/* Append one framed command (cmd_id + payload bytes) to the active write buffer. */
int32_t _cellSnd3QueAddQue(uint32_t cmd_id, const void *payload,
                           uint32_t payload_size);

/* Read the next command from the active read buffer.
 * Returns CELL_OK when a command was read, 1 when the read buffer is empty,
 * or a negative CELL_SND3_ERROR_* code on invalid arguments. */
int32_t _cellSnd3QueReadQue(uint32_t *cmd_id, void *payload_buf,
                            uint32_t buf_size, uint32_t *out_size);

/* Return the number of unread commands remaining in the active read buffer. */
uint32_t _cellSnd3QueCheckQue(void);

/* ---- PPU software synthesizer backend (com.c) --------------------------- */

/* Initialise our PPU software synthesizer for up to `max_voice` voices
 * (1..PS3DK_SND3_MAX_VOICES) and `samples_flags` (low 16 bits = 256). */
int32_t _cellSnd3ComInit(uint32_t max_voice, uint32_t samples_flags);

/* Shut down the software synthesizer and clear all voice/effect state. */
int32_t _cellSnd3ComExit(void);

/* Bind a VAG ADPCM waveform buffer and source sample rate (Hz) to `voice`. */
int32_t _cellSnd3ComSetVoice(uint32_t voice, const void *vag_data,
                             uint32_t vag_size, uint32_t sample_rate);

/* Configure ADSR envelope registers for `voice`. */
int32_t _cellSnd3ComSetADSR(uint32_t voice, uint32_t adsr1, uint32_t adsr2);

/* Set 16-bit playback pitch ratio (0x1000 == 1.0x) for `voice`. */
int32_t _cellSnd3ComSetPitch(uint32_t voice, uint16_t pitch);

/* Set 2-channel left/right gain (0..0x3fff) for `voice`. */
int32_t _cellSnd3ComSetVolume(uint32_t voice, uint16_t vol_l, uint16_t vol_r);

/* Set 4-channel front/rear left/right gain (0..0x3fff) for `voice`. */
int32_t _cellSnd3ComSetVolumeEx(uint32_t voice, uint16_t vol_fl, uint16_t vol_fr,
                                uint16_t vol_rl, uint16_t vol_rr);

/* Trigger key-on (attack phase, reset ADPCM cursor) on `voice`. */
int32_t _cellSnd3ComSetKeyOn(uint32_t voice);

/* Trigger key-off (release phase) on `voice`. */
int32_t _cellSnd3ComSetKeyOff(uint32_t voice);

/* Enable or disable LFSR noise generator (`clock` 0..63) on `voice`. */
int32_t _cellSnd3ComSetNoise(uint32_t voice, uint32_t enable, uint32_t clock);

/* Read current envelope level (0..0x7fff) for `voice`. */
int32_t _cellSnd3ComGetEnvelope(uint32_t voice, uint16_t *env);

/* Read end-of-sample flag (0 = active, 1 = ended/idle) for `voice`. */
int32_t _cellSnd3ComGetEndFlag(uint32_t voice, uint32_t *end_flag);

/* Configure global delay/feedback wet effect preset (`0..PS3DK_SND3_EFFECT_MAX`),
 * `delay` (0..127), and `feedback` (0..127). */
int32_t _cellSnd3ComSetEffectType(uint32_t effect_type, uint32_t delay,
                                  uint32_t feedback);

/* Set 2-channel wet effect return gain (-0x7fff..0x7fff). */
int32_t _cellSnd3ComSetEffectVolume(int16_t vol_l, int16_t vol_r);

/* Set 4-channel wet effect return gain (-0x7fff..0x7fff). */
int32_t _cellSnd3ComSetEffectVolumeEx(int16_t vol_fl, int16_t vol_fr,
                                      int16_t vol_rl, int16_t vol_rr);

/* Synthesize `samples` (1..256) floating-point PCM frames synchronously on the
 * calling PPU thread into `out_l`, `out_r` (and optionally `out_rl`, `out_rr`). */
int32_t _cellSnd3ComSynth(float *out_l, float *out_r,
                          float *out_rl, float *out_rr, uint32_t samples);

/* ---- Voice management internals (voice.c, 34 symbols) ------------------- */

/* Initialise the voice manager for `max_voice` voices (1..PS3DK_SND3_MAX_VOICES). */
int32_t _cellSnd3VoiceInit(uint32_t max_voice);

/* Mark `voice` reserved (`reserve != 0`, excluded from allocation) or managed (`0`). */
int32_t _cellSnd3VoiceSetReservedVoice(uint32_t voice, uint32_t reserve);

/* Checked reserve-mode setter (`reserve_mode` must be 0 or 1). */
int32_t _cellSnd3VoiceSetReserveMode(uint32_t voice, uint32_t reserve_mode);

/* Allocate the best managed voice for (`priority`, `group`).  Enforces group
 * mutual exclusion when `group != 0`. */
int32_t _cellSnd3VoiceAllocVoice(uint32_t priority, uint32_t group,
                                 uint32_t *voice_out);

/* Resolve HD3 tone + VAG parameters and compute initial pitch/gain/pan.
 * Precondition: `hd3` has at least `hd3_size` readable bytes and `bd3` (when
 * non-NULL) has at least `bd3_size` readable bytes.  VAG offset+size are
 * bounds-checked against `bd3_size` with overflow-safe 64-bit math. */
int32_t _cellSnd3VoiceGetNoteOnCommon(const void *hd3, size_t hd3_size,
                                      const void *bd3, size_t bd3_size,
                                      uint32_t tone_index, uint32_t note,
                                      const struct CellSnd3KeyOnParam *param,
                                      Ps3dkSnd3VoiceNoteCommon *out);

/* Trigger `voice` directly from `tone_index` at `note`. */
int32_t _cellSnd3VoiceNoteOnByTone(uint32_t voice,
                                   const void *hd3, size_t hd3_size,
                                   const void *bd3, size_t bd3_size,
                                   uint32_t tone_index, uint32_t note,
                                   uint32_t key_on_id,
                                   const struct CellSnd3KeyOnParam *param);

/* Trigger `voice` directly from `tone_index` at the tone's center note. */
int32_t _cellSnd3VoiceKeyOnByTone(uint32_t voice,
                                  const void *hd3, size_t hd3_size,
                                  const void *bd3, size_t bd3_size,
                                  uint32_t tone_index, uint32_t key_on_id,
                                  const struct CellSnd3KeyOnParam *param);

/* Allocate a voice for (`program`, `note`) and trigger note-on. */
int32_t _cellSnd3VoiceNoteOn(const void *hd3, size_t hd3_size,
                             const void *bd3, size_t bd3_size,
                             uint32_t program, uint32_t note,
                             uint32_t key_on_id, uint32_t smf_id,
                             uint32_t midi_ch,
                             const struct CellSnd3KeyOnParam *param,
                             uint32_t *voice_out);

/* Key-off a single managed voice (respects sustain hold). */
int32_t _cellSnd3VoiceKeyoff(uint32_t voice);

/* Key-off all managed voices matching (`smf_id`, `midi_ch`, `note`). */
int32_t _cellSnd3VoiceNoteOff(uint32_t smf_id, uint32_t midi_ch, uint32_t note);

/* Key-off all active managed voices. */
int32_t _cellSnd3VoiceAllKeyOff(void);

/* Update voice base pitch (0..0x3fff) and push to synthesizer backend. */
int32_t _cellSnd3VoiceSetPitch(uint32_t voice, uint16_t pitch);
int32_t _cellSnd3VoiceSetVoicePitch(uint32_t voice, uint16_t pitch);

/* Apply 14-bit MIDI pitch bend (`bend` 0..16383, center 8192) to `voice`. */
int32_t _cellSnd3VoiceSetPitchBend(uint32_t voice, int32_t bend);

/* Update voice velocity (0..127) and push recomputed gains to backend. */
int32_t _cellSnd3VoiceSetVelocity(uint32_t voice, uint8_t vel);
int32_t _cellSnd3VoiceSetVoiceVelocity(uint32_t voice, uint8_t vel);

/* Update voice left-right panpot (0..127) and push recomputed gains. */
int32_t _cellSnd3VoiceSetPan(uint32_t voice, uint8_t pan);
int32_t _cellSnd3VoiceSetPanpot(uint32_t voice, uint8_t pan);

/* Update voice front-rear panpot (0..127) and push 4-channel gains. */
int32_t _cellSnd3VoiceSetPanEx(uint32_t voice, uint8_t pan_ex);
int32_t _cellSnd3VoiceSetPanpotEx(uint32_t voice, uint8_t pan_ex);

/* Enable/disable sustain hold (0/1) on `voice`. */
int32_t _cellSnd3VoiceSetSustain(uint32_t voice, uint32_t hold);
int32_t _cellSnd3VoiceSetSustainHold(uint32_t voice, uint32_t hold);

/* Commit queued voice transitions to the synthesizer backend for one tick. */
int32_t _cellSnd3VoiceRefresh(void);

/* Poll backend envelope and end-flag state for all managed voices. */
int32_t _cellSnd3VoiceRefreshEnv(void);

/* Query voice status, envelope, and end flag. */
int32_t _cellSnd3VoiceGetStatus(uint32_t voice, uint32_t *status_out);
int32_t _cellSnd3VoiceGetVoiceStatus(uint32_t voice);
int32_t _cellSnd3VoiceGetEnvelope(uint32_t voice, uint16_t *env_out);
int32_t _cellSnd3VoiceGetEndFlag(uint32_t voice, uint32_t *end_flag_out);
int32_t cellSnd3VoiceGetEndFlag(uint32_t voice);

/* Voice lookup queries by key-on ID, group, MIDI note, or channel. */
int32_t _cellSnd3VoiceGetVoiceByID(uint32_t key_on_id, uint32_t *voices_out,
                                   uint32_t max_out, uint32_t *count_out);
int32_t _cellSnd3VoiceGetVoiceByGroup(uint32_t group, uint32_t *voices_out,
                                      uint32_t max_out, uint32_t *count_out);
int32_t _cellSnd3VoiceGetVoiceByMidi(uint32_t midi_ch, uint32_t note,
                                     uint32_t *voices_out, uint32_t max_out,
                                     uint32_t *count_out);
int32_t _cellSnd3VoiceGetVoiceByChannel(uint32_t midi_ch, uint32_t *voices_out,
                                        uint32_t max_out, uint32_t *count_out);
int32_t _cellSnd3VoiceGetVoiceByChannel2(uint32_t smf_id, uint32_t midi_ch,
                                         uint32_t *voices_out, uint32_t max_out,
                                         uint32_t *count_out);

/* ---- Core sound-bank binding & bounded voice query helpers (core.c) ----- */

/* Register a bounded HD3 + BD3 sound bank for our PPU software synthesizer.
 * Validates the HD3 header upfront and returns the allocated hd3ID (0..127)
 * or a negative CELL_SND3_ERROR_* code.  `bd3` may be NULL with `bd3_size == 0`
 * for noise-only banks. */
int32_t _cellSnd3BindSoundData(const void *hd3, size_t hd3_size,
                               const void *bd3, size_t bd3_size);

/* Unregister a previously bound HD3/BD3 sound bank (`hd3_id` 0..127). */
int32_t _cellSnd3UnbindSoundData(uint32_t hd3_id);

/* Bounded voice-index queries matching (`midi_ch`, `key_on_id`) or `key_on_id`. */
int32_t _cellSnd3GetVoice(uint32_t midi_ch, uint32_t key_on_id,
                          uint32_t *voices_out, uint32_t max_out,
                          uint32_t *count_out);
int32_t _cellSnd3GetVoiceByID(uint32_t key_on_id, uint32_t *voices_out,
                              uint32_t max_out, uint32_t *count_out);

/* ---- SMF sequencer core internals (smf.c, 26 symbols) ------------------- */

/* Initialise or reset the SMF sequencer state (127 slots). */
int32_t _cellSnd3SmfInit(void);

/* Register a bounded Standard MIDI File (Format 0 or 1) against a bound hd3_id.
 * Precondition: `smf` has at least `smf_size` readable bytes.  Returns the
 * allocated smf_id (0..126) or a negative CELL_SND3_ERROR_* code. */
int32_t _cellSnd3SmfBindSmf(const void *smf, size_t smf_size, uint32_t hd3_id);

/* Unregister `smf_id` (forcibly releasing any active voices it owns). */
int32_t _cellSnd3SmfUnbindSmf(uint32_t smf_id);

/* Re-associate an existing `smf_id` with a bound `hd3_id` (and its current
 * bank generation), recovering PLAYSTATUS_ERROR back to PLAYSTATUS_READY. */
int32_t _cellSnd3SmfSetHdId(uint32_t smf_id, uint32_t hd3_id);

/* Advance `smf_id` by one audio granularity tick (256 samples at 48 kHz). */
int32_t _cellSnd3SmfAtick(uint32_t smf_id);

/* Start 2ch or 4ch playback (play_count >= 1 or PS3DK_SND3_SMF_INFINITY). */
int32_t _cellSnd3SmfPlay(uint32_t smf_id, uint32_t play_vel,
                         uint32_t play_pan, uint32_t play_count);
int32_t _cellSnd3SmfPlayEx(uint32_t smf_id, uint32_t play_vel,
                           uint32_t play_pan, uint32_t play_pan_ex,
                           uint32_t play_count);

/* Stop (rewinds to start -> READY), pause (clears sustain & silences -> STOP),
 * or resume from pause (-> PLAY). */
int32_t _cellSnd3SmfStop(uint32_t smf_id);
int32_t _cellSnd3SmfPause(uint32_t smf_id);
int32_t _cellSnd3SmfResume(uint32_t smf_id);

/* Query current private PS3DK_SND3_PLAYSTATUS_* state or channel keyOnID. */
int32_t _cellSnd3SmfGetPlayStatus(uint32_t smf_id);
int32_t _cellSnd3SmfGetKeyonID(uint32_t smf_id, uint32_t midi_ch,
                               uint32_t *key_on_id_out);

/* Live SMF performance velocity, panpot, 4ch panpotEx, and signed pitch offset. */
int32_t _cellSnd3SmfSetPlayVelocity(uint32_t smf_id, uint32_t play_vel);
int32_t _cellSnd3SmfGetPlayVelocity(uint32_t smf_id);
int32_t _cellSnd3SmfSetPlayPanpot(uint32_t smf_id, uint32_t play_pan);
int32_t _cellSnd3SmfGetPlayPanpot(uint32_t smf_id);
int32_t _cellSnd3SmfSetPlayPanpotEx(uint32_t smf_id, uint32_t play_pan_ex);
int32_t _cellSnd3SmfGetPlayPanpotEx(uint32_t smf_id);
int32_t _cellSnd3SmfSetPlayPitch(uint32_t smf_id, int32_t add_pitch);
int32_t cellSnd3SMFSetPlayPitch(uint32_t smfID, int32_t addPitch);

/* Signed tempo delta (microseconds per quarter note, clamped 1..0x00ffffff)
 * and current effective tempo query. */
int32_t _cellSnd3SmfAddTempo(uint32_t smf_id, int32_t add_tempo);
int32_t _cellSnd3SmfGetTempo(uint32_t smf_id);

/* Channel mute controls: bit `ch` = 1 means muted (silences active voices on
 * muted channels immediately and suppresses new notes until unmuted). */
int32_t _cellSnd3SmfSetChannelMute(uint32_t smf_id, uint32_t midi_ch);
int32_t _cellSnd3SmfResetChannelMute(uint32_t smf_id, uint32_t midi_ch);
int32_t _cellSnd3SmfSetChannelMuteBit(uint32_t smf_id, uint32_t mute_bit);
int32_t _cellSnd3SmfGetChannelMuteBit(uint32_t smf_id, uint32_t *mute_bit_out);

/* ---- Internal core & SMF wrappers (core.c, 33 symbols) ------------------ */

/* Direct internal core wrappers delegating to the public core API. */
int32_t  _cellSnd3Init(uint32_t max_voice, uint32_t samples,
                       struct CellSnd3RequestQueueCtx *queue);
int32_t  _cellSnd3Exit(void);
int32_t  _cellSnd3SetOutputMode(uint32_t mode);
int32_t  _cellSnd3Synthesis(float *out_l, float *out_r,
                            float *out_rl, float *out_rr);
int32_t  _cellSnd3NoteOnByTone(uint32_t hd3_id, uint32_t tone_index,
                               uint32_t note, uint32_t key_on_id,
                               struct CellSnd3KeyOnParam *param);
int32_t  _cellSnd3KeyOnByTone(uint32_t hd3_id, uint32_t tone_index,
                              uint32_t pitch, uint32_t key_on_id,
                              struct CellSnd3KeyOnParam *param);
int32_t  _cellSnd3NoteOn(uint32_t hd3_id, uint32_t midi_ch, uint32_t program,
                         uint32_t note, uint32_t sustain,
                         struct CellSnd3KeyOnParam *param, uint32_t key_on_id);
int32_t  _cellSnd3NoteOff(uint32_t midi_ch, uint32_t note, uint32_t key_on_id);
uint32_t _cellSnd3KeyOffByID(uint32_t key_on_id);
int32_t  _cellSnd3SetSustainHold(uint32_t midi_ch, uint32_t sustain_hold,
                                 uint32_t key_on_id);
int32_t  _cellSnd3SetEffectType(uint16_t effect_type, int16_t return_vol,
                                uint16_t delay, uint16_t feedback);
uint16_t _cellSnd3Note2Pitch(uint16_t center_note, uint16_t center_fine,
                             uint16_t note, int16_t fine);
uint16_t _cellSnd3Pitch2Note(uint16_t center_note, uint16_t center_fine,
                             uint16_t pitch);

/* Direct internal SMF wrappers over the SMF core engine.  Note that
 * _cellSnd3SMFSetPlayChannel / _cellSnd3SMFGetPlayChannel use public
 * playChannelBit polarity (bit ch == 1 => playing / unmuted, 0 => muted). */
int32_t  _cellSnd3SMFBind(const void *smf, size_t smf_size, uint32_t hd3_id);
int32_t  _cellSnd3SMFUnbind(uint32_t smf_id);
int32_t  _cellSnd3SMFPlay(uint32_t smf_id, uint32_t play_vel,
                          uint32_t play_pan, uint32_t play_count);
int32_t  _cellSnd3SMFPlayEx(uint32_t smf_id, uint32_t play_vel,
                            uint32_t play_pan, uint32_t play_pan_ex,
                            uint32_t play_count);
int32_t  _cellSnd3SMFPause(uint32_t smf_id);
int32_t  _cellSnd3SMFResume(uint32_t smf_id);
int32_t  _cellSnd3SMFStop(uint32_t smf_id);
int32_t  _cellSnd3SMFAddTempo(uint32_t smf_id, int32_t add_tempo);
int32_t  _cellSnd3SMFGetTempo(uint32_t smf_id);
int32_t  _cellSnd3SMFSetPlayVelocity(uint32_t smf_id, uint32_t play_vel);
int32_t  _cellSnd3SMFGetPlayVelocity(uint32_t smf_id);
int32_t  _cellSnd3SMFSetPlayPanpot(uint32_t smf_id, uint32_t play_pan);
int32_t  _cellSnd3SMFGetPlayPanpot(uint32_t smf_id);
int32_t  _cellSnd3SMFSetPlayPanpotEx(uint32_t smf_id, uint32_t play_pan_ex);
int32_t  _cellSnd3SMFGetPlayPanpotEx(uint32_t smf_id);
int32_t  _cellSnd3SMFSetPlayPitch(uint32_t smf_id, int32_t add_pitch);
int32_t  _cellSnd3SMFGetPlayStatus(uint32_t smf_id);
int32_t  _cellSnd3SMFSetPlayChannel(uint32_t smf_id, uint32_t play_channel_bit);
int32_t  _cellSnd3SMFGetPlayChannel(uint32_t smf_id, uint32_t *play_channel_bit_out);
int32_t  _cellSnd3SMFGetKeyOnID(uint32_t smf_id, uint32_t midi_ch,
                                uint32_t *key_on_id_out);

#ifdef __cplusplus
}
#endif

#endif /* __PS3DK_CELL_SND3_INTERNAL_H__ */
