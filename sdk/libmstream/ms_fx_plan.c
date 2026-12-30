/* libmstream: the PPU's part of rendering with effects (see ms_fx.h): which effects run in
 * this period, the chains of each batch, and what the effects answered. */
#include <string.h>
#include "ms_fx_plan.h"

static ms_fx_job fx_job;
static ms_fx_chain fx_chains[MS_FX_MAX_VOICES + MS_FX_MAX_BUSES] __attribute__((aligned(128)));
static ms_fx_out fx_outs[MS_FX_MAX_OUTS] __attribute__((aligned(128)));
static int fx_stream[MS_FX_MAX_VOICES];
static int chains, outs;

static ms_path bus_outs[MS_MAX_FX_PATHS];
static uint8_t bus_order[MS_FX_MAX_BUSES];
static int bus_out_count, bus_count;

const ms_fx_job *ms_fx_current(void) { return &fx_job; }

static int slot_runs(const ms_system *sys, const ms_slot *s, int *page, uint32_t *entry)
{
	if (s->handle == MS_DSP_OFF || (s->flags & MS_SLOT_BYPASS)) return 0;
	const ms_dsp_effect *e = ms_dsp_find(&sys->dsp, s->handle, page);
	if (!e) return 0;
	if (entry) *entry = e->entry;
	return 1;
}

static int any_runs(const ms_system *sys, const ms_slot *s)
{
	int page;
	for (int i = 0; i < MS_DSP_SLOTS; i++) if (slot_runs(sys, s + i, &page, 0)) return 1;
	return 0;
}

int ms_fx_begin(ms_system *sys, ms_path *paths)
{
	for (int s = 0; s < sys->config.streams; s++) {
		sys->streams[s].fx_on = (sys->streams[s].status & MS_ST_ON) && any_runs(sys, ms_stream_slots(sys, s));
		sys->streams[s].fx_ran = 0;
	}
	sys->fx_buses = 0;
	for (int b = 0; b <= sys->config.subs; b++) {
		if (any_runs(sys, ms_bus_slots(sys, b))) sys->fx_buses |= 1u << b;
	}
	return ms_bus_paths_fx(sys, paths, bus_outs, &bus_out_count, bus_order, &bus_count);
}

void ms_fx_batch(void) { chains = outs = 0; }

/* Half of the table is for the buses, in whichever batch is the last. */
int ms_fx_room(void) { return chains < MS_FX_MAX_VOICES && outs + MS_MAX_PATHS <= MS_FX_MAX_OUTS - MS_MAX_FX_PATHS; }

/* An effect that is to start does so in this batch; a cellMSCoreSetDSP that comes while the SPU works marks it again. */
static ms_fx_chain *new_chain(const ms_system *sys, ms_slot *slots, int bus, int time)
{
	ms_fx_chain *c = &fx_chains[chains++];
	memset(c, 0, sizeof *c);
	c->slots_ea = (uint64_t)(uintptr_t)slots;
	c->bus = bus;
	c->time = time;
	c->first_out = (uint32_t)outs;
	for (int i = 0; i < MS_DSP_SLOTS; i++) {
		int page;
		c->slot[i].page = slot_runs(sys, &slots[i], &page, &c->slot[i].entry) ? page : -1;
		c->slot[i].start = (slots[i].flags & MS_SLOT_START) != 0;
		if (c->slot[i].page >= 0) slots[i].flags &= ~MS_SLOT_START;
	}
	return c;
}

static int is_raw(const ms_system *sys, int target)
{
	return target != MS_TARGET_OUTPUT && (sys->now.time_buses >> (target - 1) & 1u);
}

static ms_fx_out *new_out(const ms_system *sys, int target, uint32_t eq)
{
	ms_fx_out *o = &fx_outs[outs++];
	memset(o, 0, sizeof *o);
	o->target = target; o->raw = is_raw(sys, target); o->eq = eq;
	return o;
}

