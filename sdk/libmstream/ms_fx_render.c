/* libmstream: the render half with effects (see ms_fx.h).  Portable C, built for the SPU
 * worker with effects and the host test.
 *
 * Local store: only one target's block is here at a time (`block`); the others wait in main
 * memory.  `store` holds a VAG stream while it is decoded, staged input while voices are rendered,
 * work space and a bus's 8 channels while its chain runs, and at the end the finished period.  The
 * effects' work memory lies over `block`: before a chain's effects run, the target that is here goes
 * to main memory. */
#include <string.h>
#include "ms_adpcm.h"
#include "ms_fft.h"
#include "ms_fx.h"
#include "ms_resample.h"

#define N    MS_FX_BLOCK
#define HALF (MS_FX_BLOCK / 2)

/* `more` lies behind the block, in memory that is the effects' while they run: it is only used inside bands_of and
 * inside read_channel, which both leave nothing in it, and no effect runs inside either. */
static union {
	float block[MS_CHANNELS][N];
	uint8_t work[MS_FX_WORK_BYTES];
	struct { float block[MS_CHANNELS][N]; float more[HALF]; } behind;
} shared __attribute__((aligned(128)));
_Static_assert(sizeof shared == MS_FX_WORK_BYTES, "the effects' memory keeps its size");
static float (*const block)[N] = shared.block;
static uint8_t *const work = shared.work;     /* only after leave(); nothing in it outlives a chain */
_Static_assert(sizeof shared.block == MS_FX_BLOCK_BYTES, "a target's block");
static float store[MS_CHANNELS][N] __attribute__((aligned(128)));
static float a[N] __attribute__((aligned(128))), b[N] __attribute__((aligned(128)));
static float bands[HALF] __attribute__((aligned(128)));
static float *const more = shared.behind.more;
static uint8_t param[MS_DSP_SLOTS][MS_DSP_PARAM_STRIDE] __attribute__((aligned(128)));
static ms_fx_chain chain __attribute__((aligned(128)));
static ms_fx_out way __attribute__((aligned(128)));

static const ms_fx_job *job;
static int current;          /* the target in `block`, or NONE */
static uint64_t started;     /* bit t: target t has a block in this period */
#define NONE (-2)

static uint64_t block_ea(int t) { return job->blocks_ea + (uint64_t)(uint32_t)t * MS_FX_BLOCK_BYTES; }

static void leave(void)
{
	if (current != NONE) ms_fx_put(block, block_ea(current), MS_FX_BLOCK_BYTES);
	current = NONE;
}

static void enter(int t)
{
	if (t == current) return;
	leave();
	current = t;
	if (started >> t & 1u) ms_fx_get(block, block_ea(t), MS_FX_BLOCK_BYTES);
	else memset(block, 0, MS_FX_BLOCK_BYTES);
	started |= (uint64_t)1 << t;
}

/* x times the volumes of one channel into the block that is here. */
static void add(const float *restrict x, const float *volume, int frames)
{
	for (int sp = 0; sp < MS_CHANNELS; sp++) {
		const float v = volume[sp];
		if (v == 0.0f) continue;
		float *restrict o = block[sp];
		for (int n = 0; n < frames; n++) o[n] += x[n] * v;
	}
}

static void window(float *x) { for (int n = 0; n < N; n++) x[n] *= ms_eq_window[n]; }

/* Windowed samples on their way into a bus that works on samples: plain again (measured).  The
 * window is nowhere below 0.04. */
static void unwindow(float *x) { for (int n = 0; n < N; n++) x[n] /= ms_eq_window[n]; }

static int zero(const float *x, int n) { for (int i = 0; i < n; i++) if (x[i] != 0.0f) return 0; return 1; }

/* ---- VAG streams ---- */

/* The most groups a voice needs: MS_FX_BLOCK frames at twice the rate, three more, and the start inside a group.
 * The shortest buffer with sound gives two groups for 30 samples (one of 28 and a cut-off one of 2). */
#define MOST_GROUPS (2u * ((2u * MS_FX_BLOCK + 3u + MS_ADPCM_SAMPLES) / 30u + 2u))
_Static_assert(MS_ADPCM_MAX_PITCH == 2 * MS_OUTPUT_RATE, "twice the rate");
_Static_assert(sizeof(ms_adpcm) + MOST_GROUPS * MS_ADPCM_CHANNELS * MS_ADPCM_BLOCK +
               (MOST_GROUPS * MS_ADPCM_SAMPLES + 1u) * 2u * MS_ADPCM_CHANNELS + 15u <= sizeof store, "a VAG stream fits");

