/* hello-ppu-camera-events: the event-driven capture loop, teardown and
 * verdict, independent of the camera API (events_core.h). */
#include "events_core.h"
#include <stdio.h>
#include <string.h>

static void fail(CePhase *ph, int rc, const char *why)
{
	if (ph->failed) return;
	ph->failed = 1;
	ph->rc = rc ? rc : -1;
	ph->why = why;
}

static void cleanup_fail(CePhase *ph, int rc, const char *why)
{
	if (ph->cleanup_rc) return;
	ph->cleanup_rc = rc ? rc : -1;
	ph->cleanup_why = why;
}

static uint32_t device_of(const CeEvent *e) { return (uint32_t)e->data2 & 0xFFFF; }

static void note_ts(CePhase *ph, uint64_t ts)
{
	if (ph->last_ts && ts < ph->last_ts) ++ph->ts_backwards;
	if (!ph->first_ts) ph->first_ts = ts;
	ph->last_ts = ts;
}

/* One batch of events; returns 0 to continue, nonzero when the phase ended. */
static int batch(const CeOps *o, const CeConfig *c, CePhase *ph, const CeEvent *ev, int n, uint64_t *progress_us)
{
	int newest = -1;
	for (int i = 0; i < n; i++) {
		++ph->events;
		if (device_of(&ev[i]) != 0) { ++ph->foreign; continue; }   /* another camera's: never ours to act on */
		if (ev[i].data1 == CE_FRAME_UPDATE) newest = i;
		else if (ev[i].data1 == CE_DETACH) { fail(ph, -1, "camera detached"); return 1; }
		else ++ph->other;
	}
	for (int i = 0; i < n; i++) {
		if (ev[i].data1 != CE_FRAME_UPDATE || device_of(&ev[i]) != 0) continue;
		++ph->frames;
		int rc;
		if (ph->mode == CE_FUNCCALL) {
			if (i != newest) { ++ph->skipped; continue; }
			uint32_t bytes = 0;
			uint64_t ts = 0;
			if ((rc = o->read_funccall(o->ctx, &bytes, &ts))) { fail(ph, rc, "cellCameraReadEx"); return 1; }
			if (!bytes) { ++ph->empty; continue; }
			if (bytes != c->frame_bytes) { ++ph->bad; continue; }
			note_ts(ph, ts);
			if ((rc = o->convert(o->ctx, CE_FUNCCALL, 0, bytes))) { fail(ph, rc, "convert"); return 1; }
		} else {
			const uint32_t bytes = (uint32_t)(ev[i].data2 >> 32), buf = (uint32_t)(ev[i].data2 >> 16) & 0xFFFF;
			if (buf > 1) { ++ph->bad; continue; }                       /* names no buffer of ours */
			if (bytes != c->frame_bytes) {
				++ph->bad;
				if (o->read_complete(o->ctx, buf)) ++ph->complete_fail; /* ours: still handed back */
				continue;
			}
			++ph->buf_use[buf];
			note_ts(ph, ev[i].data3);
			rc = 0;
			if (i == newest) rc = o->convert(o->ctx, CE_DIRECT, buf, bytes);
			else ++ph->skipped;
			if (o->read_complete(o->ctx, buf)) ++ph->complete_fail;    /* back as soon as it is read */
			if (rc) { fail(ph, rc, "convert"); return 1; }
			if (i != newest) continue;
		}
		if ((rc = o->present(o->ctx))) { fail(ph, rc, "present"); return 1; }
		++ph->shown;
		*progress_us = o->now(o->ctx);
		if (ph->shown >= c->frames) return 1;
	}
	return 0;
}

static void run_phase(const CeOps *o, const CeConfig *c, CePhase *ph)
{
	CeEvent ev[CE_MAX_EVENTS];
	int opened = 0, owned = 0, started = 0, rc;
	ph->start_us = o->now(o->ctx);
	if ((rc = o->open(o->ctx, ph->mode))) { fail(ph, rc, "open"); goto teardown; }
	opened = owned = 1;
	if ((rc = o->start(o->ctx))) { fail(ph, rc, "start"); goto teardown; }
	started = 1;
	uint64_t progress_us = o->now(o->ctx);
	while (ph->shown < c->frames) {
		const int p = o->pump(o->ctx);
		if (p < 0) { fail(ph, p, "system callback"); break; }
		if (p == 1) { ph->quit = 1; break; }
		/* Checked every round: only a frame shown counts as progress. */
		if (o->now(o->ctx) - progress_us > c->progress_us) { fail(ph, -1, "no frame shown within the deadline"); break; }
		const int n = o->receive(o->ctx, ev, CE_MAX_EVENTS, c->receive_us);
		if (n < 0) { fail(ph, n, "event queue receive"); break; }
		if (batch(o, c, ph, ev, n, &progress_us)) break;
	}
teardown:
	ph->end_us = o->now(o->ctx);
	if (started && (rc = o->stop(o->ctx))) cleanup_fail(ph, rc, "stop");
	if (opened) {
		if ((rc = o->close(o->ctx))) cleanup_fail(ph, rc, "close");
		else opened = 0;
	}
	/* Events left from this phase must not reach the next; bounded. */
	int empty = 0;
	for (int r = 0; r < c->drain_rounds && !empty; r++) {
		const int n = o->receive(o->ctx, ev, CE_MAX_EVENTS, 0);
		if (n < 0) { cleanup_fail(ph, n, "drain"); break; }
		empty = n == 0;
	}
	if (!empty && !ph->cleanup_rc) cleanup_fail(ph, -1, "drain did not empty the queue");
	/* The open's container: released once the camera is closed; after a
	 * failed close it stays owned by the camera (already a teardown failure). */
	if (owned && !opened && (rc = o->release(o->ctx))) cleanup_fail(ph, rc, "release container");
}