void ms_fx_stream(const ms_system *sys, int s, const ms_stream *st, int voice, int state, int audible, const ms_path *paths, int count)
{
	ms_fx_chain *c;
	fx_stream[chains] = s;
	c = new_chain(sys, ms_stream_slots(sys, s), -1, ms_stream_time(sys, st));
	c->voice = voice;
	c->state = state;
	memcpy(c->gain, st->wet_in_gains, sizeof c->gain);
	if (!audible || st->bypass_wet) return;   /* measured: the effects run all the same */
	for (int p = 0; p < count; p++) {
		const float g = st->route_wet[paths[p].bus];
		if (g == 0.0f) continue;
		ms_fx_out *o = 0;
		for (int i = (int)c->first_out; i < outs; i++)
			if (fx_outs[i].target == paths[p].target && fx_outs[i].eq == paths[p].eq) o = &fx_outs[i];
		if (!o) o = new_out(sys, paths[p].target, paths[p].eq);
		for (int k = 0; k < MS_CHANNELS; k++)
			for (int j = 0; j < MS_CHANNELS; j++) o->m[0][j] += g * st->wet[0][k] * paths[p].m[k][j];
	}
	c->wet_outs = (uint32_t)outs - c->first_out;
}

void ms_fx_close(const ms_system *sys, int final)
{
	fx_job.stream_chains = (uint32_t)chains;
	for (int i = 0; final && !sys->now.paused && i < bus_count; i++) {
		const int b = bus_order[i];
		ms_fx_chain *c = new_chain(sys, ms_bus_slots(sys, b), b, (int)(sys->now.time_buses >> b & 1u));
		c->gain[0] = sys->now.wet_in_gain[b];
		c->own_eq = !c->time && (sys->now.eq_wet >> b & 1u);
		memcpy(c->mask, sys->masks[b * MS_DSP_SLOTS], sizeof c->mask);
		for (int way = 0; way < 2; way++) {
			const int first = outs;
			for (int p = 0; p < bus_out_count; p++) {
				if (bus_outs[p].bus != b || bus_outs[p].way != way) continue;
				ms_fx_out *o = new_out(sys, bus_outs[p].target, bus_outs[p].eq);
				memcpy(o->m, bus_outs[p].m, sizeof o->m);
			}
			*(way == MS_PATH_DRY ? &c->dry_outs : &c->wet_outs) = (uint32_t)(outs - first);
		}
	}
	fx_job.bus_chains = (uint32_t)chains - fx_job.stream_chains;
	fx_job.chains_ea = (uint64_t)(uintptr_t)fx_chains;
	fx_job.outs_ea = (uint64_t)(uintptr_t)fx_outs;
	fx_job.bands_ea = (uint64_t)(uintptr_t)sys->bus_bands;
	fx_job.blocks_ea = (uint64_t)(uintptr_t)sys->fx_blocks;
	fx_job.pages_ea = (uint64_t)(uintptr_t)sys->dsp.page[0].image;
	fx_job.pages = (uint32_t)sys->dsp.count;
	for (int i = 0; i < sys->dsp.count; i++) fx_job.page[i] = (ms_fx_page){ sys->dsp.page[i].epoch, sys->dsp.page[i].used };
}

void ms_fx_done(ms_system *sys, uint32_t alive)
{
	for (int i = 0; i < (int)fx_job.stream_chains; i++) {
		sys->streams[fx_stream[i]].fx_alive = alive >> i & 1u;
		sys->streams[fx_stream[i]].fx_ran = 1;
	}
}

void ms_fx_failed(ms_system *sys)
{
	for (int i = 0; i < chains; i++) {   /* what should have started has not */
		ms_slot *slots = (ms_slot *)(uintptr_t)fx_chains[i].slots_ea;
		for (int n = 0; n < MS_DSP_SLOTS; n++) if (fx_chains[i].slot[n].page >= 0 && fx_chains[i].slot[n].start) slots[n].flags |= MS_SLOT_START;
	}
	for (int i = 0; i < (int)fx_job.stream_chains; i++) {
		ms_stream *st = &sys->streams[fx_stream[i]];
		if (st->fx_tail && fx_chains[i].state) st->fx_tail = fx_chains[i].state;
	}
}

void ms_fx_end(ms_system *sys)
{
	for (int s = 0; s < sys->config.streams; s++) {
		ms_stream *st = &sys->streams[s];
		if (!st->fx_tail || !(st->status & MS_ST_ON) || st->paused) continue;
		if (st->fx_on && !st->fx_ran) continue;   /* a batch failed first: there is no answer yet */
		if (!st->fx_on || !st->fx_alive) {
			ms_event_push(sys, s, MS_CB_CLOSESTREAM, 0, 0);
			st->status = MS_ST_CLOSED;
		} else if (!st->fx_told) {   /* measured: once, when CLOSESTREAM would have come */
			ms_event_push(sys, s, MS_CB_FINISHEDDRY, 0, 0);
			st->fx_told = 1;
		}
	}
}
