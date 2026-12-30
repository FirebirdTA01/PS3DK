/* The audio port of samples/audio/common for the PC: it asks for the sound and
 * drops it.  See hello-spu-vag-host.c. */
#ifndef FAKE_SND3_AUDIO_OUT_H
#define FAKE_SND3_AUDIO_OUT_H

#include <stdint.h>

typedef int (*snd3_ao_render_fn)(float *l, float *r, void *ctx);
typedef struct snd3_audio_out { struct { uint32_t resyncs; } core; } snd3_audio_out_t;

int snd3_audio_out_open(snd3_audio_out_t *o);
int snd3_audio_out_play(snd3_audio_out_t *o, uint32_t ticks, snd3_ao_render_fn render, void *ctx);
int snd3_audio_out_close(snd3_audio_out_t *o);

#endif /* FAKE_SND3_AUDIO_OUT_H */