/* Decodes each record of the batch once, in `store`; the samples and the history go back to the staging area, where
 * the voices read the samples like any others.  The samples end inside 16 bytes that are the record's own. */
static void decode(const ms_voice *voices, uint32_t count, uint64_t staging_ea)
{
	for (uint32_t i = 0; i < count; i++) {
		const ms_voice *v = &voices[i];
		if (!v->adpcm || (i && v->adpcm == voices[i - 1].adpcm)) continue;
		const uint32_t at = MS_ADPCM_AT(v), pcm = v->in_offset - at;   /* the samples are behind the blocks */
		const uint32_t groups = (pcm - (uint32_t)sizeof(ms_adpcm)) / ((uint32_t)v->channels * MS_ADPCM_BLOCK);
		if (groups > MOST_GROUPS) continue;
		uint8_t *const here = (uint8_t *)store;
		ms_fx_get(here, staging_ea + at, pcm);
		ms_adpcm_decode((ms_adpcm *)(void *)here);
		ms_fx_put(here + pcm, staging_ea + at + pcm, (ms_adpcm_bytes(groups, v->channels) - pcm + 15u) & ~15u);
		ms_fx_put(here, staging_ea + at, sizeof(((ms_adpcm *)0)->next));
	}
}

/* ---- staged input, as much of it at a time as `store` holds ---- */

static struct { const ms_voice *of; uint32_t from, end, phase; ms_run v; const uint8_t *in; } piece;

/* The input starts up to 15 bytes into `store`, and resample_run reads MS_RUN_SPARE bytes behind an end
 * on a 16-byte boundary: with 32 bytes kept free its loads end inside `store`. */
#define STORE_SPARE 32u
_Static_assert(STORE_SPARE >= 15u + MS_RUN_SPARE && sizeof store % 16u == 0, "room in `store` for the run's loads");

/* Makes output frames from `f` on readable through piece.v (their phase, piece.phase, counts from f);
 * returns the first frame that is not, a multiple of MS_ENV_BLOCK. */
static uint32_t stage(const ms_voice *v, uint64_t staging_ea, uint32_t f, uint32_t frames)
{
	if (piece.of == v && piece.from == f) return piece.end;
	const uint32_t fb = ms_frame_bytes(v->input_type, v->channels);
	const uint32_t low = (uint32_t)((v->phase + (uint64_t)f * v->step) >> 16);   /* the history frame of the first */
	uint32_t end = f, high = low;
	for (uint32_t e = f + MS_ENV_BLOCK; e <= frames; e += MS_ENV_BLOCK) {
		uint32_t h = (uint32_t)((v->phase + (uint64_t)(e - 1u) * v->step) >> 16) + 4u;   /* and two past the last */
		if (h > v->in_frames) h = v->in_frames;
		if (h > low && (h - low) * fb + STORE_SPARE > sizeof store) break;
		end = e; high = h;
	}
	piece.of = v; piece.from = f; piece.end = end;
	piece.phase = (uint32_t)((v->phase + (uint64_t)f * v->step) & 0xFFFFu);
	piece.v = (ms_run){ high > low ? high - low : 0, v->step, v->input_type, v->channels };
	if (high > low) {
		const uint32_t at = v->in_offset + low * fb;
		piece.in = (const uint8_t *)store + (at & 15u);
		ms_fx_get(store, staging_ea + (at & ~15u), ((at & 15u) + (high - low) * fb + 15u) & ~15u);
	}
	return end;
}

#define RUN 64u   /* frames of one resample_run */

