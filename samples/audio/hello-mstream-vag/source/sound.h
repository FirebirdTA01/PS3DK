/* sound.h - what main.c offers to check.c. */
#ifndef SOUND_H
#define SOUND_H

#include <stdint.h>

#include "scene.h"
#include "vag.h"

#define PERIOD    512                 /* samples that the library mixes at a time */
#define PORT_PERIODS  4               /* what the audio port holds: 8 blocks */
#define SPEAKERS  8                   /* one after the other in the mix: left, right, centre, ... */

typedef struct voice {
	int        stream;            /* the library's number, or -1: free */
	scene_note note;
	uint32_t   age;               /* periods */
	const uint8_t *loop;          /* the part that repeats, NULL without one */
	int        loop_size;
} voice;

extern vag_sound sounds[SOUNDS];
extern volatile int quit;             /* set by Quit on the XMB */
extern unsigned ended;                /* streams that have closed themselves at the end of their sound */

/* Opens a stream for `v` that plays `sound` into `bus`, and starts it.  It is silent until it has
 * a volume.  Returns 0, or the error of the library. */
int voice_start(voice *v, const vag_sound *sound, int pitch, int bus);
void voice_stop(voice *v);

/* Waits for the port, mixes one period and runs the callbacks.  Returns PERIOD * SPEAKERS samples, or
 * NULL when the mixer failed. */
const float *next_period(void);

#endif /* SOUND_H */
