/* CELL_MS_ADPCM streams in libmstream (host): the decoder against a reference in exact arithmetic, and
 * whole streams through the mixer against the same sound as 16-bit PCM.
 * Prints one line per check and exits 1 when one fails, 2 when the test itself cannot run. */
#include <fenv.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <cell/cell_audio_out.h>
#include <cell/mstream.h>
#include "ms_api.h"
#include "ms_mix.h"
#include "ms_job.h"
#include "ms_adpcm.h"
#include "ms_fft.h"
#include "ms_fx_plan.h"
#include "worker.h"

int cellAudioOutGetState(uint32_t a, uint32_t b, CellAudioOutState *c) { (void)a; (void)b; (void)c; return -1; }

static int failures;
static void check(int good, const char *what) { printf("  %s %s\n", good ? "PASS" : "FAIL", what); failures += !good; }

enum { BLOCK = 16, SAMPLES = 28, FRAMES = MS_PERIOD_FRAMES };
static uint32_t seed = 0x2545F491u;
static uint32_t rnd(void) { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed; }

/* ---- the measured rule ----
 * v = (nibble * 4096 / 2^shift + h2 * F1 / 64) + h1 * F0 / 64, each sum cut to 24 bits toward zero; h1 and h2
 * are such values, not rounded to integers and not limited; the sample is floor(v), limited to 16 bits.
 * Here with 128-bit integers in units of 2^-80, so no floating-point unit has a say. */
typedef __int128 wide;
#define ONE ((wide)1 << 80)
static wide cut(wide v)
{
	wide m = v < 0 ? -v : v; int n = 0;
	while (m >> 24) { m >>= 1; n++; }
	m <<= n; return v < 0 ? -m : m;
}
static int16_t limited(wide v)
{
	const wide f = v >> 80;   /* rounds down */
	return (int16_t)(f > 32767 ? 32767 : f < -32768 ? -32768 : f);
}
static int16_t next_sample(wide h[2], int filter, int shift, int nibble)
{
	static const int f0[16] = { 0, 60, 115, 98, 122 }, f1[16] = { 0, 0, -52, -55, -60 };
	const wide v = cut(cut((nibble * ONE * 4096 >> shift) + (h[1] / 64) * f1[filter]) + (h[0] / 64) * f0[filter]);
	h[1] = h[0]; h[0] = v;
	return limited(v);
}
static void reference(const uint8_t *b, int blocks, int stride, wide h[2], int16_t *out, int out_stride)
{
	for (; blocks--; b += stride)
		for (int i = 0; i < SAMPLES; i++, out += out_stride) {
			const int n = b[2 + i / 2] >> (i & 1 ? 4 : 0) & 15;
			*out = next_sample(h, b[0] >> 4, b[0] & 15, n > 7 ? n - 16 : n);
		}
}

/* ---- sounds ---- */
static void noise(uint8_t *b, int blocks, int filters, int low, int high)
{
	for (; blocks--; b += BLOCK) {
		for (int i = 1; i < BLOCK; i++) b[i] = (uint8_t)(rnd() >> 11);
		b[0] = (uint8_t)((int)(rnd() >> 7) % filters << 4 | (low + (int)(rnd() >> 9) % (high - low + 1)));
	}
}
static void quiet(uint8_t *b, int blocks) { memset(b, 0, (size_t)blocks * BLOCK); }

/* ---- streams ---- */
static ms_system *sys = &ms_sys;
static void *memory;
static int fail_at, batches;                     /* the batch that fails, counted from 1; 0: none */
static void (*during)(void);                     /* called while a batch is under way */
/* who renders: the renderer alone, the worker, or the worker with effects */
static enum { RENDERER, WORKER, EFFECTS_WORKER } who;
static ms_voice voices[MS_JOB_MAX_VOICES] __attribute__((aligned(128)));
static uint8_t staging[MS_STAGE_BYTES] __attribute__((aligned(128))), local[MS_STAGE_BYTES] __attribute__((aligned(128)));
static float period[FRAMES * MS_CHANNELS] __attribute__((aligned(128)));
static uint32_t max_voices = MS_JOB_MAX_VOICES, staging_cap = MS_STAGE_BYTES;

static uint32_t rounded(uint32_t n) { return (n + 15u) & ~15u; }
/* Only the results may change in the staging area: of each record its history, its samples, and the padding behind
 * them up to the next 16 bytes. */
