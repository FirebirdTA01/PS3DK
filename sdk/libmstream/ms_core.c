/* libmstream internal core (see ms_core.h). */
#include <string.h>
#include "ms_core.h"
#include "ms_fx.h"
#include "ms_voice.h"

#define MS_MAGIC 0x4d535953u /* 'MSYS' */

int32_t ms_needed_size(const ms_config *c, const char **why)
{
	if (c->streams < 1 || c->streams > MS_MAX_STREAMS) { if (why) *why = "max streams"; return -1; }
	if (c->subs < 0 || c->subs > MS_MAX_SUBS) { if (why) *why = "max subs"; return -1; }
	if (c->dsp_pages < 0 || c->dsp_pages > MS_MAX_DSP_PAGES) { if (why) *why = "dsp page size"; return -1; }
	int32_t n = 149161 + 3530 * c->streams + 68672 * c->subs + 12480 * c->dsp_pages;
	if (c->flags & MS_FLAG_DEBUG) n += 672;
	if (c->flags & MS_FLAG_ROUTABLE) n += 262144;
	return n;
}

static size_t align_up(size_t v, size_t a) { return (v + a - 1) & ~(a - 1); }

static uint8_t old_pool[MS_OLD_BYTES] __attribute__((aligned(16)));
static uint32_t old_taken;   /* a bit for each chunk */
ms_old_plan ms_old_planned = { -1, 0, 0, 0 };

