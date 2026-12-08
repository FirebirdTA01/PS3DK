/* libmstream internal core (see ms_core.h). */
#include <string.h>
#include "ms_core.h"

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
	if (at > (size_t)need) return -1;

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
	sys->event_tail++;
	return 0;
}

int ms_events_deliver(ms_system *sys)
{
	int n = 0;
	while (sys->event_head != sys->event_tail) {
		const ms_event e = sys->events[sys->event_head % sys->event_cap];
		sys->event_head++;
		ms_stream *st = stream_at(sys, e.stream);
		ms_callback_fn fn = st && st->callback ? st->callback : sys->global_callback;
		void *user = st && st->callback ? st->user : sys->global_user;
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