static int untouched(uint32_t count, const uint8_t *before, uint8_t *mine)
{
	memset(mine, 0, sizeof staging);
	for (uint32_t i = 0; i < count; i++) {
		if (!voices[i].adpcm) continue;
		const uint32_t at = MS_ADPCM_AT(&voices[i]); const ms_adpcm *r = (const ms_adpcm *)(const void *)(before + at);
		memset(mine + at, 1, sizeof r->next);
		const uint32_t pcm = at + ms_adpcm_pcm_at(r->groups, (int)r->channels), end = at + rounded(ms_adpcm_bytes(r->groups, (int)r->channels));
		memset(mine + pcm, 1, end - pcm);
	}
	for (size_t i = 0; i < sizeof staging; i++) if (!mine[i] && before[i] != staging[i]) return 0;
	return 1;
}
static int by_worker(uint32_t count, uint32_t staged, int which, int final)
{
	static ms_job job __attribute__((aligned(128)));
	static ms_done done __attribute__((aligned(128)));
	static uint8_t before[MS_STAGE_BYTES], mine[MS_STAGE_BYTES];
	memset(staging + staged, 0x5A, sizeof staging - staged);
	memcpy(before, staging, sizeof staging);
	memset(&job, 0, sizeof job); done.seq = 0;
	job.voices_ea = (uint64_t)(uintptr_t)voices; job.staging_ea = (uint64_t)(uintptr_t)staging; job.period_ea = (uint64_t)(uintptr_t)period;
	job.done_ea = (uint64_t)(uintptr_t)&done; job.fx_ea = (uint64_t)(uintptr_t)ms_fx_current(); job.count = count; job.staging_bytes = staged;
	job.frames = FRAMES; job.batch = (uint32_t)which; job.final = (uint32_t)final; job.seq = 7; job.cmd = MS_JOB_CMD_RUN;
	const char *wrong = worker_run(&job, who == EFFECTS_WORKER);
	if (!wrong && done.seq != 7) wrong = "the completion has the wrong number";
	if (!wrong && !untouched(count, before, mine)) wrong = "a write outside the results";
	if (wrong) { printf("    worker: %s\n", wrong); failures++; }
	sys->fx_alive = done.alive;
	return 0;
}
/* As the worker does it: a copy of the staging area, decoded and rendered there; only the results go back. */
static int batch(void *ctx, uint32_t count, uint32_t staged, int which, int final)
{
	(void)ctx;
	if (++batches == fail_at) return -1;
	if (who != RENDERER) {
		if (during) { during(); during = 0; }
		return by_worker(count, staged, which, final);
	}
	memset(local, 0xA5, sizeof local);
	memcpy(local, staging, staged);
	ms_adpcm_batch(voices, count, local);
	for (uint32_t i = 0; i < count; i++)
		if (voices[i].adpcm) memcpy(staging + MS_ADPCM_AT(&voices[i]), local + MS_ADPCM_AT(&voices[i]), 16);
	if (during) { during(); during = 0; }
	ms_render_period(voices, count, local, period, FRAMES, which);
	return 0;
}
static int signal_once(void) { return ms_signal_period(sys, FRAMES, voices, max_voices, staging, staging_cap, batch, 0); }

static void setup(int streams)
{
	const ms_config c = { streams, 1, who == EFFECTS_WORKER, 0 };
	free(memory);
	memory = malloc((size_t)ms_needed_size(&c, 0));
	if (!memory || ms_system_init(sys, memory, &c) != 0) { printf("setup\n"); exit(2); }
	ms_sys_live = 1; sys->fx_ready = who == EFFECTS_WORKER;
	for (int i = 0; i < MS_CHANNELS; i++) sys->bus_vol[MS_PATH_DRY][0][i][i] = 1.0f;
	fail_at = batches = 0; during = 0; max_voices = who == EFFECTS_WORKER ? MS_FX_MAX_VOICES : MS_JOB_MAX_VOICES; staging_cap = MS_STAGE_BYTES;
}
typedef struct { const void *a; uint32_t a_size; const void *b; uint32_t b_size; int pitch, channels, offset, type, speaker; } source;
static int start(const source *x)
{
	CellMSInfo f; memset(&f, 0, sizeof f);
	f.SubBusGroup = CELL_MS_MASTER_BUS; f.FirstBuffer = (void *)(uintptr_t)x->a; f.FirstBufferSize = x->a_size;
	f.SecondBuffer = (void *)(uintptr_t)x->b; f.SecondBufferSize = x->b_size; f.Pitch = x->pitch;
	f.numChannels = x->channels; f.initialOffset = x->offset; f.inputType = x->type;
	const int s = cellMSStreamOpen();
	if (cellMSStreamSetInfo(s, &f) != 0) return -1;
	for (int c = 0; c < x->channels && c < 2; c++) sys->streams[s].dry[c][x->speaker + c] = 1.0f;
	cellMSStreamPlay(s);
	return s;
}
static int events[8], event_count;
static void told(int s, void *user, int type, void *buffer, int size) { (void)s; (void)user; (void)buffer; (void)size; if (event_count < 8) events[event_count] = type; event_count++; }

static uint8_t A[1200 * BLOCK] __attribute__((aligned(16))), B[1200 * BLOCK] __attribute__((aligned(16)));
static int16_t pa[1200 * SAMPLES], pb[1200 * SAMPLES];
/* big-endian copies: what the PCM stream reads */
static uint8_t wa[2400 * SAMPLES], wb[2400 * SAMPLES];
static void big(const int16_t *x, int n, uint8_t *b) { for (; n--; x++, b += 2) { b[0] = (uint8_t)((uint16_t)*x >> 8); b[1] = (uint8_t)*x; } }

/* `n` periods of the stream on speaker 0 (and 1) and of its PCM control on 2 (and 3): equal bit by bit, and the
 * control is not silent.  Also equal: status, callbacks, and the position in whole blocks. */
static int follow(int v, int p, int n, int channels, int *silent_out)
{
	int same = 1, silent = 1;
	for (int t = 0; t < n; t++) {
		if (signal_once() != 0) return 0;
		for (int f = 0; f < FRAMES; f++) for (int c = 0; c < channels; c++) {
			const float a = period[f * MS_CHANNELS + c], b = period[f * MS_CHANNELS + 2 + c];
			if (memcmp(&a, &b, 4) != 0) { if (same) printf("    period %d frame %d channel %d: %.9g, PCM %.9g\n", t, f, c, a * 32768.0, b * 32768.0); same = 0; }
			if (b != 0.0f) silent = 0;
		}
		if (p < 0) continue;
		const ms_stream *x = &sys->streams[v], *y = &sys->streams[p];
		const uint32_t unit = 2u * (uint32_t)y->channels * SAMPLES;
		if (x->status != y->status || x->offset / (BLOCK * (uint32_t)channels) != y->offset / unit) {
			if (same) printf("    period %d: status %d and %d, position %u and %u\n", t, x->status, y->status, (unsigned)x->offset, (unsigned)y->offset);
			same = 0;
		}
	}
	if (silent_out) *silent_out = silent;
	return same;
}

