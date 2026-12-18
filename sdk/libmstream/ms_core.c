/* libmstream internal core (see ms_core.h). */
#include <string.h>
#include "ms_core.h"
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

int ms_system_init(ms_system *sys, void *memory, const ms_config *c)
{
	const int32_t need = ms_needed_size(c, 0);
	if (need < 0 || !memory) return -1;
	/* our layout: the stream table, then the callback queue (4 events per stream) */
	size_t at = align_up((size_t)(uintptr_t)memory, 16) - (size_t)(uintptr_t)memory;
	const size_t streams_at = at;
	at += sizeof(ms_stream) * (size_t)c->streams;
	at = align_up(at, 16);
	const size_t events_at = at;
	const uint32_t cap = 4u * (uint32_t)c->streams;
	at += sizeof(ms_event) * cap;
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
	if (at > (size_t)need) return -1;

	ms_render_reset();
	memset(sys, 0, sizeof *sys);
	sys->magic = MS_MAGIC;
	sys->config = *c;
	sys->memory = memory;
	sys->streams = (ms_stream *)((uint8_t *)memory + streams_at);
	sys->events = (ms_event *)((uint8_t *)memory + events_at);
	sys->event_cap = cap;
	memset(sys->streams, 0, sizeof(ms_stream) * (size_t)c->streams);
	for (int i = 0; i < c->streams; i++)
		sys->streams[i].status = MS_ST_CLOSED;
	sys->needed = (uint8_t *)memory + needed_at;
	sys->slots = (ms_slot *)(void *)((uint8_t *)memory + slots_at);
	memset(sys->slots, 0, sizeof(ms_slot) * slots);
	for (size_t i = 0; i < slots; i++) sys->slots[i].handle = MS_DSP_OFF;
	ms_dsp_init(&sys->dsp, (uint8_t *)memory + pages_at, c->dsp_pages);
	sys->masks = (char (*)[2][MS_CHANNELS])((uint8_t *)memory + masks_at);
	for (size_t i = 0; i < buses * MS_DSP_SLOTS; i++)
		for (int n = 0; n < MS_CHANNELS; n++) sys->masks[i][0][n] = sys->masks[i][1][n] = (char)(1 << n);   /* measured */
	for (int b = 0; b < MS_PRIORITY_BANKS; b++) {
		sys->bank_threshold[b] = 10000000.0f;   /* CELL_MS_PRIORITY_MAX_THRESHOLD */
		sys->bank_limit[b] = MS_MAX_STREAMS;    /* CELL_MS_PRIORITY_UNLIMITED */
	}
	memset(sys->needed, 0, (size_t)c->streams);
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

int ms_bus_eq_on(const ms_system *sys, int b)
{
	return sys->bus_eq_dry[b] && sys->bus_eq_bands[b];
}

/* The entry of bus b for the set `eq`, made when there is none.  A full table still has
 * room for one entry of each bus; a further set of a bus then joins its first one. */
static ms_path *path_for(ms_path *paths, int *count, int later_buses, int b, uint32_t eq)
{
	ms_path *first = 0;
	for (int i = 0; i < *count; i++) {
		if (paths[i].bus != b) continue;
		if (paths[i].eq == eq) return &paths[i];
		if (!first) first = &paths[i];
	}
	if (first && *count + later_buses >= MS_MAX_PATHS) return first;
	ms_path *n = &paths[(*count)++];
	n->bus = b; n->eq = eq;
	memset(n->m, 0, sizeof n->m);
	return n;
}

static void paths_of(const ms_system *sys, int b, ms_path *paths, int *count, uint8_t *done, int *later)
{
	if (done[b]) return;
	done[b] = 1;   /* set first: a cycle (refused by ms_route_set) cannot recurse forever */
	const float (*v)[MS_CHANNELS] = sys->bus_vol[MS_PATH_DRY][b];
	const uint32_t own = ms_bus_eq_on(sys, b) ? 1u << b : 0;
	if (b == 0) {
		(*later)--;
		memcpy(path_for(paths, count, *later, 0, own)->m, v, sizeof paths[0].m);
		return;
	}
	const int buses = sys->config.subs + 1;
	for (int d = 0; d < buses; d++) {   /* first every bus it feeds */
		const ms_route *rt = route_at(sys, b, d, MS_PATH_DRY);
		if (d != b && rt->on && rt->volume != 0.0f) paths_of(sys, d, paths, count, done, later);
	}
	(*later)--;
	const int before = *count;
	for (int d = 0; d < buses; d++) {
		const ms_route *rt = route_at(sys, b, d, MS_PATH_DRY);
		if (d == b || !rt->on || rt->volume == 0.0f) continue;
		for (int p = 0; p < before; p++) {
			if (paths[p].bus != d) continue;
			ms_path *r = path_for(paths, count, *later, b, paths[p].eq | own);
			for (int i = 0; i < MS_CHANNELS; i++)
				for (int j = 0; j < MS_CHANNELS; j++)
					r->m[i][j] += rt->volume * paths[p].m[i][j];
		}
	}
	for (int p = before; p < *count; p++) {
		float r[MS_CHANNELS][MS_CHANNELS];
		memcpy(r, paths[p].m, sizeof r);
		for (int i = 0; i < MS_CHANNELS; i++)
			for (int j = 0; j < MS_CHANNELS; j++) {
				float acc = 0.0f;
				for (int k = 0; k < MS_CHANNELS; k++) acc += v[i][k] * r[k][j];
				paths[p].m[i][j] = acc;
			}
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

int ms_bus_paths(const ms_system *sys, ms_path *paths)
{
	uint8_t done[MS_MAX_SUBS + 1];
	int count = 0, later = sys->config.subs + 1;
	memset(done, 0, sizeof done);
	for (int b = 0; b <= sys->config.subs; b++) paths_of(sys, b, paths, &count, done, &later);
	return count;
}

int64_t ms_stream_next_eq(const ms_stream *st, const ms_path *paths, int count, int64_t after)
{
	int64_t best = -1;
	for (int p = 0; p < count; p++)
		if ((int64_t)paths[p].eq > after && (best < 0 || (int64_t)paths[p].eq < best) && st->route_dry[paths[p].bus] != 0.0f)
			best = paths[p].eq;
	return best;
}

void ms_stream_effective_dry(const ms_stream *st, const ms_path *paths, int count, uint32_t eq,
                             float out[MS_CHANNELS][MS_CHANNELS])
{
	float s[MS_CHANNELS][MS_CHANNELS];
	memset(s, 0, sizeof s);
	for (int p = 0; p < count; p++) {
		const float g = st->route_dry[paths[p].bus];
		if (g == 0.0f || paths[p].eq != eq) continue;
		for (int i = 0; i < MS_CHANNELS; i++)
			for (int j = 0; j < MS_CHANNELS; j++) s[i][j] += g * paths[p].m[i][j];
	}
	for (int i = 0; i < MS_CHANNELS; i++)
		for (int j = 0; j < MS_CHANNELS; j++) {
			float acc = 0.0f;
			for (int k = 0; k < MS_CHANNELS; k++) acc += st->dry[i][k] * s[k][j];
			out[i][j] = acc;
		}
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
			memset(st, 0, sizeof *st);
			st->status = MS_ST_OFF;
			st->prio_level = MS_PRIORITY_OFF;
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
	st->status |= MS_ST_ON | MS_ST_PENDING;   /* measured: 17 until mixed once */
	st->fade_in = 1;                          /* measured: the first period fades in */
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

int ms_event_push(ms_system *sys, int stream, int type, const void *buffer, int size)
{
	if (sys->event_tail - sys->event_head >= sys->event_cap) return -1;   /* full: the caller reports it */
	ms_event *e = &sys->events[sys->event_tail % sys->event_cap];
	e->stream = stream; e->type = type; e->buffer = buffer; e->size = size;
	ms_stream *st = stream_at(sys, stream);
	e->fn = st && st->callback ? st->callback : 0;
	e->user = st && st->callback ? st->user : 0;
	sys->event_tail++;
	if (stream >= 0 && stream < sys->config.streams) sys->needed[stream] = 1;
	return 0;
}

int ms_events_deliver(ms_system *sys)
{
	int n = 0;
	memset(sys->needed, 0, (size_t)sys->config.streams);   /* everything queued is delivered below */
	while (sys->event_head != sys->event_tail) {
		const ms_event e = sys->events[sys->event_head % sys->event_cap];
		sys->event_head++;
		/* the handler of the stream that raised it, even if the slot was reused since */
		ms_callback_fn fn = e.fn ? e.fn : sys->global_callback;
		void *user = e.fn ? e.user : sys->global_user;
		if (fn) fn(e.stream, user, e.type, (void *)e.buffer, e.size);
		n++;
	}
	return n;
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
		if (st->offset == st->size[0]) {
			if (!st->buf[1] && (st->flags & MS_STREAM_AUTOCLOSE)) {
				/* measured: an AUTOCLOSE stream that runs out raises one CLOSESTREAM
				 * (size 0, no MOREDATA) and closes, freeing its number */
				ms_event_push(sys, s, MS_CB_CLOSESTREAM, 0, 0);
				st->buf[0] = 0; st->size[0] = 0; st->offset = 0;
				st->status = MS_ST_CLOSED;
				break;
			}
			/* measured: MOREDATA carries the finished buffer and its size */
			ms_event_push(sys, s, MS_CB_MOREDATA, st->buf[0], (int)st->size[0]);
			st->buf[0] = st->buf[1]; st->size[0] = st->size[1];
			st->buf[1] = 0; st->size[1] = 0;
			st->offset = 0;
		}
	}
	return done;
}

void ms_stream_route_reset(ms_stream *st, int32_t subbus_group, int32_t subs)
{
	memset(st->route_dry, 0, sizeof st->route_dry);
	memset(st->route_wet, 0, sizeof st->route_wet);
	st->route_mask = 0;
	if (!(subbus_group & MS_BUS_FLAG)) return;
	const int32_t bus = subbus_group & ~MS_BUS_FLAG;
	if (bus < 0 || bus > subs) return;
	st->route_dry[bus] = 1.0f;
	st->route_wet[bus] = 1.0f;
	st->route_mask = 1u << bus;
}
