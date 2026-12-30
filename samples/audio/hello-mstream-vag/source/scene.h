/* scene.h - the music: which sound begins when, how high, how loud and where.
 *
 * Time is counted in periods of 512 samples, 10.7 ms: libmstream mixes one at a time.
 * Nothing here calls the library; tests/sdk/hello-mstream-vag-test.sh plays the scene on the PC. */
#ifndef SCENE_H
#define SCENE_H

#include <stdint.h>

enum { SOUND_PAD, SOUND_PLUCK, SOUND_BASS, SOUNDS };

#define SCENE_STEP    12u                     /* a sixteenth note: 128 ms */
#define SCENE_CHORD   (16u * SCENE_STEP)
#define SCENE_FADE    (8u * SCENE_CHORD)      /* after 16.4 s the last note has begun, and the fade begins */
#define SCENE_END     (9u * SCENE_CHORD)      /* silence */

#define SCENE_VOICES  32                      /* never more at once; the piece needs 30 */
#define SCENE_BEGIN   12                      /* the most that begin in one period */

typedef struct scene_note {
	int      sound;
	int      pitch;                       /* samples of the sound per second */
	float    gain;
	float    pan;                         /* 0 left to 1 right */
	uint32_t life;                        /* periods; 0: to the end of the sound */
} scene_note;

/* Writes the notes that begin in this period and returns how many.  `rate` holds the sample rate
 * of each sound. */
int scene_notes(uint32_t period, const uint32_t rate[SOUNDS], scene_note note[SCENE_BEGIN]);

/* How loud a note is, `age` periods after it began: its gain, and how it rises and falls. */
float scene_gain(const scene_note *note, uint32_t age);

#endif /* SCENE_H */
