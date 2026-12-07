/* cell/snd3/snd3_internal.h -- low-level internal entry points of libsnd3.a.
 *
 * Note on semantics: these 32 symbols are undocumented internal entry points
 * of libsnd3.a with no public specification.  The signatures, private
 * PS3DK_SND3_* backend constants, and PPU software-synthesizer behaviour
 * declared here are our own clean-room design (documented in
 * docs/sdk/libsnd3.md), not the platform's libsynth2/SPU backend.
 */
#ifndef __PS3DK_CELL_SND3_INTERNAL_H__
#define __PS3DK_CELL_SND3_INTERNAL_H__

#include <stddef.h>
#include <stdint.h>
#include <common/sdhd3.h>

#ifdef __cplusplus
extern "C" {
#endif

struct CellSnd3RequestQueueCtx;

/* Private constants for our PPU software synthesizer backend (not public
 * CELL_SND3_* ABI macros).  The 256-sample granularity is from the platform
 * documentation. */
#define PS3DK_SND3_MAX_VOICES        128u
#define PS3DK_SND3_SAMPLES_PER_TICK  256u
#define PS3DK_SND3_EFFECT_OFF        0u
#define PS3DK_SND3_EFFECT_DELAY      8u
#define PS3DK_SND3_EFFECT_MAX        9u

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

#ifdef __cplusplus
}
#endif

#endif /* __PS3DK_CELL_SND3_INTERNAL_H__ */
