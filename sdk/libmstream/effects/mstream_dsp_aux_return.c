/* Auxiliary return: what the sends have added up since the last block joins the sound; the buffer is empty again. */
#include "fx_dsp.h"

typedef struct work_area {
	vf sum[QUADS];
	ms_fx_aux_return_head head;
} work_area;

static int apply(float *in, float *out, char *param, void *work, CellMSEffectInfo *info)
{
	work_area *w = work;
	const uint32_t memory = ((const ms_fx_aux_return_param *)param)->memory, channel = (uint32_t)fx_channel(info);
	const int quads = fx_quads(info);
	const vf *x = (const vf *)in;
	vf *y = (vf *)out;
	for (int i = 0; i < quads; i++) y[i] = x[i];
	if (!memory) return 0;
	fx_get(&w->head, memory, sizeof w->head);
	fx_wait();
	if (w->head.mark != MS_FX_AUX_MARK || channel >= w->head.channels) return 0;
	const uint32_t ea = memory + MS_FX_AUX_HEAD_BYTES + channel * MS_FX_AUX_BUFFER_BYTES;
	const vf thru = fx_splat(w->head.thru[channel]);
	fx_get(w->sum, ea, (uint32_t)quads * 16);
	fx_wait();
	for (int i = 0; i < quads; i++) y[i] = x[i] * thru + w->sum[i];
	/* all of it, also after a short block: what is left would sound in a later one */
	for (int i = 0; i < QUADS; i++) w->sum[i] = fx_splat(0.0f);
	fx_put(w->sum, ea, MS_FX_AUX_BUFFER_BYTES);
	fx_wait();
	return 0;
}

void DSPPlugInSetup(CellMSEffect *e) { e->init = 0; e->apply = apply; e->domain = CELL_MS_EFFECT_TIME; }
