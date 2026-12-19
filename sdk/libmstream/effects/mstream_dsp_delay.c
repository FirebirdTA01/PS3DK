/* Delay: a line of one second in the application's memory, read at up to four places.
 *   line = input x its volume through two filters, plus each tap x its feedback
 *   out  = dry + each tap x its volume;  a tap = the line some time ago, through the tap's filter
 * The block is done in quarters, the shortest delay: what a tap reads in a quarter is either in
 * main memory or was made in an earlier quarter of this block. */
#include "fx_dsp.h"

#define PART_QUADS (MS_FX_DELAY_MIN / 4)

typedef struct work_area {
	ms_fx_delay_head head;
	uint8_t pad[64];
	vf tap[MS_FX_TAPS][QUADS];
	vf line[QUADS];
} work_area;

/* Samples from the line; `at` and `count` are multiples of 4. */
static void line_get(vf *to, uint32_t line, uint32_t at, uint32_t count)
{
	const uint32_t first = count < MS_FX_LINE - at ? count : MS_FX_LINE - at;
	if (first) fx_get(to, line + at * 4, first * 4);
	if (count > first) fx_get(to + first / 4, line, (count - first) * 4);
}

static int apply(float *in, float *out, char *param, void *work, CellMSEffectInfo *info)
{
	work_area *w = work;
	const ms_fx_delay_param *p = (const ms_fx_delay_param *)param;
	const uint32_t c = (uint32_t)fx_channel(info);
	const vf *x = (const vf *)in;
	vf *y = (vf *)out;
	if (c >= p->channels) {
		for (int i = 0; i < QUADS; i++) y[i] = x[i];
		return 0;
	}
	const uint32_t head = p->memory + c * (uint32_t)sizeof(ms_fx_delay_head);
	const uint32_t line = p->memory + p->channels * (uint32_t)sizeof(ms_fx_delay_head) + c * (MS_FX_LINE * 4);
	const ms_fx_delay_set *s = &w->head.set;
	ms_fx_delay_past *past = &w->head.past;
	fx_get(&w->head, head, sizeof w->head.set + sizeof w->head.past);
	fx_wait();

	const uint32_t at = past->at;
	fx_biquad fin[2], ftap[MS_FX_TAPS];
	vf xi[2], yi[2], xt[MS_FX_TAPS], yt[MS_FX_TAPS];
	for (int k = 0; k < 2; k++) {
		fx_biquad_init(&fin[k], &s->in[k]);
		xi[k] = (vf){ 0, 0, past->in[k].x2, past->in[k].x1 }; yi[k] = (vf){ 0, 0, past->in[k].y2, past->in[k].y1 };
	}
	for (int t = 0; t < MS_FX_TAPS; t++) {
		const uint32_t d = s->samples[t], old = d < CELL_MS_EFFECT_BLOCK ? d : CELL_MS_EFFECT_BLOCK;
		fx_biquad_init(&ftap[t], &s->tap[t]);
		xt[t] = (vf){ 0, 0, past->tap[t].x2, past->tap[t].x1 }; yt[t] = (vf){ 0, 0, past->tap[t].y2, past->tap[t].y1 };
		line_get(w->tap[t], line, at >= d ? at - d : at + MS_FX_LINE - d, old);
	}
	fx_wait();

	for (int part = 0; part < QUADS; part += PART_QUADS) {
		vf *l = w->line + part, *o = y + part;
		const vf *v = x + part;
		const vf dry = fx_splat(s->dry), input = fx_splat(s->input);
		for (int i = 0; i < PART_QUADS; i++) { l[i] = v[i] * input; o[i] = v[i] * dry; }
		for (int k = 0; k < 2; k++) if (s->in[k].on) for (int i = 0; i < PART_QUADS; i++) l[i] = fx_biquad_step(&fin[k], l[i], &xi[k], &yi[k]);
		for (int t = 0; t < MS_FX_TAPS; t++) {
			vf *r = w->tap[t] + part;
			const vf volume = fx_splat(s->volume[t]), feedback = fx_splat(s->feedback[t]);
			if (s->tap[t].on) for (int i = 0; i < PART_QUADS; i++) r[i] = fx_biquad_step(&ftap[t], r[i], &xt[t], &yt[t]);
			for (int i = 0; i < PART_QUADS; i++) { o[i] += r[i] * volume; l[i] += r[i] * feedback; }
		}
		/* a later quarter of this block may read what this one wrote */
		for (int t = 0; t < MS_FX_TAPS; t++)
			for (uint32_t i = 0, to = (uint32_t)part + s->samples[t] / 4; i < PART_QUADS && to + i < QUADS; i++) w->tap[t][to + i] = l[i];
		if (part == HALF_QUADS - PART_QUADS) {       /* the next block starts here */
			for (int k = 0; k < 2; k++) past->in[k] = (ms_fx_past){ xi[k][2], xi[k][3], yi[k][2], yi[k][3] };
			for (int t = 0; t < MS_FX_TAPS; t++) past->tap[t] = (ms_fx_past){ xt[t][2], xt[t][3], yt[t][2], yt[t][3] };
			past->at = (at + 512) % MS_FX_LINE;
		}
	}
	const uint32_t first = MS_FX_LINE - at < 512 ? MS_FX_LINE - at : 512;
	fx_put(w->line, line + at * 4, first * 4);
	if (first < 512) fx_put(w->line + first / 4, line, (512 - first) * 4);
	fx_put(past, head + (uint32_t)offsetof(ms_fx_delay_head, past), sizeof *past);
	fx_wait();
	return 1;
}

void DSPPlugInSetup(CellMSEffect *e) { e->init = 0; e->apply = apply; e->domain = CELL_MS_EFFECT_TIME; }