/* Adds input channel `ch` times `gain` and the envelope to x[0..frames). */
static void read_channel(const ms_voice *v, uint64_t staging_ea, int ch, float gain, float *x, uint32_t frames)
{
	for (uint32_t f = 0, end; f < frames; f = end) {
		end = stage(v, staging_ea, f, frames);
		/* f and end are multiples of MS_ENV_BLOCK, so every run has one gain.  `more` is free here: it only
		 * serves bands_of.  Its first part is the run's scratch, its end the run's samples. */
		_Static_assert(MS_RUN_ROOM(RUN) + RUN <= HALF && MS_ENV_BLOCK % RUN == 0, "a run fits `more`");
		float *const r = more + HALF - RUN;
		uint64_t phase = piece.phase;
		for (uint32_t n = f; n < end; n += RUN, phase += (uint64_t)v->step * RUN) {
			const uint32_t made = resample_run(&piece.v, piece.in, ch, phase, RUN, r, more, RUN);
			const float g = v->gain[n / MS_ENV_BLOCK] * gain;
			for (uint32_t i = 0; i < made; i++) x[n + i] += r[i] * g;
			if (made < RUN) return;   /* past the stream's data */
		}
	}
}

/* ---- voices ---- */

static void fade(float *x, int kind)
{
	float fc = 1.0f, fs = 0.0f;   /* cos / sin of n pi / 512 */
	for (int n = 0; n < HALF; n++) {
		x[n] *= 0.04f + 0.46f * (kind == MS_FADE_IN ? 1.0f - fc : 1.0f + fc);
		const float next = fc * MS_FADE_COS - fs * MS_FADE_SIN;
		fs = fs * MS_FADE_COS + fc * MS_FADE_SIN;
		fc = next;
	}
}

/* Direct output uses only HALF samples in each scratch channel. Save the
 * rising voice's copy in the unused half before fading the falling voice.
 * Both additions finish before a bus or equaliser can use the full block. */
static void voice_pair(const ms_voice *v, uint64_t staging_ea)
{
	const int stereo = v->channels == 2;
	for (int ch = 0; ch < v->channels; ch++) {
		float *x = ch ? b : a;
		memset(x, 0, HALF * sizeof(float));
		read_channel(v, staging_ea, ch, 1.0f, x, HALF);
		memcpy(x + HALF, x, HALF * sizeof(float));
	}
	for (int i = 0; i < 2; i++) {
		float *left = a + i * HALF, *right = b + i * HALF;
		fade(left, v[i].fade);
		add(left, v[i].dry[0], HALF);
		if (stereo) {
			fade(right, v[i].fade);
			add(right, v[i].dry[1], HALF);
		}
	}
}

static void voice(const ms_voice *v, uint64_t staging_ea)
{
	const int whole = v->target != MS_TARGET_OUTPUT || v->eq_offset;   /* a block, or only this period */
	if (v->eq_offset) ms_fx_get(bands, staging_ea + v->eq_offset, MS_FX_BANDS_BYTES);
	for (int ch = 0; ch < v->channels; ch += 2) {
		const int pair = ch + 1 < v->channels;
		if (zero(v->dry[ch], MS_CHANNELS) && (!pair || zero(v->dry[ch + 1], MS_CHANNELS))) continue;
		memset(a, 0, sizeof a); memset(b, 0, sizeof b);
		read_channel(v, staging_ea, ch, 1.0f, a, whole ? N : HALF);
		if (pair) read_channel(v, staging_ea, ch + 1, 1.0f, b, whole ? N : HALF);
		if (!whole) {
			if (v->fade) { fade(a, v->fade); fade(b, v->fade); }
		} else if (!v->raw || v->eq_offset) {
			window(a); window(b);
			if (v->eq_offset) ms_eq_filter(a, b, bands);
			if (v->raw) { unwindow(a); unwindow(b); }   /* equalised by a bus before that one */
		}
		add(a, v->dry[ch], whole ? N : HALF);
		if (pair) add(b, v->dry[ch + 1], whole ? N : HALF);
	}
}

/* ---- chains ---- */

/* The factors of every equaliser in `set`, multiplied, into `bands`; 0 when there is none. */
static const float *bands_of(uint32_t set)
{
	int any = 0;
	for (int n = 0; set; n++, set >>= 1) {
		if (!(set & 1u)) continue;
		ms_fx_get(any ? more : bands, job->bands_ea + (uint64_t)(uint32_t)n * MS_FX_BANDS_BYTES, MS_FX_BANDS_BYTES);
		if (any) for (int i = 0; i < HALF; i++) bands[i] *= more[i];
		any = 1;
	}
	return any ? bands : 0;
}

static void get_way(uint32_t i) { ms_fx_get(&way, job->outs_ea + (uint64_t)i * sizeof way, sizeof way); }

