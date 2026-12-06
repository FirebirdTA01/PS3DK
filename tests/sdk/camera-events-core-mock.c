/* Host driver for samples/vision/hello-ppu-camera-events/source/events_core.c:
 * a mock camera, event queue and clock behind CeOps, one scripted stream or
 * fault per case, and the verdict ce_run must give.  The clock is fake: each
 * waiting receive advances it by one frame period.  Run by
 * camera-events-core-test.sh. */
#include "events_core.h"
#include <stdio.h>
#include <string.h>

enum { FRAMES = 10, BYTES = 100 };
enum Stream { GOOD, UNRELATED, MALFORMED, EMPTY, MIXED, DETACH0, BACKWARDS };

typedef struct Mock {
	uint64_t clock;
	int attached, attach_event_at, receives, pumps, opens, starts, mode, next_buf;
	enum Stream stream;
	int readex_fail, complete_fail, pump_quit_at, pump_error_at, stop_fail, close_fail, release_fail, drain_fail, drain_left;
	int handed[64], nhanded, released, mixed_sent;
} Mock;
static Mock m;

static uint64_t now(void *p) { (void)p; return m.clock; }
static int attached(void *p) { (void)p; return m.attached; }
static int open_(void *p, int mode) { (void)p; m.opens++; m.mode = mode; m.next_buf = 0; return 0; }
static int start(void *p) { (void)p; m.starts++; return 0; }
static int stop(void *p) { (void)p; return m.stop_fail ? -11 : 0; }
static int close_(void *p) { (void)p; return m.close_fail ? -12 : 0; }
static int release(void *p) { (void)p; m.released++; return m.release_fail ? -13 : 0; }
static int pump(void *p)
{
	(void)p;
	++m.pumps;
	if (m.pump_error_at && m.pumps == m.pump_error_at) return -7;
	if (m.pump_quit_at && m.pumps >= m.pump_quit_at) return 1;
	return 0;
}

static CeEvent frame(uint32_t dev, uint32_t buf, uint32_t bytes)
{
	CeEvent e = { CE_FRAME_UPDATE, ((uint64_t)bytes << 32) | ((uint64_t)buf << 16) | dev, m.clock };
	if (m.mode == CE_FUNCCALL) e.data2 = dev;
	return e;
}

static int receive(void *p, CeEvent *ev, int max, uint64_t timeout_us)
{
	(void)p; (void)max;
	if (!timeout_us) {                                 /* drain after a phase */
		if (m.drain_fail) return -14;
		if (m.drain_left) { if (m.drain_left > 0) --m.drain_left; ev[0] = frame(0, 0, BYTES); return 1; }
		return 0;
	}
	++m.receives;
	m.clock += 33333;
	if (!m.starts) {                                   /* attach wait */
		if (m.attach_event_at && m.receives == m.attach_event_at) {
			m.attached = 1;
			ev[0] = (CeEvent){ CE_ATTACH, 0, 0 };
			return 1;
		}
		return 0;
	}
	switch (m.stream) {
	case UNRELATED: ev[0] = (CeEvent){ 3 /* open */, 0, 0 }; return 1;
	case MALFORMED: ev[0] = frame(0, (uint32_t)(m.next_buf++ & 1), BYTES - 1); return 1;
	case DETACH0: ev[0] = (CeEvent){ CE_DETACH, 0, 0 }; return 1;
	case BACKWARDS:                                    /* direct-mode timestamps run backwards */
		ev[0] = frame(0, (uint32_t)(m.next_buf++ & 1), BYTES);
		if (m.mode == CE_DIRECT) ev[0].data3 = UINT64_C(1000000000) - m.clock;
		return 1;
	case MIXED:
		if (!m.mixed_sent && m.mode == CE_DIRECT) {      /* one batch: foreign frame and detach around ours */
			m.mixed_sent = 1;
			ev[0] = frame(1, 0, BYTES);
			ev[1] = frame(0, 1, BYTES);
			ev[2] = (CeEvent){ CE_DETACH, 1, 0 };
			ev[3] = frame(1, 1, BYTES - 7);
			m.next_buf = 0;
			return 4;
		}
		/* fall through */
	default:
		ev[0] = frame(0, (uint32_t)(m.next_buf++ & 1), BYTES);
		return 1;
	}
}

static int read_funccall(void *p, uint32_t *bytes, uint64_t *ts)
{
	(void)p;
	if (m.readex_fail) return -9;
	*bytes = m.stream == EMPTY ? 0 : BYTES;
	*ts = m.clock;
	return 0;
}

static int read_complete(void *p, uint32_t buf)
{
	(void)p;
	if (m.nhanded < 64) m.handed[m.nhanded++] = (int)buf;
	return m.complete_fail ? -15 : 0;
}
static int convert(void *p, int mode, uint32_t buf, uint32_t bytes) { (void)p; (void)mode; (void)buf; (void)bytes; return 0; }
static int present(void *p) { (void)p; return 0; }

static const CeOps ops = { NULL, attached, open_, start, stop, close_, release, receive,
                           read_funccall, read_complete, convert, present, pump, now };
