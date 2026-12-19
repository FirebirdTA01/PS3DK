/* Auxiliary send: the sound passes, and a part of it is added to the buffers of auxiliary returns. */
#include "fx_dsp.h"

typedef struct work_area {
	vf sum[QUADS];
	ms_fx_aux_return_head head;
	ms_fx_aux_entry entry[2];
} work_area;

static int apply(float *in, float *out, char *param, void *work, CellMSEffectInfo *info)
{
	work_area *w = work;
	const ms_fx_aux_send_param *p = (const ms_fx_aux_send_param *)param;
	const uint32_t channel = (uint32_t)fx_channel(info);
	const int quads = info->samples > 0 && info->samples < CELL_MS_EFFECT_BLOCK ? info->samples / 4 : QUADS;
	const vf *x = (const vf *)in;
	vf *y = (vf *)out;
	for (int i = 0; i < QUADS; i++) y[i] = x[i];
	if (channel >= p->channels) return 0;
	for (uint32_t s = 0; s < p->sends; s++) {
		/* read anew for each block: the application changes the volumes while the sound plays */
		const uint32_t n = channel * p->sends + s, odd = n & 1;
		fx_get(&w->entry[odd], p->memory + n * (uint32_t)sizeof w->entry[0], sizeof w->entry[0]);
		fx_wait();
		const uint32_t to = w->entry[odd].to & ~15u, buffer = w->entry[odd].to & 15u;
		const float volume = w->entry[odd].volume;
		if (!to || volume == 0.0f) continue;
		fx_get(&w->head, to, sizeof w->head);
		fx_wait();
		if (w->head.mark != MS_FX_AUX_MARK || buffer >= w->head.channels) continue;
		const uint32_t ea = to + MS_FX_AUX_HEAD_BYTES + buffer * MS_FX_AUX_BUFFER_BYTES;
		fx_get(w->sum, ea, (uint32_t)quads * 16);
		fx_wait();
		for (int i = 0; i < quads; i++) w->sum[i] += x[i] * fx_splat(volume);
		fx_put(w->sum, ea, (uint32_t)quads * 16);
		fx_wait();                                            /* the next send may go to the same buffer */
	}
	return 0;
}

void DSPPlugInSetup(CellMSEffect *e) { e->init = 0; e->apply = apply; e->domain = CELL_MS_EFFECT_TIME; }
