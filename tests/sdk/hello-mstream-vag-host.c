/* The scene and the echo of samples/audio/hello-mstream-vag on the PC (hello-mstream-vag-test.sh).
 *
 *   echo                     the SPU effect on the DMA mock
 *   scene PAD PLUCK BASS     the whole piece, mixed here: how many voices, how loud, no jumps, silence
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <cell/mstream_effect.h>

#include "echo.h"
#include "mfc_mock.h"
#include "scene.h"
#include "vag.h"

#define PERIOD 512
#define CHECK(ok, ...) do { if (!(ok)) { printf("FAIL " __VA_ARGS__); printf("\n"); exit(1); } } while (0)

/* ---- the effect, called as the library does ---- */

#define LINE 0x10000u
static CellMSEffect effect;
static uint8_t slot[256] __attribute__((aligned(16)));

static void effect_start(float feedback)
{
	DSPPlugInSetup(&effect);
	CHECK(effect.apply && effect.domain == CELL_MS_EFFECT_TIME, "effect: set up");
	memset(slot, 0, sizeof slot);
	memset(mfc_mock_memory, 0, sizeof mfc_mock_memory);
	((echo_param *)slot)->line = LINE;
	((echo_param *)slot)->feedback = feedback;
}

/* One block for all 8 channels: in[c] and out[c] have 1024 samples. */
static void effect_block(float (*in)[1024], float (*out)[1024])
{
	static uint8_t work[CELL_MS_EFFECT_WORK_BYTES] __attribute__((aligned(128)));
	for (int c = 0; c < 8; c++) {
		static uint8_t param[256] __attribute__((aligned(16)));
		static float a[1024] __attribute__((aligned(128))), b[1024] __attribute__((aligned(128)));
		CellMSEffectInfo info;
		memset(&info, 0, sizeof info);
		info.call = c; info.in_mask = info.out_mask = (char)(1 << c); info.samples = 1024;
		memcpy(param, slot, sizeof param);
		memcpy(a, in[c], sizeof a);
		memset(b, 0x7f, sizeof b);
		memset(work, 0x7f, sizeof work);          /* nothing in it lasts */
		effect.apply(a, b, (char *)param, work, &info);
		CHECK(mfc_mock_unwaited == 0, "effect: a transfer is not waited for");
		memcpy(slot + CELL_MS_EFFECT_PARAM_OWN, param + CELL_MS_EFFECT_PARAM_OWN, CELL_MS_EFFECT_PARAM_BYTES - CELL_MS_EFFECT_PARAM_OWN);
		memcpy(out[c], b, sizeof b);
	}
}

static int echo_test(void)
{
	enum { PERIODS = 120, ALL = PERIODS * PERIOD };
	static float in[8][ALL + PERIOD], want[8][ALL], a[8][1024], b[8][1024], half[8][PERIOD];
	const float feedback = 0.5f;
	unsigned r = 1;
	for (int c = 0; c < 8; c++) for (int i = 0; i < ALL; i++) {
		r = r * 1103515245u + 12345u;
		in[c][i] = (float)(int)(r >> 16 & 1023u) / 1024.0f;
	}
	/* the definition: what went in 384 ms before, and that again */
	const int delay = 48000 * 384 / 1000;
	for (int c = 0; c < 2; c++) for (int i = delay; i < ALL; i++)
		want[c][i] = in[c][i - delay] + feedback * want[c][i - delay];
	effect_start(feedback);
	for (int t = 0; t < PERIODS; t++) {
		for (int c = 0; c < 8; c++) memcpy(a[c], in[c] + t * PERIOD, sizeof a[c]);
		effect_block(a, b);
		for (int c = 0; c < 8; c++) {
			for (int i = 0; i < PERIOD; i++)
				CHECK(b[c][i] == want[c][t * PERIOD + i], "effect: channel %d sample %d is %g, not %g", c, t * PERIOD + i, (double)b[c][i], (double)want[c][t * PERIOD + i]);
			CHECK(t == 0 || memcmp(half[c], b[c], sizeof half[c]) == 0, "effect: the halves of two blocks differ, channel %d block %d", c, t);
			memcpy(half[c], b[c] + PERIOD, sizeof half[c]);
		}
	}
	for (uint32_t i = 0; i < MFC_MOCK_MEMORY; i++)
		CHECK((i >= LINE && i < LINE + ECHO_BYTES) || mfc_mock_memory[i] == 0, "effect: writes beside its line, at %x", (unsigned)i);
	printf("ok   echo: %d samples on each of 8 channels\n", ALL);
	return 0;
}