int ce_phase_ok(const CePhase *ph, const CeConfig *c)
{
	int ok = !ph->failed && !ph->quit && !ph->cleanup_rc && ph->shown == c->frames && ph->bad == 0 &&
	         ph->ts_backwards == 0 && ph->complete_fail == 0;
	if (ph->mode == CE_DIRECT) ok = ok && ph->buf_use[0] && ph->buf_use[1];   /* both buffers in turn */
	return ok;
}

static void print_phase(const CePhase *ph)
{
	const uint64_t us = ph->end_us - ph->start_us;
	const uint64_t fps_milli = us ? (uint64_t)ph->frames * UINT64_C(1000000000) / us : 0;
	printf("CAMERA_EVENTS_PHASE %s rc=0x%08x%s%s cleanup=0x%08x%s%s quit=%d events=%u frame_updates=%u shown=%u "
	       "skipped=%u empty=%u bad=%u foreign=%u other=%u buffers=%u/%u ts_backwards=%u complete_fail=%u "
	       "elapsed_us=%llu update_fps_milli=%llu ts_span=%llu\n",
	       ph->name, (unsigned)ph->rc, ph->why ? " " : "", ph->why ? ph->why : "", (unsigned)ph->cleanup_rc,
	       ph->cleanup_why ? " " : "", ph->cleanup_why ? ph->cleanup_why : "", ph->quit, ph->events, ph->frames,
	       ph->shown, ph->skipped, ph->empty, ph->bad, ph->foreign, ph->other, ph->buf_use[0], ph->buf_use[1],
	       ph->ts_backwards, ph->complete_fail, (unsigned long long)us, (unsigned long long)fps_milli,
	       (unsigned long long)(ph->last_ts - ph->first_ts));
}

enum CeVerdict ce_run(const CeOps *o, const CeConfig *c, CeRun *r)
{
	memset(r, 0, sizeof *r);
	r->phase[0].name = "funccall"; r->phase[0].mode = CE_FUNCCALL;
	r->phase[1].name = "direct";   r->phase[1].mode = CE_DIRECT;

	if (o->attached(o->ctx) != 1) {               /* give an attach event a moment */
		CeEvent ev[CE_MAX_EVENTS];
		const uint64_t t0 = o->now(o->ctx);
		int attached = 0;
		while (!attached && o->now(o->ctx) - t0 < c->attach_us) {
			const int p = o->pump(o->ctx);
			if (p < 0) { r->failed = 1; r->rc = p; r->why = "system callback during attach wait"; return CE_FAIL; }
			if (p == 1) return CE_QUIT;
			const int n = o->receive(o->ctx, ev, CE_MAX_EVENTS, c->receive_us);
			if (n < 0) { r->failed = 1; r->rc = n; r->why = "event queue receive during attach wait"; return CE_FAIL; }
			for (int i = 0; i < n; i++)
				if (ev[i].data1 == CE_ATTACH && device_of(&ev[i]) == 0) attached = 1;
		}
		if (!attached) return CE_NO_CAMERA;
	}
	for (int i = 0; i < 2; i++) {
		CePhase *ph = &r->phase[i];
		run_phase(o, c, ph);
		r->phases_run = i + 1;
		print_phase(ph);
		if (ph->failed || ph->cleanup_rc) return CE_FAIL;   /* never start the next phase after a failure */
		/* Adverse observations outrank a later exit request; only a short
		 * frame count is excused by a clean quit. */
		if (ph->bad || ph->ts_backwards || ph->complete_fail) return CE_FAIL;
		if (ph->quit) return CE_QUIT;
		if (!ce_phase_ok(ph, c)) return CE_FAIL;
	}
	return CE_OK;
}
