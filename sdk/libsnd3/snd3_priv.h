/* snd3_priv.h -- library-internal helpers shared between libsnd3 translation units.
 * Not installed as a public SDK header.
 */
#ifndef PS3DK_SND3_PRIV_H
#define PS3DK_SND3_PRIV_H

#include <stdint.h>

/* Set (smf_id, midi_ch) metadata on a managed voice slot in voice.c. */
int32_t ps3dk_snd3_voice_set_channel(uint32_t voice, uint32_t smf_id,
                                     uint32_t midi_ch);

#endif /* PS3DK_SND3_PRIV_H */