/* ---- the piece ---- */

typedef struct sound { float *sample; int count, loop, rate, looped; } sound;

static sound load(const char *path)
{
	static uint8_t file[1 << 20];
	FILE *f = fopen(path, "rb");
	CHECK(f, "cannot open %s", path);
	const size_t size = fread(file, 1, sizeof file, f);
	fclose(f);
	vag_sound v;
	const char *why = vag_open(&v, file, size);
	CHECK(!why, "%s: %s", path, why);
	sound s = { NULL, (int)(v.count * 28u), (int)(v.loop_start * 28u), (int)v.rate, v.looped };
	s.sample = malloc((size_t)s.count * sizeof(float));
	for (uint32_t b = 0; b < v.count; b++) {
		int16_t x[28];
		vag_next(&v, x);
		for (int i = 0; i < 28; i++) s.sample[b * 28u + (uint32_t)i] = (float)x[i] / 32768.0f;
	}
	return s;
}

/* The sample at `i`, round the loop; 0 behind the end. */
static float sample_at(const sound *s, long i)
{
	if (i >= s->count) {
		if (!s->looped) return 0.0f;
		i = s->loop + (i - s->loop) % (s->count - s->loop);
	}
	return s->sample[i];
}

static int scene_test(char **file)
{
	const float wet = 0.5f, feedback = 0.45f;        /* as in main.c; the script compares them */
	struct { int used; scene_note n; uint32_t age; double at; float gain; } voice[SCENE_VOICES];
	sound s[SOUNDS];
	uint32_t rate[SOUNDS], begun[SOUNDS] = { 0 };
	int most = 0, highest = 0, most_begin = 0;
	float peak = 0.0f, left = 0.0f, right = 0.0f;
	static float in[8][1024], out[8][1024];
	for (int i = 0; i < SOUNDS; i++) { s[i] = load(file[i]); rate[i] = (uint32_t)s[i].rate; }
	memset(voice, 0, sizeof voice);
	effect_start(feedback);
	for (uint32_t t = 0; t < SCENE_END; t++) {
		float mix[2][PERIOD] = { { 0 } };
		scene_note note[SCENE_BEGIN + 4];
		const int n = scene_notes(t, rate, note);
		CHECK(n >= 0 && n <= SCENE_BEGIN, "scene: %d notes begin in period %u", n, (unsigned)t);
		if (n > most_begin) most_begin = n;
		for (int v = 0; v < SCENE_VOICES; v++) {         /* what has ended makes room first, as in main.c */
			if (!voice[v].used || (voice[v].n.life ? voice[v].age < voice[v].n.life : voice[v].at < s[voice[v].n.sound].count)) continue;
			CHECK(voice[v].gain < 0.01f || !voice[v].n.life, "scene: a held note is cut off at %g", (double)voice[v].gain);
			voice[v].used = 0;
		}
		for (int i = 0; i < n; i++) {
			int v = 0;
			while (v < SCENE_VOICES && voice[v].used) v++;
			CHECK(v < SCENE_VOICES, "scene: no voice is free in period %u", (unsigned)t);
			CHECK(note[i].sound >= 0 && note[i].sound < SOUNDS, "scene: a sound that does not exist");
			CHECK((note[i].life != 0) == s[note[i].sound].looped, "scene: a looped sound needs an end, one without a loop has its own");
			CHECK(note[i].pan >= 0.0f && note[i].pan <= 1.0f && note[i].gain > 0.0f, "scene: gain or place");
			if (note[i].pitch > highest) highest = note[i].pitch;
			voice[v].used = 1; voice[v].n = note[i]; voice[v].age = 0; voice[v].at = 0.0; voice[v].gain = 0.0f;
			begun[note[i].sound]++;
		}
		int used = 0;
		for (int c = 0; c < 2; c++) { memset(in[c], 0, sizeof in[c]);   /* the echo reads the first half only */ }
		for (int v = 0; v < SCENE_VOICES; v++) {
			if (!voice[v].used) continue;
			const sound *x = &s[voice[v].n.sound];
			used++;
			const float to = scene_gain(&voice[v].n, voice[v].age), from = voice[v].age ? voice[v].gain : 0.0f;
			CHECK(to >= 0.0f && to <= voice[v].n.gain * 1.0001f, "scene: louder than its gain");
			CHECK(!voice[v].age || fabsf(to - from) < 0.05f, "scene: the gain jumps from %g to %g", (double)from, (double)to);
			for (int i = 0; i < PERIOD; i++) {
				const long at = (long)voice[v].at;
				const float f = (float)(voice[v].at - (double)at), a = sample_at(x, at), b = sample_at(x, at + 1);
				const float before = at ? sample_at(x, at - 1) : 0.0f, after = sample_at(x, at + 2);
				/* linear up to half the output rate, cubic above; a new gain comes in on a cosine */
				const float y = voice[v].n.pitch <= 24000 ? a + (b - a) * f :
				    a + 0.5f * f * (b - before + f * (2.0f * before - 5.0f * a + 4.0f * b - after + f * (3.0f * (a - b) + after - before)));
				const float gain = from + (to - from) * (0.04f + 0.46f * (1.0f - cosf(3.14159265f * (float)i / PERIOD)));
				const float l = y * gain * (1.0f - voice[v].n.pan), r = y * gain * voice[v].n.pan;
				const float fed = y * (voice[v].age ? gain : to);   /* what goes to the echo does not fade in */
				mix[0][i] += l; mix[1][i] += r;
				if (voice[v].n.sound == SOUND_PLUCK) { in[0][i] += fed * (1.0f - voice[v].n.pan); in[1][i] += fed * voice[v].n.pan; }
				voice[v].at += (double)(((uint64_t)voice[v].n.pitch << 16) / 48000u) / 65536.0;
			}
			voice[v].gain = to;
			voice[v].age++;
		}
		if (used > most) most = used;
		effect_block(in, out);
		const float master = t < SCENE_FADE ? 1.0f : 1.0f - (float)(t - SCENE_FADE) / (float)(SCENE_END - SCENE_FADE);
		for (int i = 0; i < PERIOD; i++) {
			const float l = (mix[0][i] + wet * out[0][i]) * master, r = (mix[1][i] + wet * out[1][i]) * master;
			if (fabsf(l) > peak) peak = fabsf(l);
			if (fabsf(r) > peak) peak = fabsf(r);
			left += l * l; right += r * r;
		}
	}
	for (int i = 0; i < SOUNDS; i++) free(s[i].sample);
	int last = 0;
	for (int v = 0; v < SCENE_VOICES; v++) last += voice[v].used && !voice[v].n.life;
	printf("     scene: %u pads, %u plucks, %u basses; most at once %d, begin together %d, highest pitch %d, peak %.3f, right/left %.2f, plucks left at the end %d\n",
	       (unsigned)begun[SOUND_PAD], (unsigned)begun[SOUND_PLUCK], (unsigned)begun[SOUND_BASS], most, most_begin, highest,
	       (double)peak, (double)(right / left), last);
	CHECK(most == 30, "scene: %d voices at once, scene.h and the README say 30", most);
	CHECK(highest <= 96000, "scene: a pitch of %d", highest);
	CHECK(peak < 0.95f, "scene: peak %g, too near to full scale", (double)peak);
	CHECK(peak > 0.4f, "scene: peak %g, too quiet", (double)peak);
	CHECK(right / left > 0.7f && right / left < 1.4f, "scene: leans to one side");
	CHECK(last == 0, "scene: %d plucked notes have not ended", last);
	printf("ok   scene\n");
	return 0;
}

int main(int argc, char **argv)
{
	if (argc == 2 && !strcmp(argv[1], "echo")) return echo_test();
	if (argc == 5 && !strcmp(argv[1], "scene")) return scene_test(argv + 2);
	return 2;
}
