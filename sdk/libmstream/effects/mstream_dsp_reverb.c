/* Reverb: the filtered input goes into the application's memory and is read there several times.
 *   reflections = the input some time ago, seven times
 *   tail        = the input some time ago, three times, through three all-passes into eight lines; what comes
 *                 out of the lines goes back into all of them, mixed so that no line gets more than there was
 *   out         = dry + reflections + tail
 * Every one of these times is longer than a block (1024): all that is read was made by earlier blocks.
 * The block is done in halves; what is kept is the state after the first one. */
#include "fx_dsp.h"

#define PARTS      2
#define PART_QUADS (QUADS / PARTS)
#define LINES      MS_FX_REVERB_LINES
#define TAPS       MS_FX_REVERB_TAPS
#define READS      MS_FX_REVERB_READS

typedef struct work_area {
	ms_fx_reverb_head head;
	vf line[LINES][PART_QUADS + 1];
	vf read[2][PART_QUADS + 1];
	vf past[PART_QUADS];                   /* also what goes into the tail */
	vf pass[MS_FX_REVERB_PASSES / 4 + 3 * PART_QUADS];
} work_area;
_Static_assert(sizeof(work_area) <= 40960, "work memory");

static const uint16_t length[LINES] = MS_FX_REVERB_LENGTHS;
static const uint16_t pass_quads[3] = { MS_FX_REVERB_PASS0 / 4, MS_FX_REVERB_PASS1 / 4, MS_FX_REVERB_PASS2 / 4 };

/* `quads` from the ring of `size` samples, `ago` samples before `at` + `ahead`; the first sample that is
 * wanted is number (4 - ago % 4) % 4 of what comes. */
static void ring_get(vf *to, uint32_t ring, uint32_t size, uint32_t at, uint32_t ahead, uint32_t ago, uint32_t quads)
{
	uint32_t from = at + ahead + size - ((ago + 3) & ~3u);
	if (from >= size) from -= size;
	const uint32_t first = quads * 4 < size - from ? quads * 4 : size - from;
	fx_get(to, ring + from * 4, first * 4);
	if (first < quads * 4) fx_get(to + first / 4, ring, (quads * 4 - first) * 4);
}
static void ring_put(const vf *what, uint32_t ring, uint32_t size, uint32_t at)
{
	const uint32_t first = PART_QUADS * 4 < size - at ? PART_QUADS * 4 : size - at;
	fx_put(what, ring + at * 4, first * 4);
	if (first < PART_QUADS * 4) fx_put(what + first / 4, ring, (PART_QUADS * 4 - first) * 4);
}
static inline vi shift_of(uint32_t ago)
{
	const int32_t s = (int32_t)(-ago & 3u);
	return (vi){ s, s + 1, s + 2, s + 3 };
}

/* One of the two filters over a part, four samples at a time: what comes out and what the integrators hold
 * are sums of the four samples and the two values held before, each times what it alone would give. */
static void filter(vf *v, const ms_fx_corner *f, int high, float held[2])
{
	vf gives[6], leaves[6];
	for (int k = 0; k < 6; k++) {
		float a = k == 4, b = k == 5, y[4];
		for (int i = 0; i < 4; i++) {
			const float x = i == k, d = x - b, band = f->a1 * a + f->a2 * d, low = b + f->a2 * a + f->a3 * d;
			y[i] = high ? x - MS_FX_REVERB_K * band - low : low;
			a = 2.0f * band - a;
			b = 2.0f * low - b;
		}
		gives[k] = (vf){ y[0], y[1], y[2], y[3] };
		leaves[k] = (vf){ a, b, 0.0f, 0.0f };
	}
	vf s = { held[0], held[1], 0.0f, 0.0f };
	for (int i = 0; i < PART_QUADS; i++) {
		const vf x0 = fx_splat(v[i][0]), x1 = fx_splat(v[i][1]), x2 = fx_splat(v[i][2]), x3 = fx_splat(v[i][3]), a = fx_splat(s[0]), b = fx_splat(s[1]);
		v[i] = gives[0] * x0 + gives[1] * x1 + gives[2] * x2 + gives[3] * x3 + gives[4] * a + gives[5] * b;
		s = leaves[0] * x0 + leaves[1] * x1 + leaves[2] * x2 + leaves[3] * x3 + leaves[4] * a + leaves[5] * b;
	}
	held[0] = s[0]; held[1] = s[1];
}

