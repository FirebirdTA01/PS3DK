/* scene.c - the music.  See scene.h.
 *
 *   chord 0        plucked notes alone, far apart: the echo is easy to hear
 *   chord 1        the bass joins
 *   chord 2        the held chord joins
 *   chords 3 to 7  a plucked note on every step
 */
#include "scene.h"

#define PAD_LIFE    (2u * SCENE_CHORD)        /* two chords pass into each other */
#define BASS_LIFE   (16u * SCENE_STEP)
#define RELEASE     4u                        /* periods: a held note is not cut off */
#define HIGHEST     1000000.0f                /* the library refuses such a pitch; an int still holds it */

/* Semitones above the C of the sounds. */
static const uint8_t chords[4][4] = { { 0, 7, 16, 19 }, { 9, 12, 16, 21 }, { 5, 12, 17, 21 }, { 7, 14, 17, 23 } };
static const uint8_t roots[4] = { 12, 9, 5, 7 };
static const uint8_t melody[8] = { 0, 2, 1, 3, 2, 1, 3, 2 };

/* The pitch for a note `semitones` above the recorded one; `detune` 1.0 leaves it in tune. */
static int pitch(uint32_t rate, uint32_t semitones, float detune)
{
	static const float ratio[12] = { 1.0f, 1.059463f, 1.122462f, 1.189207f, 1.259921f, 1.334840f,
	                                 1.414214f, 1.498307f, 1.587401f, 1.681793f, 1.781797f, 1.887749f };
	const float p = (float)rate * ratio[semitones % 12u] * (float)(1u << (semitones / 12u)) * detune;
	return (int)(p < HIGHEST ? p + 0.5f : HIGHEST);
}

int scene_notes(uint32_t period, const uint32_t rate[SOUNDS], scene_note note[SCENE_BEGIN])
{
	if (period % SCENE_STEP != 0 || period >= SCENE_FADE) return 0;
	const uint32_t step = period / SCENE_STEP, chord = step / 16u, in_chord = step % 16u;
	const uint8_t *tones = chords[chord % 4u];
	int n = 0;

	if (chord >= 2u && in_chord == 0) {
		/* each note twice, a little apart in pitch and place */
		for (uint32_t i = 0; i < 8u; i++)
			note[n++] = (scene_note){ SOUND_PAD, pitch(rate[SOUND_PAD], tones[i / 2u] % 12u, i & 1u ? 1.002f : 0.998f),
			                          0.16f, i & 1u ? 0.85f : 0.15f, PAD_LIFE };
	}
	if (chord >= 1u && in_chord % 8u == 0) {
		for (uint32_t i = 0; i < 2u; i++)
			note[n++] = (scene_note){ SOUND_BASS, pitch(rate[SOUND_BASS], roots[chord % 4u], i ? 1.001f : 0.999f),
			                          0.48f, i ? 0.6f : 0.4f, BASS_LIFE };
	}
	if (chord >= 3u || in_chord % 4u == 0) {
		const uint32_t k = chord >= 3u ? step : step / 4u;
		note[n++] = (scene_note){ SOUND_PLUCK, pitch(rate[SOUND_PLUCK], tones[melody[k % 8u]], 1.0f),
		                          0.36f, k & 1u ? 0.75f : 0.25f, 0 };
	}
	return n;
}

float scene_gain(const scene_note *note, uint32_t age)
{
	if (note->life == 0) return note->gain;       /* a plucked note dies away by itself */
	if (age >= note->life) return 0.0f;
	const float life = (float)note->life, left = life - (float)age;
	float gain = note->gain;
	if (note->sound == SOUND_PAD) {
		const float half = life / 2.0f;
		gain *= (float)age < half ? ((float)age + 1.0f) / half : left / half;
	} else {
		gain *= left / life * left / life;
	}
	return left < (float)RELEASE ? gain * left / (float)RELEASE : gain;
}
