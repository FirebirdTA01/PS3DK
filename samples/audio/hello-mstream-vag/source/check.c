/* check.c - see check.h. */
#include "check.h"

#include <string.h>

#include <cell/mstream.h>

#include "echo.h"
#include "sound.h"

#define FADE_IN  PERIOD                /* a stream fades in during its first period */

static int steps(float a) { return (int)(a * 32768.0f + (a < 0.0f ? -0.5f : 0.5f)); }

/* A sound as vag.c decodes it, sample by sample. */
typedef struct reader {
	vag_sound sound;
	int16_t   block[VAG_BLOCK_SAMPLES];
	unsigned  at, left;
} reader;

static int next_sample(reader *r)
{
	if (r->left == 0) {
		if (!vag_next(&r->sound, r->block)) return 0;         /* silence behind the end */
		r->at = 0;
		r->left = VAG_BLOCK_SAMPLES;
	}
	r->left--;
	return r->block[r->at++];
}

const char *check_streams(check_result *r)
{
	static reader want[SOUNDS];
	voice v[SOUNDS];
	const char *why = NULL;
	const vag_sound *pluck = &sounds[SOUND_PLUCK];
	const unsigned samples = pluck->count * VAG_BLOCK_SAMPLES;
	const unsigned end = (samples + PERIOD - 1u) / PERIOD;        /* periods until it has ended */

	ended = 0;
	for (int i = 0; i < SOUNDS; i++) v[i].stream = -1;
	for (int i = 0; i < SOUNDS && !why; i++) {
		memset(&want[i], 0, sizeof want[i]);
		want[i].sound = sounds[i];
		/* 48000 samples a second: each sample of the sound is one of the mix */
		if (voice_start(&v[i], &sounds[i], 48000, CELL_MS_MASTER_BUS) != 0) why = "a stream cannot start";
		else cellMSCoreSetVolume1(v[i].stream, CELL_MS_DRY, (CELL_MS_SPEAKERS)(CELL_MS_SPEAKER_FL + i), CELL_MS_CHANNEL_0, 1.0f);
	}
	for (unsigned t = 0; t < end + 4u && !why && !quit; t++) {
		const float *mix = next_period();
		if (!mix) { why = "the mixer failed"; break; }
		for (unsigned n = 0; n < PERIOD; n++) for (int i = 0; i < SOUNDS; i++) {
			const int d = steps(mix[n * SPEAKERS + (unsigned)i]) - next_sample(&want[i]), a = d < 0 ? -d : d;
			if (t * PERIOD + n < FADE_IN) continue;
			if (a > r->difference) r->difference = a;
			r->compared++;
		}
		if (r->difference > CHECK_MOST) why = "a sample is too far from what vag.c decodes";

		const unsigned done = (t + 1u) * PERIOD;
		if (!why && done < samples) {
			int at = -1, buffer = 0;
			cellMSStreamGetCurrentPlayPos(v[SOUND_PLUCK].stream, &at, &buffer);
			if (at != (int)(done / VAG_BLOCK_SAMPLES * VAG_BLOCK_BYTES)) why = "a wrong position";
			if (ended != 0) why = "a stream ended too early";
			r->positions++;
		}
	}
	if (!why && !quit && ended != 1u) why = "the sound without a loop must end once, and no other";
	for (int i = 0; i < SOUNDS; i++) voice_stop(&v[i]);
	return why;
}

static int is_silent(const float *mix)
{
	for (unsigned n = 0; n < PERIOD * SPEAKERS; n++) if (mix[n] != 0.0f) return 0;
	return 1;
}

/* Fills the whole port with silence.  What sounded may need a period or two to die away. */
static const char *silence(void)
{
	unsigned silent = 0;
	for (unsigned t = 0; t < 2u * PORT_PERIODS && silent < PORT_PERIODS && !quit; t++) {
		const float *mix = next_period();
		if (!mix) return "the mixer failed";
		silent = is_silent(mix) ? silent + 1u : 0;
	}
	return silent == PORT_PERIODS || quit ? NULL : "it does not become silent after the checks";
}

const char *check_echo(int bus, void *line)
{
	const float off[64] = { 0 };
	const unsigned delay = ECHO_SAMPLES / PERIOD;
	const char *why = NULL;
	unsigned first = 0;                    /* the period in which something sounds, counted from 1 */
	voice v;

	v.stream = -1;
	cellMSCoreSetVolume64(bus, CELL_MS_DRY, off);
	if (voice_start(&v, &sounds[SOUND_PLUCK], 48000, bus) != 0) why = "a stream cannot start";
	else cellMSCoreSetVolume1(v.stream, CELL_MS_DRY, CELL_MS_SPEAKER_FL, CELL_MS_CHANNEL_0, 1.0f);
	for (unsigned t = 1; t <= delay + 4u && !why && !quit; t++) {
		const float *mix = next_period();
		if (!mix) { why = "the mixer failed"; break; }
		for (unsigned n = 0; n < PERIOD * SPEAKERS && !first; n++) if (steps(mix[n]) != 0) first = t;
	}
	voice_stop(&v);
	if (!why && !quit && first == 0) why = "the echo is silent";
	if (!why && !quit && first <= delay) why = "the echo comes too early";
	memset(line, 0, ECHO_BYTES);
	return why ? why : silence();
}
