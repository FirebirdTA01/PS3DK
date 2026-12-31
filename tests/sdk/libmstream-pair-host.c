/* The same two voices, first in separate batches, then together. The separate
 * renders pin every output bit, including when the first voice is silent. */
#include "ms_fx.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

unsigned sample_reads;
static unsigned tests, failed;
static uint8_t input[MS_STAGE_BYTES] __attribute__((aligned(128)));
static uint8_t blocks[2 * MS_FX_BLOCK_BYTES] __attribute__((aligned(128)));
typedef float period[MS_PERIOD_FRAMES * MS_CHANNELS];

void ms_fx_get(void *ls, uint64_t ea, uint32_t bytes) { memcpy(ls, (const void *)(uintptr_t)ea, bytes); }
void ms_fx_put(const void *ls, uint64_t ea, uint32_t bytes) { memcpy((void *)(uintptr_t)ea, ls, bytes); }
void ms_fx_pages(const ms_fx_job *job) { (void)job; }
void ms_fx_put_params(const uint8_t *ls, uint64_t ea) { (void)ls; (void)ea; abort(); }
void ms_fx_setup(int page, uint32_t entry, ms_fx_plug *plug) { (void)page; (void)entry; (void)plug; abort(); }

static unsigned render(int fx, const ms_voice *v, int count, int split, period out)
{
	ms_fx_job job = { .blocks_ea = (uintptr_t)blocks };
	const float *mixed = NULL;
	sample_reads = 0;
	const int batches = split ? count : 1;
	for (int i = 0; i < batches; i++) {
		const int batch = i ? MS_BATCH_MORE : MS_BATCH_RESTART;
		if (fx)
			ms_fx_render(&job, v + i, count / batches, (uintptr_t)input, &mixed, batch, i + 1 == batches);
		else
			ms_render_period(v + i, count / batches, input, out, MS_PERIOD_FRAMES, batch);
	}
	if (fx) memcpy(out, mixed, sizeof(period));
	return sample_reads;
}

static void compare(const char *name, const ms_voice *v, int count, int plain_pair, int fx_pair)
{
	static period expected, actual;
	for (int fx = 0; fx <= 1; fx++) {
		const unsigned separate = render(fx, v, count, 1, expected);
		const unsigned together = render(fx, v, count, 0, actual);
		const int paired = fx ? fx_pair : plain_pair;
		const unsigned want = count == 2 ? (paired ? separate / 2 : separate)
		                                 : separate - (unsigned)paired * MS_PERIOD_FRAMES;
		const int different = memcmp(expected, actual, sizeof expected) != 0;
		tests++;
		if ((!separate && v[0].in_frames > 1) || together != want || different) {
			printf("FAIL %s %s: reads %u, expected %u, different bytes %d\n", fx ? "fx" : "plain", name, together, want, different);
			failed++;
		}
	}
}