/* Two blocks of samples of a chain along `way`; changes them. */
static void send_samples(float *x, float *y, const float *vx, const float *vy, const float *eq)
{
	const int windowed = !chain.time || !way.raw || eq;
	if (chain.time && windowed) { window(x); window(y); }
	if (eq) ms_eq_filter(x, y, eq);
	if (way.raw && windowed) { unwindow(x); unwindow(y); }
	add(x, vx, N);
	if (vy) add(y, vy, N);
}

/* The channels in `store` along each way from `first` on.  `spectra`: they are spectra. */
static void send_bus(uint32_t first, uint32_t count, int spectra)
{
	for (uint32_t i = first; i < first + count; i++) {
		get_way(i);
		const float *eq = bands_of(way.eq);
		enter(way.target);
		for (int ch = 0; ch < MS_CHANNELS; ch += 2) {
			if ((zero(way.m[ch], MS_CHANNELS) || zero(store[ch], N)) && (zero(way.m[ch + 1], MS_CHANNELS) || zero(store[ch + 1], N))) continue;
			if (spectra) {
				ms_fx_inverse(store[ch], store[ch + 1], eq, a, b);
				if (way.raw) { unwindow(a); unwindow(b); }
				add(a, way.m[ch], N); add(b, way.m[ch + 1], N);
			} else {
				memcpy(a, store[ch], sizeof a); memcpy(b, store[ch + 1], sizeof b);
				send_samples(a, b, way.m[ch], way.m[ch + 1], eq);
			}
		}
	}
}

/* Runs the chain's slots; `one` is a stream's block, changed in place, or 0 for a bus (its channels are in
 * `store`).  Returns whether an effect asked to go on.  Uses b, and a for a bus. */
static int run_slots(float *one)
{
	int alive = 0, loaded = 0;
	for (int s = 0; s < MS_DSP_SLOTS; s++) {
		const ms_fx_slot *sl = &chain.slot[s];
		if (sl->page < 0) continue;
		if (!loaded) {
			leave();   /* the effects write over the block */
			ms_fx_get(param, chain.slots_ea, sizeof param);
		}
		loaded = 1;
		char *p = (char *)param[s];
		ms_fx_plug plug;
		memset(&plug, 0, sizeof plug);
		ms_fx_setup(sl->page, sl->entry, &plug);
		ms_fx_info info;
		memset(&info, 0, sizeof info);
		info.state = chain.state;
		info.samples = N;
		if (sl->start && plug.init) plug.init(p, work, &info);
		if (plug.domain == chain.time && plug.apply) {   /* measured: the other kind is started, but never applied */
			if (one) {
				info.call = -1;
				alive |= plug.apply(one, b, p, work, &info) != 0;
				memcpy(one, b, sizeof b);
			} else for (int n = 0; n < MS_CHANNELS; n++) {   /* in order, each on what the last one left (measured) */
				const unsigned in = chain.mask[s][0][n], out = chain.mask[s][1][n];
				if (!in) continue;
				int any = 0;
				for (int ch = 0; ch < MS_CHANNELS; ch++) {
					if (!(in >> ch & 1u)) continue;
					if (any) for (int i = 0; i < N; i++) a[i] += store[ch][i];
					else memcpy(a, store[ch], sizeof a);
					any = 1;
				}
				info.call = n; info.in_mask = (char)in; info.out_mask = (char)out;
				(void)plug.apply(a, b, p, work, &info);
				for (int ch = 0; ch < MS_CHANNELS; ch++) if (out >> ch & 1u) memcpy(store[ch], b, sizeof b);
			}
		}
		ms_fx_put_params(param[s], chain.slots_ea + (uint64_t)(uint32_t)s * MS_DSP_PARAM_STRIDE);
	}
	return alive;
}

static int stream_chain(const ms_voice *v, uint64_t staging_ea)
{
	float *const one = a, *const x = store[0], *const y = store[1];   /* x, y: free once the input is read */
	memset(one, 0, sizeof a);
	for (int ch = 0; ch < v->channels; ch++) if (chain.gain[ch] != 0.0f) read_channel(v, staging_ea, ch, chain.gain[ch], one, N);
	piece.of = 0;
	if (!chain.time) {
		window(one);
		ms_fx_forward(one, 0, x, y);
		if (v->eq_offset) {
			ms_fx_get(bands, staging_ea + v->eq_offset, MS_FX_BANDS_BYTES);
			for (int k = 0; k < HALF; k++) { one[2 * k] *= bands[k]; one[2 * k + 1] *= bands[k]; }
		}
	}
	const int alive = run_slots(one);
	for (uint32_t i = chain.first_out; i < chain.first_out + chain.wet_outs; i++) {
		get_way(i);
		const float *eq = bands_of(way.eq);
		enter(way.target);
		if (chain.time) {
			memcpy(x, one, sizeof a); memset(y, 0, sizeof a);
			send_samples(x, y, way.m[0], 0, eq);
		} else {
			ms_fx_inverse(one, 0, eq, x, y);
			if (way.raw) unwindow(x);
			add(x, way.m[0], N);
		}
	}
	return alive;
}