static int apply(float *in, float *out, char *param, void *work, CellMSEffectInfo *info)
{
	work_area *w = work;
	const ms_fx_reverb_param *p = (const ms_fx_reverb_param *)param;
	const uint32_t c = (uint32_t)fx_channel(info);
	const vf *x = (const vf *)in;
	vf *y = (vf *)out;
	if (c >= p->channels) {
		for (int i = 0; i < QUADS; i++) y[i] = x[i];
		return 0;
	}
	const uint32_t head = p->memory + c * MS_FX_REVERB_BYTES, kept = head + (uint32_t)sizeof(ms_fx_reverb_head);
	const uint32_t past = kept + MS_FX_REVERB_PASSES * 4, lines = past + MS_FX_REVERB_PAST * 4;
	const ms_fx_reverb_set *s = &w->head.set;
	ms_fx_reverb_past *now = &w->head.past;
	vf *pass[3];
	pass[0] = w->pass;
	pass[1] = pass[0] + pass_quads[0] + PART_QUADS;
	pass[2] = pass[1] + pass_quads[1] + PART_QUADS;
	fx_get(&w->head, head, sizeof w->head.set + sizeof w->head.past);
	for (uint32_t k = 0, from = kept; k < 3; from += pass_quads[k] * 16u, k++) fx_get(pass[k], from, pass_quads[k] * 16u);
	fx_wait();

	/* the low-pass of the lines, four samples at a time, as in filter() */
	const float d = s->pole, d2 = d * d, d3 = d2 * d;
	const vf l0 = { 1.0f, d, d2, d3 }, l1 = { 0.0f, 1.0f, d, d2 }, l2 = { 0.0f, 0.0f, 1.0f, d }, l3 = { 0.0f, 0.0f, 0.0f, 1.0f }, ly = { d, d2, d3, d2 * d2 };
	const vf rest = fx_splat(1.0f - d), g = fx_splat(0.62f), half = fx_splat(0.5f), quarter = fx_splat(0.25f), dry = fx_splat(s->dry), late = fx_splat(s->late);
	const uint32_t at = now->at;
	uint32_t line_at[LINES];
	vf low[LINES];
	for (int i = 0; i < LINES; i++) { line_at[i] = now->line_at[i]; low[i] = fx_splat(now->low[i]); }

	for (uint32_t part = 0; part < PARTS; part++) {
		const uint32_t ahead = part * PART_QUADS * 4;
		const vf *v = x + part * PART_QUADS;
		vf *o = y + part * PART_QUADS;
		uint32_t ring = lines;
		for (int i = 0; i < LINES; i++) {
			const uint32_t size = MS_FX_REVERB_LINE(length[i]);
			ring_get(w->line[i], ring, size, line_at[i], ahead, length[i], PART_QUADS + 1);
			ring += size * 4;
		}
		ring_get(w->read[0], past, MS_FX_REVERB_PAST, at, ahead, s->tap_at[0], PART_QUADS + 1);
		for (int i = 0; i < PART_QUADS; i++) { o[i] = v[i] * dry; w->past[i] = fx_splat(0.0f); }
		for (int t = 0; t < READS; t++) {              /* one is read while the one before is added */
			if (t + 1 < READS) ring_get(w->read[~t & 1], past, MS_FX_REVERB_PAST, at, ahead, s->tap_at[t + 1], PART_QUADS + 1);
			fx_wait();
			const vf *r = w->read[t & 1], volume = fx_splat(s->tap[t]);
			const vi shift = shift_of(s->tap_at[t]);
			vf *to = t < TAPS ? o : w->past;
			for (int i = 0; i < PART_QUADS; i++) to[i] += __builtin_shuffle(r[i], r[i + 1], shift) * volume;
		}

		for (int i = 0; i < PART_QUADS; i++) {
			vf a = w->past[i];
			for (int k = 0; k < 3; k++) {
				const vf old = pass[k][i], into = a + g * old;
				pass[k][i + pass_quads[k]] = into;
				a = old - g * into;
			}
			vf l[LINES];
			for (int k = 0; k < LINES; k++) {
				const vf z = __builtin_shuffle(w->line[k][i], w->line[k][i + 1], shift_of(length[k])) * rest;
				l[k] = low[k] = l0 * fx_splat(z[0]) + l1 * fx_splat(z[1]) + l2 * fx_splat(z[2]) + l3 * z + ly * fx_splat(low[k][3]);
			}
			o[i] += late * (l[0] - l[1] + l[2] + l[3] - l[4] + l[5] - l[6] - l[7]);
			const vf mixed = quarter * (l[0] + l[1] + l[2] + l[3] + l[4] + l[5] + l[6] + l[7]), more = half * a, less = -more;
			const vf fresh[LINES] = { more, more, less, less, less, less, more, more };
			for (int k = 0; k < LINES; k++) w->line[k][i] = fresh[k] + fx_splat(s->line[k]) * (l[k] - mixed);
		}
		for (int k = 0; k < 3; k++) for (int i = 0; i < pass_quads[k]; i++) pass[k][i] = pass[k][i + PART_QUADS];
		if (part) break;

		/* the next block starts here */
		for (int i = 0; i < PART_QUADS; i++) w->past[i] = v[i];
		for (int k = 0; k < 2; k++) filter(w->past, &s->in[k], k, now->in[k]);
		ring_put(w->past, past, MS_FX_REVERB_PAST, at);
		ring = lines;
		for (int i = 0; i < LINES; i++) {
			const uint32_t size = MS_FX_REVERB_LINE(length[i]), next = line_at[i] + PART_QUADS * 4;
			ring_put(w->line[i], ring, size, line_at[i]);
			now->line_at[i] = next < size ? next : next - size;
			now->low[i] = low[i][3];
			ring += size * 4;
		}
		now->at = at + PART_QUADS * 4 < MS_FX_REVERB_PAST ? at + PART_QUADS * 4 : at + PART_QUADS * 4 - MS_FX_REVERB_PAST;
		for (uint32_t k = 0, to = kept; k < 3; to += pass_quads[k] * 16u, k++) fx_put(pass[k], to, pass_quads[k] * 16u);
		fx_put(now, head + (uint32_t)offsetof(ms_fx_reverb_head, past), sizeof *now);
		fx_wait();
	}
	return 1;
}

void DSPPlugInSetup(CellMSEffect *e) { e->init = 0; e->apply = apply; e->domain = CELL_MS_EFFECT_TIME; }