static void check(int channels)
{
	ms_voice v[2] = { { .in_frames = 1300, .phase = 39995, .step = 60211, .input_type = MS_IN_PCM16_BE,
	                    .channels = channels, .fade = MS_FADE_OUT } };
	for (int i = 0; i < MS_ENV_BLOCKS; i++) v[0].gain[i] = 0.091f * (float)(i + 1);
	for (int ch = 0; ch < MS_CHANNELS; ch++)
		for (int j = 0; j < MS_CHANNELS; j++) v[0].dry[ch][j] = (ch + 2 * j + 1) * 0.018f;
	v[1] = v[0];
	v[1].fade = MS_FADE_IN;
	v[1].dry[0][0] = -0.375f;
	compare("volume", v, 2, 1, 1);
	ms_voice orig[2] = { v[0], v[1] };
#define CASE(name, plain, fx, change) do { memcpy(v, orig, sizeof v); change; compare(name, v, 2, plain, fx); } while (0)
	CASE("zero step", 1, 1, v[0].step = v[1].step = 0);
	CASE("only history", 1, 1, v[0].in_frames = v[1].in_frames = 1);
	CASE("short input", 1, 1, v[0].in_frames = v[1].in_frames = 89);
	CASE("linear", 1, 1, v[0].step = v[1].step = 22053);
	CASE("little endian", 1, 1, v[0].input_type = v[1].input_type = MS_IN_PCM16_LE);
	CASE("float", 1, 1, v[0].input_type = v[1].input_type = MS_IN_FLOAT32; v[0].in_offset = v[1].in_offset = 81920);
	CASE("unit step", 1, 1, v[0].step = v[1].step = 65536; v[0].phase = v[1].phase = 0);
	CASE("silent first", 1, 0, memset(v[0].dry, 0, sizeof v[0].dry));
	CASE("silent second", 1, 0, memset(v[1].dry, 0, sizeof v[1].dry));
	CASE("old copy", 0, 0, v[0].in_offset = 32768);
	CASE("offset", 0, 0, v[1].in_offset += 16);
	CASE("frames", 0, 0, v[1].in_frames--);
	CASE("phase", 0, 0, v[1].phase++);
	CASE("step", 0, 0, v[1].step++);
	CASE("type", 0, 0, v[1].input_type = MS_IN_PCM16_LE);
	CASE("channels", 0, 0, v[1].channels = 3 - channels);
	CASE("first equalizer", 0, 0, v[0].eq_offset = 65536);
	CASE("second equalizer", 0, 0, v[1].eq_offset = 65536);
	CASE("both equalized", 0, 0, v[0].eq_offset = v[1].eq_offset = 65536);
	CASE("other target", 0, 0, v[1].target = MS_TARGET_BUS(0));
	CASE("first target", 0, 0, v[0].target = MS_TARGET_BUS(0));
	CASE("whole block", 0, 0, v[0].target = v[1].target = MS_TARGET_BUS(0));
	CASE("first fade", 0, 0, v[0].fade = MS_FADE_IN);
	CASE("second fade", 0, 0, v[1].fade = MS_FADE_OUT);
	CASE("multichannel", 0, 0, v[0].channels = v[1].channels = 3);
	if (channels == 2) {
		CASE("silent left", 1, 1, memset(v[0].dry[0], 0, sizeof v[0].dry[0]));
		CASE("silent right", 1, 1, memset(v[1].dry[1], 0, sizeof v[1].dry[1]));
	}
	for (int i = 0; i < MS_ENV_BLOCKS; i++) {
		CASE("lookahead gain", 1, 1, v[1].gain[MS_ENV_BLOCKS + i] = 0.5f);
		CASE("gain", 1, 0, v[1].gain[i] = 0.5f);
		CASE("gain sign bit", 1, 0, v[0].gain[i] = 0.0f; v[1].gain[i] = -0.0f);
	}
#undef CASE

	/* For longer batches, specify how many channels save a full period of reads. */
	ms_voice fall = orig[0], rise = orig[1], other = fall;
	other.fade = 0;
	other.in_offset = 16384;
	other.dry[0][0] = -0.3f;
#define THREE(name, saved, x, y, z) compare(name, (ms_voice[]){ x, y, z }, 3, saved, saved)
	THREE("pair last", channels, other, fall, rise);
	THREE("pair first", channels, fall, rise, other);
	THREE("not adjacent", 0, fall, other, rise);
	THREE("out in out", channels, fall, rise, fall);
	THREE("out in in", channels, fall, rise, rise);
	THREE("out out in", channels, fall, fall, rise);
	other.eq_offset = 65536;
	THREE("pair then EQ", channels, fall, rise, other);
	THREE("EQ then pair", channels, other, fall, rise);
	other.eq_offset = 0;
	other.target = MS_TARGET_BUS(0);
	THREE("pair then bus", channels, fall, rise, other);
#undef THREE
	ms_voice sequence[] = { fall, rise, fall, rise };
	sequence[2].channels = sequence[3].channels = 3 - channels;
	sequence[2].phase = sequence[3].phase = 111;
	compare("successive pairs", sequence, 4, 3, 3);
}

int main(void)
{
	for (unsigned i = 0; i < 65536; i++) input[i] = (uint8_t)(i * 17 + i / 71);
	for (unsigned i = 81920; i < sizeof input; i += 4) {
		input[i] = i & 4 ? 0x3e : 0xbd;
		input[i + 1] = (uint8_t)(i / 4);
		input[i + 2] = (uint8_t)(i / 41);
	}
	for (int i = 0; i < MS_EQ_LOOKAHEAD; i++) {
		float band = 0.25f;
		memcpy(input + 65536 + i * sizeof band, &band, sizeof band);
	}
	check(1);
	check(2);
	printf("pairs: %u tests, %u passed, %u failed\n", tests, tests - failed, failed);
	return failed != 0;
}