/* ---- the decoder alone ---- */
static struct { ms_adpcm r; uint8_t blocks[600 * BLOCK]; uint8_t pcm[(600 * SAMPLES + 1) * 2]; } one __attribute__((aligned(16)));
/* the planner writes the number of samples into the second byte */
static void full(int blocks) { for (int i = 0; i < blocks; i++) one.blocks[i * BLOCK + 1] = SAMPLES; }
static int decoded_as(int blocks, int channels, const int16_t *want)
{
	const uint8_t *pcm = one.blocks + blocks * BLOCK;
	for (int i = 0; i < blocks * SAMPLES; i++) {
		const uint8_t *q = pcm + 2 * (i + channels);
		if ((int16_t)(uint16_t)(q[0] << 8 | q[1]) != want[i]) { printf("    sample %d: %d, wanted %d\n", i, (int16_t)(uint16_t)(q[0] << 8 | q[1]), want[i]); return 0; }
	}
	return 1;
}
static uint32_t bits_of(wide v)   /* an exact 24-bit value as a float; below the smallest one: 0 */
{
	const int neg = v < 0; if (neg) v = -v;
	if (!v) return 0;
	int e = 150 - 80; while (v >> 24) { v >>= 1; e++; } while (!(v >> 23)) { v <<= 1; e--; }
	return e <= 0 ? 0 : (uint32_t)neg << 31 | (uint32_t)e << 23 | ((uint32_t)v & 0x7FFFFFu);
}
static void decoder(void)
{
	static int16_t want[600 * SAMPLES];
	static const int range[3][2] = { { 0, 12 }, { 0, 0 }, { 13, 15 } };
	int good = 1, history = 1;
	for (int turn = 0; turn < 30 && good; turn++) {
		wide h[2] = { 0, 0 };
		noise(one.blocks, 600, turn < 15 ? 5 : 16, range[turn % 3][0], range[turn % 3][1]);
		memset(&one.r, 0, sizeof one.r); full(600); one.r.groups = 600; one.r.keep = 600; one.r.channels = 1;
		reference(one.blocks, 600, BLOCK, h, want, 1);
		ms_adpcm_decode(&one.r);
		good = decoded_as(600, 1, want);
		if (one.r.next[0][0] != bits_of(h[0]) || one.r.next[0][1] != bits_of(h[1])) history = 0;
	}
	check(good, "decoder: 30 x 600 noise blocks equal the measured rule");
	check(history, "decoder: the history it hands back is the unrounded, unlimited one");
	/* every first byte, from a loud history */
	good = 1;
	for (int head = 0; head < 256; head++) {
		wide h[2] = { 20000 * ONE + ONE / 3, -30000 * ONE }; h[0] = cut(h[0]);
		memset(&one.r, 0, sizeof one.r); one.r.groups = 3; one.r.keep = 1; one.r.channels = 1;
		one.r.hist[0][0] = bits_of(h[0]); one.r.hist[0][1] = bits_of(h[1]);
		noise(one.blocks, 3, 5, 0, 12); one.blocks[BLOCK] = (uint8_t)head; full(3);
		reference(one.blocks, 1, BLOCK, h, want, 1);
		const uint32_t k0 = bits_of(h[0]), k1 = bits_of(h[1]);
		reference(one.blocks + BLOCK, 2, BLOCK, h, want + SAMPLES, 1);
		ms_adpcm_decode(&one.r);
		if (!decoded_as(3, 1, want) || one.r.next[0][0] != k0 || one.r.next[0][1] != k1) { good = 0; printf("    first byte %02x\n", head); break; }
		const uint8_t *lead = one.blocks + 3 * BLOCK;
		if ((lead[0] << 8 | lead[1]) != 20000) { good = 0; printf("    the sample before the first one\n"); break; }
	}
	check(good, "decoder: all 256 first bytes, history kept behind the block asked for");
	/* a history far below the sample it is added to still pulls it to the next lower value */
	good = 1;
	for (int k = 0; k < 4096 && good; k++) {
		const int e = 8 + k % 43;   /* down to 2^-50, where the reference is still exact */
		wide h[2] = { cut((wide)(int32_t)rnd() * ONE >> (31 + e)), cut((wide)(int32_t)rnd() * ONE >> (31 + e)) };
		if (k & 1) h[k >> 1 & 1] = 0;
		memset(&one.r, 0, sizeof one.r); one.r.groups = one.r.keep = 1; one.r.channels = 1;
		one.r.hist[0][0] = bits_of(h[0]); one.r.hist[0][1] = bits_of(h[1]);
		noise(one.blocks, 1, 5, 0, 12); full(1);
		reference(one.blocks, 1, BLOCK, h, want, 1); ms_adpcm_decode(&one.r);
		good = decoded_as(1, 1, want) && one.r.next[0][0] == bits_of(h[0]) && one.r.next[0][1] == bits_of(h[1]);
	}
	check(good, "decoder: a loud sample on a tiny history");
	/* a sound that dies away: tiny values must not hang on or turn over */
	{
		wide h[2] = { 0, 0 };
		quiet(one.blocks, 200); memset(one.blocks, 0, BLOCK); memset(one.blocks + 2, 0x99, 14);
		for (int i = 1; i < 200; i++) one.blocks[i * BLOCK] = 0x10;
		memset(&one.r, 0, sizeof one.r); full(200); one.r.groups = one.r.keep = 200; one.r.channels = 1;
		reference(one.blocks, 30, BLOCK, h, want, 1);
		ms_adpcm_decode(&one.r);
		const uint8_t *q = one.blocks + 200 * BLOCK + 2;
		good = 1; for (int i = 0; i < 30 * SAMPLES; i++) if ((int16_t)(uint16_t)(q[2 * i] << 8 | q[2 * i + 1]) != want[i]) { good = 0; printf("    fading sample %d\n", i); break; }
		check(good && one.r.next[0][0] == 0 && one.r.next[0][1] == 0, "decoder: a fading sound ends at 0");
	}
	/* the caller's rounding mode has no influence and stays */
	static const int modes[4] = { FE_TONEAREST, FE_TOWARDZERO, FE_UPWARD, FE_DOWNWARD };
	static uint8_t first[sizeof one];
	good = 1; noise(one.blocks, 600, 5, 0, 12); full(600);
	for (int m = 0; m < 4; m++) {
		memset(&one.r, 0, sizeof one.r); one.r.groups = one.r.keep = 600; one.r.channels = 1;
		fesetround(modes[m]); ms_adpcm_decode(&one.r); const int now = fegetround(); fesetround(FE_TONEAREST);
		if (now != modes[m]) good = 0;
		if (!m) memcpy(first, &one, sizeof one); else if (memcmp(first, &one, sizeof one)) good = 0;
	}
	check(good, "decoder: the same bits in all four rounding modes, the mode unchanged");
}