static void bus_chain(void)
{
	const int t = MS_TARGET_BUS(chain.bus);
	if (current == t) { memcpy(store, block, sizeof store); current = NONE; }   /* nothing plays into it any more */
	else if (started >> t & 1u) ms_fx_get(store, block_ea(t), MS_FX_BLOCK_BYTES);
	else memset(store, 0, sizeof store);
	send_bus(chain.first_out, chain.dry_outs, 0);
	const float *own = chain.own_eq ? bands_of(1u << chain.bus) : 0;
	for (int ch = 0; ch < MS_CHANNELS; ch++) {
		if (chain.gain[0] != 1.0f) for (int i = 0; i < N; i++) store[ch][i] *= chain.gain[0];
		if (chain.time || !(ch & 1) || (zero(store[ch - 1], N) && zero(store[ch], N))) continue;
		ms_fx_forward(store[ch - 1], store[ch], a, b);
		if (own) for (int i = 0; i < N; i++) { store[ch - 1][i] *= own[i >> 1]; store[ch][i] *= own[i >> 1]; }
	}
	(void)run_slots(0);
	send_bus(chain.first_out + chain.dry_outs, chain.wet_outs, !chain.time);
}

uint32_t ms_fx_render(const ms_fx_job *j, const ms_voice *voices, uint32_t count, uint64_t staging_ea,
                      const float **out, int batch, int final)
{
	static int tables_ready, kept;   /* kept: the output's block of the last period is in main memory */
	job = j;
	piece.of = 0;
	current = NONE;
	if (!tables_ready) { ms_eq_tables(); tables_ready = 1; }
	if (batch == MS_BATCH_RESTART) kept = 0;
	if (batch != MS_BATCH_MORE) {
		started = kept ? 1u : 0u;
		enter(MS_TARGET_OUTPUT);
		if (kept) for (int sp = 0; sp < MS_CHANNELS; sp++) {
			memcpy(block[sp], block[sp] + HALF, HALF * sizeof(float));
			memset(block[sp] + HALF, 0, HALF * sizeof(float));
		}
		kept = 0;
	}
	ms_fx_pages(job);
	decode(voices, count, staging_ea);

	/* the voices, target by target: each change of target moves two blocks */
	uint64_t targets = 0;
	for (uint32_t i = 0; i < count; i++) if (voices[i].target >= 0) targets |= (uint64_t)1 << voices[i].target;
	for (int t = 0; targets; t++, targets >>= 1) {
		if (!(targets & 1u)) continue;
		enter(t);
		for (uint32_t i = 0; i < count; i++) {
			const ms_voice *v = &voices[i];
			if (v->target != t) continue;
			/* read_channel includes the envelope, but not its look-ahead. */
			if (ms_fade_pair(v, count - i) && !memcmp(v->gain, v[1].gain, MS_ENV_BLOCKS * sizeof(float))) {
				voice_pair(v, staging_ea);
				i++;
			} else {
				voice(v, staging_ea);
			}
		}
	}
	uint32_t alive = 0;
	for (uint32_t i = 0; i < job->stream_chains + job->bus_chains; i++) {
		ms_fx_get(&chain, job->chains_ea + (uint64_t)i * sizeof chain, sizeof chain);
		if (i >= job->stream_chains) bus_chain();
		else if (stream_chain(&voices[chain.voice], staging_ea)) alive |= 1u << i;
	}
	if (final) {
		enter(MS_TARGET_OUTPUT);
		float *o = store[0];   /* nothing else needs it any more */
		for (int n = 0; n < HALF; n++)
			for (int sp = 0; sp < MS_CHANNELS; sp++) *o++ = block[sp][n];
		*out = store[0];
		kept = 1;
	}
	leave();
	return alive;
}
