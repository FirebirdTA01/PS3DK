/* snd3_priv.h -- library-internal helpers shared between libsnd3 translation units.
 * Not installed as a public SDK header.
 */
#ifndef PS3DK_SND3_PRIV_H
#define PS3DK_SND3_PRIV_H

#include <stddef.h>
#include <stdint.h>

/* Set (smf_id, midi_ch) metadata on a managed voice slot in voice.c. */
int32_t ps3dk_snd3_voice_set_channel(uint32_t voice, uint32_t smf_id,
                                     uint32_t midi_ch);

/* Query a bound HD3/BD3 bank slot and its generation tag in core.c. */
int32_t ps3dk_snd3_core_get_bank(uint32_t hd3_id,
                                 const void **hd3_out, size_t *hd3_size_out,
                                 const void **bd3_out, size_t *bd3_size_out,
                                 uint64_t *gen_out);

/* Query a bound HD3/BD3 bank slot only if its generation matches expected_gen. */
int32_t ps3dk_snd3_core_get_bank_gen(uint32_t hd3_id, uint64_t expected_gen,
                                     const void **hd3_out, size_t *hd3_size_out,
                                     const void **bd3_out, size_t *bd3_size_out);

/* Query current core output mode (PS3DK_SND3_OUTPUT_2CH or 4CH). */
uint32_t ps3dk_snd3_core_get_output_mode(void);

/* Verify backend readiness and voice-count parity (returns CELL_OK or error). */
int32_t ps3dk_snd3_core_check_backend_ready(void);

/* Reset SMF sequencer state on cellSnd3Exit. */
void ps3dk_snd3_smf_reset(void);

/* Advance all active SMF slots by one audio granularity tick during synthesis. */
int32_t ps3dk_snd3_smf_tick_all(void);

/* Query a bound SMF slot's generation and associated HD3 bank metadata. */
int32_t ps3dk_snd3_smf_get_info(uint32_t smf_id, uint64_t *gen_out,
                                uint32_t *hd3_id_out, uint64_t *hd3_gen_out);

/* Verify a bound SMF slot still matches expected_gen (CELL_OK or SMFID). */
int32_t ps3dk_snd3_smf_check_gen(uint32_t smf_id, uint64_t expected_gen);

#endif /* PS3DK_SND3_PRIV_H */