uint32_t ms_old_take(uint32_t bytes)
{
	const uint32_t n = (bytes + MS_OLD_CHUNK - 1u) / MS_OLD_CHUNK;
	if (!n || n > MS_OLD_CHUNKS) return 0;
	const uint32_t run = n == MS_OLD_CHUNKS ? ~MS_OLD_CUT : (1u << n) - 1u;
	uint32_t taken = __atomic_load_n(&old_taken, __ATOMIC_RELAXED);
	for (uint32_t at = 0; at + n <= MS_OLD_CHUNKS;) {
		if (taken & run << at) { at++; continue; }
		if (__atomic_compare_exchange_n(&old_taken, &taken, taken | run << at, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) return run << at;
		at = 0;   /* somebody was faster */
	}
	return 0;
}

uint8_t *ms_old_at(uint32_t what) { return old_pool + (uint32_t)__builtin_ctz(what) * MS_OLD_CHUNK; }
void ms_old_give(uint32_t what) { __atomic_fetch_and(&old_taken, ~(what & ~MS_OLD_CUT), __ATOMIC_RELEASE); }
uint32_t ms_old_free(void) { return (uint32_t)__builtin_popcount(~__atomic_load_n(&old_taken, __ATOMIC_RELAXED) & ~MS_OLD_CUT); }

int ms_system_init(ms_system *sys, void *memory, const ms_config *c)
{
	const int32_t need = ms_needed_size(c, 0);
	if (need < 0 || !memory) return -1;
	/* our layout: the stream table, then their pending callbacks */
	size_t at = align_up((size_t)(uintptr_t)memory, 16) - (size_t)(uintptr_t)memory;
	const size_t streams_at = at;
	at += sizeof(ms_stream) * (size_t)c->streams;
	at = align_up(at, 16);
	const size_t events_at = at;
	at += sizeof(ms_event) * (size_t)c->streams;
	at = align_up(at, 16);
	const size_t routes_at = at;
	const size_t buses = (size_t)c->subs + 1u;
	at += sizeof(ms_route) * buses * buses * 2u;
	const size_t needed_at = at;
	at += (size_t)c->streams;
	at = align_up((size_t)(uintptr_t)memory + at, 128) - (size_t)(uintptr_t)memory;   /* for the SPU's transfers */
	const size_t slots_at = at, slots = ((size_t)c->streams + buses) * MS_DSP_SLOTS;
	at += sizeof(ms_slot) * slots;
	const size_t pages_at = at;
	at += (size_t)MS_DSP_PAGE_BYTES * (size_t)c->dsp_pages;
	const size_t masks_at = at;
	at += sizeof sys->masks[0] * buses * MS_DSP_SLOTS;
	size_t blocks_at = at, bands_at = at;
	if (c->dsp_pages) {
		blocks_at = align_up((size_t)(uintptr_t)memory + at, 128) - (size_t)(uintptr_t)memory;
		bands_at = blocks_at + (size_t)MS_FX_BLOCK_BYTES * (buses + 1u);
		at = bands_at + (size_t)MS_FX_BANDS_BYTES * buses;
	}
	if (at > (size_t)need) return -1;

	ms_render_reset();
	memset(sys, 0, sizeof *sys);
	sys->magic = MS_MAGIC;
	sys->config = *c;
	sys->memory = memory;
	sys->streams = (ms_stream *)((uint8_t *)memory + streams_at);
	sys->events = (ms_event *)((uint8_t *)memory + events_at);
	memset(sys->events, 0, sizeof(ms_event) * (size_t)c->streams);
	memset(sys->streams, 0, sizeof(ms_stream) * (size_t)c->streams);
	for (int i = 0; i < c->streams; i++)
		sys->streams[i].status = MS_ST_CLOSED;
	sys->needed = (uint8_t *)memory + needed_at;
	for (int b = 0; b <= MS_MAX_SUBS; b++) sys->bus_wet_in_gain[b] = 1.0f;   /* measured */
	sys->slots = (ms_slot *)(void *)((uint8_t *)memory + slots_at);
	memset(sys->slots, 0, sizeof(ms_slot) * slots);
	for (size_t i = 0; i < slots; i++) sys->slots[i].handle = MS_DSP_OFF;
	ms_dsp_init(&sys->dsp, (uint8_t *)memory + pages_at, c->dsp_pages);
	sys->masks = (char (*)[2][MS_CHANNELS])((uint8_t *)memory + masks_at);
	for (size_t i = 0; i < buses * MS_DSP_SLOTS; i++)
		for (int n = 0; n < MS_CHANNELS; n++) sys->masks[i][0][n] = sys->masks[i][1][n] = (char)(1 << n);   /* measured */
	if (c->dsp_pages) {
		sys->fx_blocks = (uint8_t *)memory + blocks_at;
		sys->fx_bands = (uint8_t *)memory + bands_at;
	}
	for (int b = 0; b < MS_PRIORITY_BANKS; b++) {
		sys->bank_threshold[b] = 10000000.0f;   /* CELL_MS_PRIORITY_MAX_THRESHOLD */
		sys->bank_limit[b] = MS_MAX_STREAMS;    /* CELL_MS_PRIORITY_UNLIMITED */
	}
	memset(sys->needed, 0, (size_t)c->streams);
	__atomic_store_n(&old_taken, 0, __ATOMIC_RELAXED);
	ms_old_planned.stream = -1; ms_old_planned.what = 0;   /* a plan that the last system did not finish owns nothing here */
	sys->routes = (ms_route *)((uint8_t *)memory + routes_at);
	memset(sys->routes, 0, sizeof(ms_route) * buses * buses * 2u);
	/* measured default: every sub-bus feeds master, dry and wet, ON at 1.0 */
	for (size_t b = 1; b < buses; b++)
		for (int path = 0; path < 2; path++) {
			ms_route *r = &sys->routes[(b * buses + 0) * 2 + (size_t)path];
			r->on = 1; r->volume = 1.0f;
		}
	return 0;
}

/* ---- bus routing --------------------------------------------------------- */

#define MS_BUS_FLAG 0x80000

static int bus_index(const ms_system *sys, int bus)
{
	const int b = bus & ~MS_BUS_FLAG;
	return b >= 0 && b <= sys->config.subs ? b : -1;
}

static ms_route *route_at(const ms_system *sys, int src, int dst, int path)
{
	const int buses = sys->config.subs + 1;
	return &sys->routes[((size_t)src * (size_t)buses + (size_t)dst) * 2 + (size_t)path];
}

/* would src -> dst (if on) close a cycle: is `to` reachable from `from`?  `seen` has a bit
 * for each bus already searched, so the time does not grow with the number of ways. */
static int reaches(const ms_system *sys, int from, int to, uint32_t *seen)
{
	if (from == to) return 1;
	if (*seen & (1u << from)) return 0;
	*seen |= 1u << from;
	const int buses = sys->config.subs + 1;
	for (int n = 0; n < buses; n++)
		if (n != from && (route_at(sys, from, n, MS_PATH_DRY)->on || route_at(sys, from, n, MS_PATH_WET)->on)
		    && reaches(sys, n, to, seen))
			return 1;
	return 0;
}

/* The bit of a bus's own equaliser on one of its ways, 0 while it is not used there, or the bus
 * works on samples: there no equaliser acts (measured). */
static uint32_t own_eq(const ms_system *sys, int b, int way)
{
	if (sys->time_buses >> b & 1u) return 0;
	return (way == MS_PATH_DRY ? sys->bus_eq_dry : sys->bus_eq_wet)[b] && sys->bus_eq_bands[b] ? 1u << b : 0;
}

/* One table of paths being filled: `room` entries at most, `later` buses (or ways of buses) still to come. */
struct table { ms_path *paths; int count, room, later; };

/* The entry of bus b for the set `eq` and the target, made when there is none.  A full table still
 * has room for one entry of each bus; a further set of a bus then joins its first one. */
static ms_path *path_for(const ms_system *sys, struct table *t, int b, int way, int target, uint32_t eq)
{
	ms_path *first = 0;
	for (int i = 0; i < t->count; i++) {
		ms_path *p = &t->paths[i];
		if (p->bus != b || p->way != way) continue;
		if (p->eq == eq && p->target == target) return p;
		if (!first) first = p;
	}
	if (first && t->count + t->later >= t->room) return first;
	ms_path *n = &t->paths[t->count++];
	n->bus = b; n->eq = eq; n->time = sys->time_buses >> b & 1u; n->target = target; n->way = way;
	memset(n->m, 0, sizeof n->m);
	return n;
}

static int silent(const float (*m)[MS_CHANNELS])
{
	for (int i = 0; i < MS_CHANNELS; i++)
		for (int j = 0; j < MS_CHANNELS; j++) if (m[i][j] != 0.0f) return 0;
	return 1;
}

static int feeds(const ms_system *sys, int b, int d, int way)
{
	const ms_route *rt = route_at(sys, b, d, way);
	return d != b && rt->on && rt->volume != 0.0f;
}

struct walk { struct table in, out; uint32_t fx; uint8_t done[MS_MAX_SUBS + 1], *order; int ordered; };

static void paths_of(const ms_system *sys, int b, struct walk *w)
{
	if (w->done[b]) return;
	w->done[b] = 1;   /* set first: a cycle (refused by ms_route_set) cannot recurse forever */
	const int buses = sys->config.subs + 1, fx = w->fx >> b & 1u;
	const float gain[2] = { 1.0f, sys->bus_wet_in_gain[b] };   /* 0 does not silence what its effects make (measured) */
	const int closed[2] = { silent(sys->bus_vol[MS_PATH_DRY][b]), (!fx && gain[1] == 0.0f) || silent(sys->bus_vol[MS_PATH_WET][b]) };
	if (b)
		for (int d = 0; d < buses; d++)   /* first every bus it feeds */
			if ((!closed[0] && feeds(sys, b, d, MS_PATH_DRY)) || (!closed[1] && feeds(sys, b, d, MS_PATH_WET)))
				paths_of(sys, d, w);
	struct table *t = fx ? &w->out : &w->in;
	const int before = w->in.count;
	w->in.later--;
	for (int way = 0; way < 2; way++) {
		if (fx) t->later--;
		if (closed[way]) continue;
		const float (*v)[MS_CHANNELS] = sys->bus_vol[way][b];
		const int apart = fx ? way : 0;
		const uint32_t own = fx && way == MS_PATH_WET ? 0 : own_eq(sys, b, way);
		const float in_gain = fx ? 1.0f : gain[way];
		if (b == 0) {
			ms_path *r = path_for(sys, t, 0, apart, MS_TARGET_OUTPUT, own);
			for (int i = 0; i < MS_CHANNELS; i++)
				for (int j = 0; j < MS_CHANNELS; j++) r->m[i][j] += in_gain * v[i][j];
			continue;
		}
		for (int d = 0; d < buses; d++) {
			if (!feeds(sys, b, d, way)) continue;
			const float g = in_gain * route_at(sys, b, d, way)->volume;
			for (int p = 0; p < before; p++) {
				const ms_path *next = &w->in.paths[p];
				if (next->bus != d) continue;
				ms_path *r = path_for(sys, t, b, apart, next->target, next->eq | own);
				for (int i = 0; i < MS_CHANNELS; i++)
					for (int k = 0; k < MS_CHANNELS; k++) {
						const float f = g * v[i][k];
						if (f == 0.0f) continue;   /* most volume matrices are nearly empty */
						for (int j = 0; j < MS_CHANNELS; j++) r->m[i][j] += f * next->m[k][j];
					}
			}
		}
	}
	if (fx) {   /* for everything before it, the way ends here */
		ms_path *r = path_for(sys, &w->in, b, 0, MS_TARGET_BUS(b), 0);
		for (int i = 0; i < MS_CHANNELS; i++) r->m[i][i] = 1.0f;
		w->order[w->ordered++] = (uint8_t)b;
	}
}

float ms_env_value(const ms_stream *st, uint32_t time)
{
	const uint32_t n = st->env_points;
	if (n == 0) return 1.0f;
	const uint32_t last = st->env_x[n - 1];
	if (st->env_loop != MS_ENV_NO_LOOP && time >= last && last > st->env_x[st->env_loop]) {
		const uint32_t start = st->env_x[st->env_loop];
		time = start + (time - last) % (last - start);
	}
	if (time <= st->env_x[0]) return st->env_y[0];
	if (time >= last) return st->env_y[n - 1];
	uint32_t i = 0;
	while (i + 1 < n && st->env_x[i + 1] <= time) i++;
	float p = (float)(time - st->env_x[i]) / (float)(st->env_x[i + 1] - st->env_x[i]);
	if (st->env_exp) p *= p;
	return st->env_y[i] + (st->env_y[i + 1] - st->env_y[i]) * p;
}

static int ranked(const ms_stream *st)
{
	return (st->status & MS_ST_ON) && st->prio_level != MS_PRIORITY_OFF;
}

void ms_priority_update(ms_system *sys)
{
	int32_t count[MS_PRIORITY_BANKS];
	memset(count, 0, sizeof count);
	for (int s = 0; s < sys->config.streams; s++) {
		ms_stream *st = &sys->streams[s];
		st->status &= ~MS_ST_PRIO_MUTE;
		if (ranked(st) && st->prio_bank >= 0 && st->prio_bank < MS_PRIORITY_BANKS) count[st->prio_bank]++;
	}
	for (int s = 0; s < sys->config.streams; s++) {
		ms_stream *st = &sys->streams[s];
		if (!ranked(st) || st->prio_bank < 0 || st->prio_bank >= MS_PRIORITY_BANKS) continue;
		const int b = st->prio_bank;
		if (count[b] <= sys->bank_limit[b]) continue;
		int keep = st->prio_level <= sys->bank_threshold[b];
		if (keep) {
			/* its rank among the bank's eligible streams: those more important, or equal and earlier */
			int32_t better = 0;
			for (int o = 0; o < sys->config.streams && better < sys->bank_limit[b]; o++) {
				const ms_stream *x = &sys->streams[o];
				if (o == s || !ranked(x) || x->prio_bank != b || x->prio_level > sys->bank_threshold[b]) continue;
				if (x->prio_level < st->prio_level || (x->prio_level == st->prio_level && o < s)) better++;
			}
			keep = better < sys->bank_limit[b];
		}
		if (!keep) st->status |= MS_ST_PRIO_MUTE;
	}
}

static void walk_buses(const ms_system *sys, struct walk *w)
{
	w->in.count = 0; w->in.room = MS_MAX_PATHS; w->in.later = sys->config.subs + 1;
	memset(w->done, 0, sizeof w->done);
	for (int b = 0; b <= sys->config.subs; b++) paths_of(sys, b, w);
}

int ms_bus_paths(const ms_system *sys, ms_path *paths)
{
	struct walk w;
	w.in.paths = paths; w.fx = 0;
	walk_buses(sys, &w);
	return w.in.count;
}

int ms_bus_paths_fx(const ms_system *sys, ms_path *paths, ms_path *outs, int *out_count, uint8_t *order, int *order_count)
{
	struct walk w;
	w.in.paths = paths; w.fx = sys->fx_buses; w.order = order; w.ordered = 0;
	w.out.paths = outs; w.out.count = 0; w.out.room = MS_MAX_FX_PATHS; w.out.later = 2 * (sys->config.subs + 1);
	walk_buses(sys, &w);
	for (int i = 0, j = w.ordered - 1; i < j; i++, j--) { const uint8_t o = order[i]; order[i] = order[j]; order[j] = o; }
	*out_count = w.out.count;
	*order_count = w.ordered;
	return w.in.count;
}

/* The equaliser bit of one way through a stream, or -1 when nothing can come that way. */
static int64_t stream_way(const ms_stream *st, int way)
{
	if (way == MS_PATH_DRY) return st->bypass_dry ? -1 : st->eq_dry && st->eq_bands ? MS_EQ_OWN : 0;
	if (st->bypass_wet || st->fx_on) return -1;
	for (int j = 0; j < MS_CHANNELS; j++) if (st->wet[0][j] != 0.0f) return st->eq_wet && st->eq_bands ? MS_EQ_OWN : 0;
	return -1;
}

int64_t ms_stream_next_eq(const ms_stream *st, const ms_path *paths, int count, int64_t after)
{
	int64_t best = -1;
	for (int way = 0; way < 2; way++) {
		const float *route = way == MS_PATH_DRY ? st->route_dry : st->route_wet;
		const int64_t own = stream_way(st, way);
		if (own < 0) continue;
		for (int p = 0; p < count; p++) {
			const int64_t eq = MS_SET(paths[p].target, (paths[p].time ? 0 : own) | paths[p].eq);
			if (eq > after && (best < 0 || eq < best) && route[paths[p].bus] != 0.0f) best = eq;
		}
	}
	return best;
}

int ms_stream_effective(const ms_stream *st, const ms_path *paths, int count, int64_t eq,
                        float out[MS_CHANNELS][MS_CHANNELS])
{
	int any = 0;
	memset(out, 0, sizeof(float) * MS_CHANNELS * MS_CHANNELS);
	for (int way = 0; way < 2; way++) {
		const float *route = way == MS_PATH_DRY ? st->route_dry : st->route_wet;
		const int64_t own = stream_way(st, way);
		if (own < 0) continue;
		float s[MS_CHANNELS][MS_CHANNELS];
		int found = 0;
		for (int p = 0; p < count; p++) {
			const float g = route[paths[p].bus];
			if (g == 0.0f || MS_SET(paths[p].target, (paths[p].time ? 0 : own) | paths[p].eq) != eq) continue;
			if (!found) memset(s, 0, sizeof s);
			found = 1;
			for (int i = 0; i < MS_CHANNELS; i++)
				for (int j = 0; j < MS_CHANNELS; j++) s[i][j] += g * paths[p].m[i][j];
		}
		if (!found) continue;
		any = 1;
		if (way == MS_PATH_DRY) {
			for (int i = 0; i < MS_CHANNELS; i++)
				for (int j = 0; j < MS_CHANNELS; j++)
					for (int k = 0; k < MS_CHANNELS; k++) out[i][j] += st->dry[i][k] * s[k][j];
			continue;
		}
		for (int j = 0; j < MS_CHANNELS; j++) {
			float mono = 0.0f;
			for (int k = 0; k < MS_CHANNELS; k++) mono += st->wet[0][k] * s[k][j];
			for (int i = 0; i < MS_CHANNELS; i++) out[i][j] += st->wet_in_gains[i] * mono;
		}
	}
	return any;
}

int ms_route_set(ms_system *sys, int src, int dst, int path, int mode, float dry_volume, float wet_volume)
{
	const int s = bus_index(sys, src), d = bus_index(sys, dst);
	if (s < 0 || d < 0) return MS_ROUTE_ERR_INVAL;
	/* measured: master as a source (it feeds no bus), a bus to itself and any cycle are circular */
	if (s == 0 || s == d) return MS_ROUTE_ERR_CIRCULAR;
	uint32_t seen = 0;
	if (mode == MS_ROUTE_ON && reaches(sys, d, s, &seen)) return MS_ROUTE_ERR_CIRCULAR;
	for (int p = 0; p < 2; p++) {
		if (path != 2 && path != p) continue;
		ms_route *r = route_at(sys, s, d, p);
		const float v = p == MS_PATH_DRY ? dry_volume : wet_volume;
		switch (mode) {
		case MS_ROUTE_ON: r->on = 1; r->volume = v; break;
		case MS_ROUTE_OFF: r->on = 0; r->volume = v; break;          /* measured: volume stored, route off */
		case MS_ROUTE_VOLUME_ONLY: r->volume = v; break;            /* measured: status unchanged */
		case MS_ROUTE_ALL_OFF: r->on = 0; break;                     /* measured: volumes kept */
		default: return MS_ROUTE_ERR_INVAL;
		}
	}
	return 0;
}

int ms_route_get(const ms_system *sys, int src, int dst, int *dry_on, int *wet_on, float *dry_volume, float *wet_volume)
{
	const int s = bus_index(sys, src), d = bus_index(sys, dst);
	if (s < 0 || d < 0) return MS_ROUTE_ERR_INVAL;
	const ms_route *dr = route_at(sys, s, d, MS_PATH_DRY), *wr = route_at(sys, s, d, MS_PATH_WET);
	if (dry_on) *dry_on = dr->on;
	if (wet_on) *wet_on = wr->on;
	if (dry_volume) *dry_volume = dr->volume;
	if (wet_volume) *wet_volume = wr->volume;
	return 0;
}

static ms_stream *stream_at(const ms_system *sys, int s)
{
	if (!sys || sys->magic != MS_MAGIC || s < 0 || s >= sys->config.streams) return 0;
	return &sys->streams[s];
}

int ms_stream_open(ms_system *sys)
{
	for (int i = 0; i < sys->config.streams; i++) {
		ms_stream *st = &sys->streams[i];
		if (st->status == MS_ST_CLOSED) {
			const uint32_t state = st->adpcm_state;
			memset(st, 0, sizeof *st);
			st->adpcm_state = state + 1u;   /* never the number of a batch that runs for its last life */
			st->status = MS_ST_OFF;
			st->prio_level = MS_PRIORITY_OFF;
			st->pitch = MS_OUTPUT_RATE; st->channels = 1;   /* measured */
			for (int n = 0; n < MS_CHANNELS; n++) st->wet_in_gains[n] = 1.0f;
			__atomic_store_n(&sys->events[i].read, __atomic_load_n(&sys->events[i].seq, __ATOMIC_RELAXED), __ATOMIC_RELAXED);   /* what its last life left is dropped (measured) */
			__atomic_store_n(&sys->needed[i], 0, __ATOMIC_RELAXED);
			for (int n = 0; n < MS_DSP_SLOTS; n++) ms_stream_slots(sys, i)[n].handle = MS_DSP_OFF;   /* the parameters stay (measured) */
			return i;
		}
	}
	return -1;
}

int ms_stream_close(ms_system *sys, int s)
{
	ms_stream *st = stream_at(sys, s);
	if (!st || st->status == MS_ST_CLOSED) return -1;
	st->status = MS_ST_CLOSED;   /* measured: no callback on an explicit close */
	ms_old_give(__atomic_exchange_n(&st->old.what, 0, __ATOMIC_ACQ_REL));
	return 0;
}

int ms_stream_status(const ms_system *sys, int s)
{
	const ms_stream *st = stream_at(sys, s);
	return st ? st->status : -1;
}

int ms_stream_play(ms_system *sys, int s)
{
	ms_stream *st = stream_at(sys, s);
	if (!st || st->status == MS_ST_CLOSED) return -1;
	if (st->status & MS_ST_ON) {
		/* measured: the playing buffer starts again, crossing over (ms_stream_keep has the old sound).  Of a
		 * CELL_MS_ADPCM stream the place inside the block and the history stay */
		if (st->buf[0]) st->offset = 0;
		if (st->input_type != MS_IN_ADPCM) { st->frac = 0; memset(st->hist, 0, sizeof st->hist); }
	} else {
		/* nothing is left of what it has played before, however it has stopped */
		st->offset = 0; st->adpcm_at = 0; st->frac = 0; memset(st->hist, 0, sizeof st->hist);
		ms_adpcm_reset(st);
		st->fx_tail = st->fx_told = 0;
		st->fade_in = 1;                          /* measured: the first period fades in */
	}
	/* measured: each Play waits initialOffset samples, also on a playing stream.  A CELL_MS_ADPCM stream then begins
	 * cleanly at its first sample */
	st->late = st->initial_offset != 0;
	if (st->late) { st->adpcm_at = 0; st->frac = 0; }
	/* measured: Play ends a pause, and takes back a Stop that no period has carried out yet */
	st->paused = 0; st->fade_out = 0; st->status &= ~MS_ST_PAUSE;
	/* and the envelope starts again with the sound.  The platform does that only after a new cellMSEnvSetup; without one
	 * the sound all but vanishes there (measured) */
	st->env_time = 0; st->releasing = 0;
	st->stop_pending = 0;
	st->status |= MS_ST_ON | MS_ST_PENDING;   /* measured: 17 until mixed once */
	return 0;
}

void ms_stream_mixed(ms_system *sys, int s)
{
	ms_stream *st = stream_at(sys, s);
	if (st && (st->status & MS_ST_ON)) st->status &= ~MS_ST_PENDING;
}

void ms_stream_counts(const ms_system *sys, int *free_streams, int *used_streams)
{
	int used = 0;
	for (int i = 0; i < sys->config.streams; i++)
		used += sys->streams[i].status != MS_ST_CLOSED;
	if (free_streams) *free_streams = sys->config.streams - used;
	if (used_streams) *used_streams = used;
}

/* The mixer can write an event while another thread reads it (the reader then drops what it got),
 * so each field is read and written whole. */
#define put(field, value) __atomic_store_n(&(field), (value), __ATOMIC_RELAXED)
#define get(field)        __atomic_load_n(&(field), __ATOMIC_RELAXED)

void ms_event_push(ms_system *sys, int stream, int type, const void *buffer, int size)
{
	const ms_stream *st = stream_at(sys, stream);
	if (!st) return;
	ms_event *e = &sys->events[stream];
	const uint32_t seq = get(e->seq);   /* only the mixer writes it */
	const ms_callback_fn fn = st->callback;
	put(e->seq, seq + 1u);
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	put(e->type, type); put(e->buffer, buffer); put(e->size, size);
	put(e->fn, fn); put(e->user, fn ? st->user : (void *)0);
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	put(e->seq, seq + 2u);
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	put(sys->needed[stream], 1);
}

int ms_events_deliver(ms_system *sys)
{
	int n = 0;
	for (int s = 0; s < sys->config.streams; s++) {
		if (!get(sys->needed[s])) continue;
		ms_event *e = &sys->events[s];
		put(sys->needed[s], 0);
		__atomic_thread_fence(__ATOMIC_SEQ_CST);
		const uint32_t seq = get(e->seq);
		if ((seq & 1u) || seq == get(e->read)) continue;   /* being written: the mixer marks it again when it is done */
		__atomic_thread_fence(__ATOMIC_SEQ_CST);
		const int type = get(e->type), size = get(e->size);
		const void *const buffer = get(e->buffer);
		const ms_callback_fn own = get(e->fn);
		void *const own_user = get(e->user);
		__atomic_thread_fence(__ATOMIC_SEQ_CST);
		if (get(e->seq) != seq) continue;
		put(e->read, seq);
		ms_callback_fn fn = own ? own : sys->global_callback;
		void *user = own ? own_user : sys->global_user;
		if (fn) fn(s, user, type, (void *)buffer, size);
		n++;
	}
	return n;
}

void ms_stream_finish(ms_system *sys, int s)
{
	ms_stream *st = &sys->streams[s];
	const int closes = st->flags & MS_STREAM_AUTOCLOSE;
	ms_event_push(sys, s, closes ? MS_CB_CLOSESTREAM : MS_CB_FINISHSTREAM, st->buf[1], (int)st->size[1]);
	st->status = closes ? MS_ST_CLOSED : MS_ST_OFF;
}

/* The playing buffer is used up.  Returns 1 when the queued one plays now, 0 at the end of the data. */
static int buffer_ended(ms_system *sys, int s)
{
	ms_stream *st = &sys->streams[s];
	if (!ms_stream_queued(st)) {   /* measured: the end, with one event of size 0 and no MOREDATA */
		st->buf[1] = 0; st->size[1] = 0;
		st->offset = 0;   /* Play starts the same buffer again (measured) */
		if (st->fx_on && (st->flags & MS_STREAM_AUTOCLOSE)) {   /* its effects decide when it closes (measured) */
			st->buf[0] = 0; st->size[0] = 0;
			st->fx_tail = 2;   /* this period's block has got state 1 */
			return 0;
		}
		ms_stream_finish(sys, s);
		return 0;
	}
	/* measured: MOREDATA carries the finished buffer and its size.  The two buffers take
	 * turns: the finished one is queued again, unless the application sets another */
	const uint8_t *const finished = st->buf[0];
	const uint32_t size = st->size[0];
	ms_event_push(sys, s, MS_CB_MOREDATA, finished, (int)size);
	st->buf[0] = st->buf[1]; st->size[0] = st->size[1];
	st->buf[1] = finished; st->size[1] = size;
	st->offset = 0;
	return 1;
}

void ms_adpcm_reset(ms_stream *st)
{
	st->adpcm_state++;
	memset(st->adpcm_hist, 0, sizeof st->adpcm_hist);
}

uint32_t ms_adpcm_consume(ms_system *sys, int s, uint32_t frames, int turns)
{
	ms_stream *st = stream_at(sys, s);
	uint32_t groups = 0;
	if (!st || !(st->status & MS_ST_ON) || !st->buf[0]) return 0;
	st->adpcm_at += frames;
	for (int empty = 0;;) {
		const uint32_t n = ms_adpcm_group(st->size[0], st->offset);
		if (n) {
			if (st->adpcm_at < n) break;
			st->adpcm_at -= n;
			const uint32_t left = st->size[0] - st->offset, unit = (uint32_t)st->channels * MS_ADPCM_BLOCK;
			st->offset += left < unit ? left : unit;
			groups++; empty = 0;
			continue;
		}
		if (!turns) { st->adpcm_at = 0; break; }
		if (++empty > 2) st->size[1] = 0;   /* two buffers without a sample: they would take turns for ever */
		if (!buffer_ended(sys, s)) { st->adpcm_at = 0; break; }
	}
	return groups;
}

uint32_t ms_stream_consume(ms_system *sys, int s, uint32_t bytes)
{
	ms_stream *st = stream_at(sys, s);
	if (!st || !(st->status & MS_ST_ON) || !st->buf[0]) return 0;
	uint32_t done = 0;
	while (done < bytes && st->buf[0]) {
		const uint32_t left = st->size[0] - st->offset;
		const uint32_t take = bytes - done < left ? bytes - done : left;
		st->offset += take;
		done += take;
		if (st->offset == st->size[0] && !buffer_ended(sys, s)) break;
	}
	return done;
}

void ms_stream_route_reset(ms_stream *st, int32_t subbus_group, int32_t subs)
{
	memset(st->route_dry, 0, sizeof st->route_dry);
	memset(st->route_wet, 0, sizeof st->route_wet);
	if (!(subbus_group & MS_BUS_FLAG)) return;
	const int32_t bus = subbus_group & ~MS_BUS_FLAG;
	if (bus < 0 || bus > subs) return;
	st->route_dry[bus] = 1.0f;
	st->route_wet[bus] = 1.0f;
}