/* ---- through the mixer ---- */
static int pair(int pitch, int two, int periods, int *silent)   /* a stream and its control */
{
	setup(4);
	const source v = { A, 61 * BLOCK, two ? B : 0, two ? 61 * BLOCK : 0, pitch, 1, 0, CELL_MS_ADPCM, 0 };
	const source p = { wa, 61 * SAMPLES * 2, two ? wb : 0, two ? 61 * SAMPLES * 2 : 0, pitch, 1, 0, CELL_MS_16BIT_BIG, 2 };
	const int a = start(&v), b = start(&p);
	return follow(a, b, periods, 1, silent);
}
static void sounds(void)
{
	static const int pitch[] = { 48000, 12000, 22050, 24000, 24001, 36000, 44100, 96000, 1 };
	wide h[2] = { 0, 0 };
	noise(A, 61, 5, 0, 12); noise(B, 61, 5, 0, 12);
	/* the turns of the buffers: A B A B, the history runs on; the control holds one turn, so A and B begin as
	 * after silence */
	quiet(A + 59 * BLOCK, 2); quiet(B + 59 * BLOCK, 2);
	reference(A, 61, BLOCK, h, pa, 1); reference(B, 61, BLOCK, h, pb, 1);
	big(pa, 61 * SAMPLES, wa); big(pb, 61 * SAMPLES, wb);
	for (int two = 0; two < 2; two++) for (unsigned i = 0; i < sizeof pitch / sizeof pitch[0]; i++) {
		char t[80]; int silent = 0; const int same = pair(pitch[i], two, 40, &silent);
		snprintf(t, sizeof t, "%s at %d Hz: as PCM, sample for sample", two ? "two buffers" : "one buffer", pitch[i]);
		check(same && (!silent || pitch[i] == 1), t);
	}
	/* above 96000 a stream moves as at 96000 (measured) */
	setup(4);
	const source v = { A, 61 * BLOCK, B, 61 * BLOCK, 150000, 1, 0, CELL_MS_ADPCM, 0 }, p = { wa, 61 * SAMPLES * 2, wb, 61 * SAMPLES * 2, 96000, 1, 0, CELL_MS_16BIT_BIG, 2 };
	int a = start(&v), b = start(&p); check(follow(a, b, 8, 1, 0), "150000 Hz plays as 96000");
}
static void history(void)
{
	/* the end of A is loud and B begins with what the history gives; the control plays the exact rule */
	noise(A, 40, 5, 1, 6); noise(B, 40, 5, 1, 6); B[0] = 0x4C;
	wide h[2] = { 0, 0 };
	reference(A, 40, BLOCK, h, pa, 1); reference(B, 40, BLOCK, h, pb, 1);
	big(pa, 40 * SAMPLES, wa); big(pb, 40 * SAMPLES, wa + 80 * SAMPLES);
	static uint8_t long_one[4 * 80 * SAMPLES]; memcpy(long_one, wa, 160 * SAMPLES);
	setup(4);
	source v = { A, 40 * BLOCK, B, 40 * BLOCK, 48000, 1, 0, CELL_MS_ADPCM, 0 }, p = { long_one, 160 * SAMPLES, 0, 0, 48000, 1, 0, CELL_MS_16BIT_BIG, 2 };
	int a = start(&v), b = start(&p), same = 1;
	for (int t = 0; t < 4 && same; t++) {
		signal_once();
		for (int f = 0; f < FRAMES; f++) if (period[f * MS_CHANNELS] != period[f * MS_CHANNELS + 2]) { printf("    period %d frame %d\n", t, f); same = 0; break; }
	}
	check(same, "history: kept from buffer to buffer");
	/* paused for three periods */
	setup(4); a = start(&v); b = start(&p); same = follow(a, -1, 1, 1, 0);
	for (int k = 0; k < 2; k++) { ms_stream *s = &sys->streams[k ? b : a]; s->paused = 1; s->status |= MS_ST_PAUSE; s->fade_out = 1; }
	same &= follow(a, -1, 3, 1, 0);
	for (int k = 0; k < 2; k++) { ms_stream *s = &sys->streams[k ? b : a]; s->paused = 0; s->status &= ~MS_ST_PAUSE; s->fade_in = 1; }
	same &= follow(a, -1, 2, 1, 0);
	check(same, "history: kept over a pause");
	/* muted by its bypass: it moves on, and its history with it */
	setup(4); a = start(&v); b = start(&p); same = follow(a, -1, 1, 1, 0);
	sys->streams[a].bypass_dry = sys->streams[b].bypass_dry = 1; same &= follow(a, -1, 2, 1, 0);
	sys->streams[a].bypass_dry = sys->streams[b].bypass_dry = 0; int silent = 1; same &= follow(a, -1, 1, 1, &silent);
	check(same && !silent, "history: goes on while the stream is muted");
	/* Play while it plays: the stream goes on at its place, with the fade-in that PCM has there too */
	setup(4); a = start(&v); b = start(&p); same = follow(a, -1, 2, 1, 0);
	cellMSStreamPlay(a); cellMSStreamPlay(b); silent = 1; same &= follow(a, -1, 2, 1, &silent);
	check(same && !silent, "history: kept over Play in the middle");
	/* Play after the end and new buffers while it plays: from an empty history.  Blocks that only repeat the
	 * history must be silent then. */
	quiet(B, 40); for (int i = 0; i < 40; i++) B[i * BLOCK] = 0x4C;
	for (int way = 0; way < 2; way++) {
		static const char *const what[2] = { "history: empty after Play at the end", "history: empty after SetFirstRead in the middle" };
		noise(A, 40, 1, 0, 0); if (way == 0) memcpy(A, B, 18 * BLOCK);
		setup(4); source x = { A, (way ? 40 : 20) * BLOCK, 0, 0, 48000, 1, 0, CELL_MS_ADPCM, 0 }; a = start(&x);
		for (int t = 0; t < 2; t++) signal_once();
		const int on = cellMSStreamGetStatus(a) & MS_ST_ON;
		if (way) cellMSStreamSetFirstRead(a, B, 40 * BLOCK); else cellMSStreamPlay(a);
		signal_once(); same = 1;
		for (int f = 0; f < 500; f++) if (period[f * MS_CHANNELS] != 0.0f) same = 0;
		check(same && !!on == !!way, what[way]);
	}
}
static void shapes(void)
{
	/* two channels: blocks in turn, left first, a history for each */
	noise(A, 90, 5, 0, 12);
	wide l[2] = { 0, 0 }, r[2] = { 0, 0 };
	reference(A, 45, 2 * BLOCK, l, pa, 2); reference(A + BLOCK, 45, 2 * BLOCK, r, pa + 1, 2); big(pa, 90 * SAMPLES, wa);
	setup(4);
	source v = { A, 90 * BLOCK, 0, 0, 44100, 2, 0, CELL_MS_ADPCM, 0 }, p = { wa, 180 * SAMPLES, 0, 0, 44100, 2, 0, CELL_MS_16BIT_BIG, 2 };
	int silent = 0, a = start(&v), b = start(&p);
	check(follow(a, b, 5, 2, &silent) && !silent, "two channels: blocks in turn, left first");
	/* an odd last block: the left one sounds, the right one is silent */
	noise(A, 41, 1, 0, 3); memset(pa, 0, sizeof pa); l[0] = l[1] = r[0] = r[1] = 0;
	reference(A, 21, 2 * BLOCK, l, pa, 2); reference(A + BLOCK, 20, 2 * BLOCK, r, pa + 1, 2); big(pa, 42 * SAMPLES, wa);
	setup(4); v.a_size = 41 * BLOCK; p.a_size = 84 * SAMPLES; v.pitch = p.pitch = 48000; a = start(&v); b = start(&p);
	check(follow(a, b, 3, 2, 0), "two channels: an odd last block");
	/* loop flags change nothing */
	noise(A, 60, 5, 0, 12); for (int i = 0; i < 60; i++) A[i * BLOCK + 1] = (uint8_t)(i % 8);
	l[0] = l[1] = 0; reference(A, 60, BLOCK, l, pa, 1); big(pa, 60 * SAMPLES, wa);
	setup(4); v = (source){ A, 60 * BLOCK, 0, 0, 48000, 1, 0, CELL_MS_ADPCM, 0 }; p = (source){ wa, 120 * SAMPLES, 0, 0, 48000, 1, 0, CELL_MS_16BIT_BIG, 2 };
	a = start(&v); b = start(&p); check(follow(a, b, 5, 1, 0), "loop flags are ignored");
	/* a start inside the buffer: an empty history there */
	l[0] = l[1] = 0; reference(A + 20 * BLOCK, 40, BLOCK, l, pa, 1); big(pa, 40 * SAMPLES, wa);
	setup(4); v.offset = 20 * BLOCK; p.a_size = 80 * SAMPLES; a = start(&v); b = start(&p);
	int same = 1; for (int t = 0; t < 4; t++) { signal_once(); for (int f = 0; f < FRAMES; f++) if (period[f * MS_CHANNELS] != period[f * MS_CHANNELS + 2]) same = 0; }
	check(same && a >= 0, "initialOffset: plays from that block with an empty history");
	static const struct { int offset, size, channels, good; } o[] = { { 0, 960, 1, 1 }, { 944, 960, 1, 1 }, { 960, 960, 1, 0 }, { 8, 960, 1, 0 }, { -16, 960, 1, 0 },
		{ 16, 960, 2, 0 }, { 32, 960, 2, 1 }, { 0, 0, 1, 1 }, { 0, 960, 3, 0 }, { 0, 960, 8, 0 } };
	same = 1;
	for (unsigned i = 0; i < sizeof o / sizeof o[0]; i++) {
		setup(2); v.offset = o[i].offset; v.a_size = (uint32_t)o[i].size; v.channels = o[i].channels; a = start(&v);
		if ((a >= 0) != o[i].good || (a < 0 && cellMSSystemGetLastError() != CELL_MS_ERROR_INVAL)) { same = 0; printf("    offset case %u\n", i); }
	}
	check(same, "initialOffset and channels: what is refused, with INVAL");
	/* a buffer above 2 GiB: an offset below 0 is still not inside it.  Only SetInfo, nothing is read. */
	{
		CellMSInfo f; memset(&f, 0, sizeof f);
		f.SubBusGroup = CELL_MS_MASTER_BUS; f.FirstBuffer = A; f.FirstBufferSize = 0x80000010u; f.Pitch = 48000; f.numChannels = 1; f.inputType = CELL_MS_ADPCM;
		setup(2); f.initialOffset = INT32_MIN; const int s = cellMSStreamOpen(), low = cellMSStreamSetInfo(s, &f), why = cellMSSystemGetLastError();
		f.initialOffset = 32; const int in = cellMSStreamSetInfo(s, &f);
		check(low == -1 && why == CELL_MS_ERROR_INVAL && in == 0, "initialOffset below 0 with a buffer above 2 GiB: refused");
	}
	setup(2); p.offset = 6; check(start(&p) >= 0, "PCM keeps its offsets");
	/* a size that is no multiple of 16, the buffer ending where memory ends */
	const size_t page = (size_t)sysconf(_SC_PAGESIZE);
	uint8_t *m = mmap(0, 2 * page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (m == MAP_FAILED || mprotect(m + page, page, PROT_NONE) != 0) exit(2);
	same = 1;
	for (int extra = 0; extra < 16; extra++) for (int two = 0; two < 2; two++) {
		const uint32_t size = 30 * BLOCK + (uint32_t)extra;
		uint8_t *q = m + page - size; noise(q, 30, 5, 0, 12); for (int i = 0; i < extra; i++) q[30 * BLOCK + i] = i ? 0x77 : 0;
		uint8_t whole[31 * BLOCK] = { 0 }; memcpy(whole, q, size);
		setup(4); event_count = 0; cellMSSystemSetGlobalCallbackFunc(told);
		source x = { q, size, two ? q : 0, two ? size : 0, 48000, 1, 0, CELL_MS_ADPCM, 0 }, y = { whole, 31 * BLOCK, 0, 0, 48000, 1, 0, CELL_MS_ADPCM, 2 };
		if (!extra) y.a_size = 30 * BLOCK;
		start(&x); if (!two) start(&y);
		for (int t = 0; t < 3; t++) { signal_once(); if (!two) for (int f = 0; f < FRAMES; f++) if (period[f * MS_CHANNELS] != period[f * MS_CHANNELS + 2]) same = 0; }
	}
	check(same, "a size that is no multiple of 16: the bytes that are there, none behind them");
	munmap(m, 2 * page);
	/* a block that is cut off gives its samples and no more, and what follows goes on from them */
	same = 1;
	for (int bytes = 0; bytes < 16; bytes++) {
		const int n = bytes > 2 ? (bytes - 2) * 2 : 0;
		noise(A, 31, 5, 1, 8); noise(B, 20, 5, 1, 8); B[0] = 0x4C;
		l[0] = l[1] = 0; reference(A, 30, BLOCK, l, pa, 1);
		wide k[2] = { l[0], l[1] }; int16_t last[SAMPLES];
		reference(A + 30 * BLOCK, 1, BLOCK, k, last, 1); memcpy(pa + 30 * SAMPLES, last, sizeof last);
		for (int i = 0; i < n; i++) { const int q = A[30 * BLOCK + 2 + i / 2] >> (i & 1 ? 4 : 0) & 15; next_sample(l, A[30 * BLOCK] >> 4, A[30 * BLOCK] & 15, q > 7 ? q - 16 : q); }
		reference(B, 20, BLOCK, l, pa + 30 * SAMPLES + n, 1); big(pa, 50 * SAMPLES + n, wa);
		setup(4); v = (source){ A, 30 * BLOCK + (uint32_t)bytes, B, 20 * BLOCK, 44100, 1, 0, CELL_MS_ADPCM, 0 };
		p = (source){ wa, (uint32_t)(50 * SAMPLES + n) * 2, 0, 0, 44100, 1, 0, CELL_MS_16BIT_BIG, 2 }; start(&v); start(&p);
		for (int t = 0; t < 2; t++) { signal_once(); for (int f = 0; f < FRAMES; f++) if (period[f * MS_CHANNELS] != period[f * MS_CHANNELS + 2]) { if (same) printf("    %d bytes, period %d frame %d\n", bytes, t, f); same = 0; } }
	}
	check(same, "a block that is cut off: its samples and no more, then the next buffer");
	/* the same at the end of a 4 GiB buffer: the last group must not wrap around to the start.  Only the last page
	 * is there, so a read anywhere else stops the test. */
	uint8_t *const huge = mmap(0, (size_t)1 << 32, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
	if (huge == MAP_FAILED || mprotect(huge + ((size_t)1 << 32) - page, page, PROT_READ | PROT_WRITE)) { perror("4 GiB of addresses"); exit(2); }
	noise(A, 1, 5, 1, 8); noise(B, 40, 5, 1, 8); l[0] = l[1] = 0;
	for (int i = 0; i < 12; i++) { const int q = A[2 + i / 2] >> (i & 1 ? 4 : 0) & 15; pa[i] = next_sample(l, A[0] >> 4, A[0] & 15, q > 7 ? q - 16 : q); }
	reference(B, 40, BLOCK, l, pa + 12, 1); big(pa, 40 * SAMPLES + 12, wa);
	memset(huge + 0xFFFFFFF0u, 0xFF, BLOCK); memcpy(huge + 0xFFFFFFF0u, A, 8);
	setup(4); v = (source){ huge, 0xFFFFFFF8u, B, 40 * BLOCK, 48000, 1, 0, CELL_MS_ADPCM, 0 };
	p = (source){ wa, (uint32_t)(40 * SAMPLES + 12) * 2, 0, 0, 48000, 1, 0, CELL_MS_16BIT_BIG, 2 }; a = start(&v); start(&p);
	sys->streams[a].offset = 0xFFFFFFF0u; same = 1;
	for (int t = 0; t < 2; t++) { signal_once(); for (int f = 0; f < FRAMES; f++) if (period[f * MS_CHANNELS] != period[f * MS_CHANNELS + 2]) { if (same) printf("    period %d frame %d\n", t, f); same = 0; } }
	check(same && sys->streams[a].buf[0] == B, "a cut-off block at the end of a 4 GiB buffer");
	munmap(huge, (size_t)1 << 32);
	/* buffers below one block have no sound and end, also when there are two */
	same = 1;
	for (int two = 0; two < 2; two++) {
		setup(2); event_count = 0; cellMSSystemSetGlobalCallbackFunc(told);
		v = (source){ A, 8, two ? B : 0, two ? 8 : 0, 48000, 1, 0, CELL_MS_ADPCM, 0 }; a = start(&v); signal_once();
		cellMSSystemGenerateCallbacks();
		for (int f = 0; f < FRAMES; f++) if (period[f * MS_CHANNELS] != 0.0f) same = 0;
		if (cellMSStreamGetStatus(a) != CELL_MS_STREAM_OFF || events[0] != CELL_MS_CALLBACK_FINISHSTREAM) same = 0;
	}
	check(same, "buffers below one block: silent, and the stream ends");
}
static int moved;
static void again(void)
{
	switch (moved) {
	case 0: cellMSStreamSetFirstRead(0, B, 40 * BLOCK); break;
	case 1: cellMSStreamPlay(0); cellMSStreamPlay(1); break;
	default: { cellMSStreamClose(0); const source x = { B, 40 * BLOCK, 0, 0, 48000, 1, 0, CELL_MS_ADPCM, 0 }; if (start(&x) != 0) exit(2); }
	}
}
static void batches_and_faults(void)
{
	/* a crossing of volumes, an equaliser and a batch that is too small for all: every stream as its control */
	static float flat[MS_EQ_BANDS]; for (int i = 0; i < MS_EQ_BANDS; i++) flat[i] = 1.0f;
	wide h[2] = { 0, 0 }; noise(A, 400, 5, 2, 12); reference(A, 400, BLOCK, h, pa, 1); big(pa, 400 * SAMPLES, wa);
	const source v = { A, 400 * BLOCK, 0, 0, 44100, 1, 0, CELL_MS_ADPCM, 0 }, p = { wa, 800 * SAMPLES, 0, 0, 44100, 1, 0, CELL_MS_16BIT_BIG, 2 };
	for (int small = 0; small < 2; small++) {
		setup(8); if (small) { max_voices = 2; staging_cap = 12 * 1024; }
		int a = start(&v), b = start(&p); for (int i = 0; i < 2; i++) { start(&v); start(&p); }
		int same = follow(a, b, 2, 1, 0);
		sys->streams[a].dry[0][0] = 0.25f; sys->streams[b].dry[0][2] = 0.25f; same &= follow(a, b, 3, 1, 0);
		for (int k = 0; k < 2; k++) { ms_stream *s = &sys->streams[k ? b : a]; s->eq_bands = flat; s->eq_dry = 1; }
		int near_enough = 1;
		for (int t = 0; t < 4; t++) { signal_once(); for (int f = 0; f < FRAMES; f++) if (period[f * MS_CHANNELS] != period[f * MS_CHANNELS + 2]) near_enough = 0; }
		check(same && near_enough, small ? "small batches: a stream that goes on in the next batch" : "crossing volumes and an equaliser");
	}
	/* a failed batch: the period is lost, the next one goes on as the control does */
	for (int k = 1; k <= 3; k++) {
		setup(4); int a = start(&v), b = start(&p); fail_at = k; int bad = 0;
		for (int t = 0; t < 3; t++) bad += signal_once() != 0;
		check(bad == 1 && follow(a, b, 3, 1, 0), "a failed batch: the history is right afterwards");
	}
	/* Play while the batch is under way: its history still counts */
	{
		setup(4); int a = start(&v), b = start(&p), silent = 1, same = a == 0 && b == 1 && follow(a, b, 1, 1, 0);
		moved = 1; during = again; same &= follow(a, b, 4, 1, &silent);
		check(same && !silent, "Play under way: the history goes on");
	}
	/* another thread changes the stream while the batch is under way: the old history is dropped */
	quiet(B, 40); for (int i = 0; i < 40; i++) B[i * BLOCK] = 0x4C;
	noise(A, 40, 1, 0, 0);
	for (moved = 0; moved < 3; moved += 2) {
		static const char *const what[3] = { "SetFirstRead under way", 0, "Close, Open and SetInfo under way" };
		setup(1); const source x = { A, 40 * BLOCK, 0, 0, 48000, 1, 0, CELL_MS_ADPCM, 0 }; start(&x);
		signal_once(); during = again; signal_once(); signal_once();
		int silent = 1; for (int f = 0; f < 480; f++) if (period[f * MS_CHANNELS] != 0.0f) silent = 0;
		check(silent, what[moved]);
	}
	/* Stop: one more period that fades and moves on, also into the other buffer, but only the end is told */
	h[0] = h[1] = 0; noise(A, 61, 5, 2, 12); noise(B, 61, 5, 2, 12);
	reference(A, 61, BLOCK, h, pa, 1); reference(B, 61, BLOCK, h, pb, 1); big(pa, 61 * SAMPLES, wa); big(pb, 61 * SAMPLES, wb);
	for (int before = 1; before < 4; before++) {   /* the first buffer ends in the fourth period */
		const source x = { A, 61 * BLOCK, B, 61 * BLOCK, 48000, 1, 0, CELL_MS_ADPCM, 0 }, y = { wa, 122 * SAMPLES, wb, 122 * SAMPLES, 48000, 1, 0, CELL_MS_16BIT_BIG, 2 };
		setup(2); int a = start(&x), b = start(&y), silent = 1; int same = follow(a, b, before, 1, 0);
		event_count = 0; cellMSStreamSetCallbackFunc(a, told);
		sys->streams[a].stop_pending = sys->streams[b].stop_pending = 1;
		same &= follow(a, b, 1, 1, &silent); cellMSSystemGenerateCallbacks();
		check(same && !silent && event_count == 1 && events[0] == CELL_MS_CALLBACK_FINISHSTREAM && cellMSStreamGetStatus(a) == CELL_MS_STREAM_OFF, "Stop: fades as PCM, ends once");
	}
	/* the end: one callback, off, and Play starts it again */
	setup(2); event_count = 0; cellMSSystemSetGlobalCallbackFunc(told);
	const source e = { A, 40 * BLOCK, 0, 0, 48000, 1, 0, CELL_MS_ADPCM, 0 }; int a = start(&e);
	for (int t = 0; t < 4; t++) { signal_once(); cellMSSystemGenerateCallbacks(); }
	check(event_count == 1 && events[0] == CELL_MS_CALLBACK_FINISHSTREAM && cellMSStreamGetStatus(a) == CELL_MS_STREAM_OFF, "the end: one FINISHSTREAM, then off");
}

/* Streams side by side, each with a sound and a history of its own, one of them muted for a while. */
static void neighbours(void)
{
	enum { LONG = 90 };   /* four periods and more */
	static int16_t x[LONG * SAMPLES * 2]; int same = 1;
	setup(8); staging_cap = 6 * 1024;   /* also over more than one batch */
	for (int s = 0; s < 4; s++) {
		uint8_t *const sound = A + 200 * s * BLOCK, *const plain = wa + 11000 * s; const int ch = s == 2 ? 2 : 1;
		noise(sound, LONG * ch, 5, 1, 9);
		for (int c = 0; c < ch; c++) { wide h[2] = { 0, 0 }; reference(sound + c * BLOCK, LONG, ch * BLOCK, h, x + c, ch); }
		big(x, LONG * SAMPLES * ch, plain);
		for (int control = 0; control < 2; control++) {
			CellMSInfo f; memset(&f, 0, sizeof f);
			f.SubBusGroup = CELL_MS_MASTER_BUS; f.FirstBuffer = control ? plain : sound; f.Pitch = 48000; f.numChannels = ch;
			f.FirstBufferSize = (unsigned)(control ? LONG * SAMPLES * 2 * ch : LONG * BLOCK * ch);
			f.inputType = control ? CELL_MS_16BIT_BIG : CELL_MS_ADPCM;
			const int n = cellMSStreamOpen(); if (cellMSStreamSetInfo(n, &f)) exit(2);
			sys->streams[n].dry[ch - 1][s + 4 * control] = 1.0f; cellMSStreamPlay(n);
		}
	}
	for (int t = 0; t < 4; t++) {
		signal_once();
		for (int f = 0; f < FRAMES; f++) for (int s = 0; s < 4; s++) if (period[f * MS_CHANNELS + s] != period[f * MS_CHANNELS + 4 + s]) { if (same) printf("    period %d frame %d stream %d\n", t, f, s); same = 0; }
		sys->streams[2].bypass_dry = sys->streams[3].bypass_dry = t < 2;
	}
	check(same, "neighbours: each with its own history, one muted for a while");
}
int main(int argc, char **argv)
{
	who = argc < 2 ? RENDERER : !strcmp(argv[1], "worker") ? WORKER : EFFECTS_WORKER;
	if (who == RENDERER) decoder();
	sounds(); history(); shapes(); batches_and_faults(); neighbours();
	free(memory);
	printf("libmstream-adpcm-host: %s\n", failures ? "FAIL" : "ok");
	return failures ? 1 : 0;
}