static const CeConfig config = { FRAMES, BYTES, 100000, 3000000, 3000000, 8 };
static int failures;

static void reset(void) { memset(&m, 0, sizeof m); m.attached = 1; }

static enum CeVerdict go(const char *name, enum CeVerdict want, CeRun *r)
{
	const enum CeVerdict v = ce_run(&ops, &config, r);
	static const char *names[] = { "OK", "FAIL", "QUIT", "NO_CAMERA" };
	const int ok = v == want;
	printf("%s %s: verdict %s (want %s), phases run %d, opens %d, receives %d\n", ok ? "PASS" : "FAIL", name, names[v],
	       names[want], r->phases_run, m.opens, m.receives);
	failures += !ok;
	return v;
}

static void check(const char *name, int cond)
{
	printf("%s   %s\n", cond ? "PASS" : "FAIL", name);
	failures += !cond;
}

int main(void)
{
	CeRun r;
	reset(); go("clean run", CE_OK, &r);
	check("direct: every frame handed back, both buffers", m.nhanded == FRAMES && r.phase[1].buf_use[0] && r.phase[1].buf_use[1]);
	check("both containers released", m.released == 2);

	/* F1: the deadline counts only frames shown. */
	reset(); m.stream = UNRELATED; go("unrelated events only", CE_FAIL, &r);
	check("deadline failure, bounded (under 100 receives)", r.phase[0].failed && m.receives < 100 && r.phases_run == 1);
	reset(); m.stream = MALFORMED; go("malformed frame events only (funccall then direct)", CE_FAIL, &r);
	reset(); m.stream = EMPTY; go("repeated empty function-call reads", CE_FAIL, &r);
	check("deadline failure in the function-call phase", r.phase[0].failed && r.phase[0].empty > 50 && r.phase[0].shown == 0);
	reset(); m.drain_left = -1; go("drain never empties", CE_FAIL, &r);
	check("bounded drain, teardown failure recorded", r.phase[0].cleanup_rc != 0 && r.phases_run == 1);

	/* F2: another device's events are never acted on. */
	reset(); m.stream = MIXED; go("mixed-device batch (foreign frame, foreign detach)", CE_OK, &r);
	check("hand-backs in the mixed batch are exactly device 0's buffer 1", m.nhanded >= 1 && m.handed[0] == 1);
	check("hand-back count equals device-0 direct frames", m.nhanded == (int)r.phase[1].frames);
	check("foreign events counted, not failed", r.phase[1].foreign == 3 && !r.phase[1].failed);
	reset(); m.stream = DETACH0; go("device-0 detach", CE_FAIL, &r);

	/* F3: failure is kept apart from cancellation. */
	reset(); m.readex_fail = 1; m.pump_quit_at = 3; go("first-phase error, then quit", CE_FAIL, &r);
	check("direct phase not started after the failure", m.opens == 1);
	reset(); m.attached = 0; m.pump_error_at = 2; go("callback error during attach wait", CE_FAIL, &r);
	reset(); m.pump_quit_at = 4; m.close_fail = 1; go("quit with a close failure", CE_FAIL, &r);
	check("container kept after the failed close", m.released == 0);
	reset(); m.pump_quit_at = 4; m.stop_fail = 1; go("quit with a stop failure", CE_FAIL, &r);
	reset(); m.release_fail = 1; go("container release failure", CE_FAIL, &r);
	check("phase 2 not started", m.opens == 1);
	reset(); m.drain_fail = 1; go("drain failure", CE_FAIL, &r);
	/* Adverse counters outrank a later quit (funccall passes in pumps 1-10). */
	reset(); m.stream = MALFORMED; m.pump_quit_at = 12; go("malformed frame, then quit", CE_FAIL, &r);
	check("the malformed frame was seen in the direct phase", r.phase[1].bad == 1 && r.phase[1].quit);
	reset(); m.stream = BACKWARDS; m.pump_quit_at = 14; go("backwards timestamp, then quit", CE_FAIL, &r);
	check("backwards timestamps were seen", r.phase[1].ts_backwards > 0 && r.phase[1].quit);
	reset(); m.complete_fail = 1; m.mode = CE_DIRECT; m.pump_quit_at = 13; go("failed hand-back, then quit", CE_FAIL, &r);
	check("failed hand-backs were seen", r.phase[1].complete_fail > 0 && r.phase[1].quit);
	reset(); m.pump_quit_at = 4; go("clean quit", CE_QUIT, &r);
	reset(); m.pump_quit_at = 15; go("clean quit in the direct phase", CE_QUIT, &r);
	check("function-call phase passed before it", ce_phase_ok(&r.phase[0], &config) && r.phases_run == 2);

	reset(); m.attached = 0; go("no camera, no attach event", CE_NO_CAMERA, &r);
	reset(); m.attached = 0; m.attach_event_at = 5; go("attach event arrives", CE_OK, &r);

	printf("camera-events-core: %s\n", failures ? "FAIL" : "PASS");
	return failures ? 1 : 0;
}
