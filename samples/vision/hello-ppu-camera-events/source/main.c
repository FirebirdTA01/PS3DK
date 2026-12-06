/* hello-ppu-camera-events - PlayStation Eye capture driven by libcamera's
 * event queue instead of polling, in both read modes.
 *
 * An event queue is registered with cellCameraSetNotifyEventQueue2 for frame
 * updates (attach and detach are always reported).  The run then has two
 * phases on device 0, VGA YUV422 at 30 fps:
 *
 *   1. Function-call mode (CELL_CAMERA_READ_FUNCCALL): each
 *      CELL_CAMERA_FRAME_UPDATE event (data2 = device number) is answered with
 *      cellCameraReadEx into the library's buffer.
 *   2. Direct mode (CELL_CAMERA_READ_DIRECT): the event names the frame -
 *      data2 bits 63..32 the byte size, 31..16 the buffer number (0 or 1 of
 *      info.pbuf[]), 15..0 the device; data3 its timestamp - and the
 *      application reads that buffer itself and hands it back with
 *      cellCameraReadComplete.  cellCameraRead/ReadEx are not used.
 *
 * In each phase every pending event is taken at once; only the newest frame
 * is converted and shown, and in direct mode every notified buffer, shown or
 * not, is handed back.  With no camera attached the sample waits briefly for
 * an attach event, then reports CAMERA_EVENTS_NO_CAMERA after checking that
 * the queue registers and unregisters cleanly.
 *
 * Prints CAMERA_EVENTS_OK, CAMERA_EVENTS_NO_CAMERA, or CAMERA_EVENTS_FAIL with
 * the reason.  Conversion and display are hello-ppu-camera's (eye_yuv.c,
 * eye_display.c). */
#include <inttypes.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/event.h>
#include <sys/memory.h>
#include <sys/process.h>
#include <sys/sys_time.h>
#include <cell/camera.h>
#include <cell/sysmodule.h>
#include <cell/sysutil.h>
#include "eye_display.h"
#include "eye_yuv.h"

SYS_PROCESS_PARAM(1001, 0x100000);

enum { WIDTH = 640, HEIGHT = 480, FRAME_BYTES = WIDTH * HEIGHT * 2, RGBA_BYTES = WIDTH * HEIGHT * 4 };
enum { PHASE_FRAMES = 150, QUEUE_DEPTH = 32 };
#define LV2_ETIMEDOUT 0x8001000Bu
#define LV2_EEXIST 0x80010014u
#define RECEIVE_US UINT64_C(100000)        /* wake to service the system callbacks */
#define NO_FRAME_US UINT64_C(3000000)      /* a phase fails after this long without a frame */
#define ATTACH_WAIT_US UINT64_C(3000000)

_Static_assert(ATOMIC_INT_LOCK_FREE == 2, "exit flag requires lock-free atomics");
static atomic_uint quitting;
static sys_event_queue_t queue;
static sys_ipc_key_t queue_key;
static uint8_t *rgba;

static void exit_callback(uint64_t status, uint64_t param, void *data)
{
	(void)param; (void)data;
	if (status == CELL_SYSUTIL_REQUEST_EXITGAME) atomic_store_explicit(&quitting, 1, memory_order_release);
}

static int pump(void *p)
{
	(void)p;
	const int rc = cellSysutilCheckCallback();
	return rc ? rc : atomic_load_explicit(&quitting, memory_order_acquire) ? 1 : 0;
}

static uint64_t now_us(void) { return (uint64_t)sys_time_get_system_time(); }

static const char *event_name(uint64_t e)
{
	switch (e) {
	case CELL_CAMERA_ATTACH: return "attach";
	case CELL_CAMERA_DETACH: return "detach";
	case CELL_CAMERA_FRAME_UPDATE: return "frame_update";
	case CELL_CAMERA_OPEN: return "open";
	case CELL_CAMERA_CLOSE: return "close";
	case CELL_CAMERA_START: return "start";
	case CELL_CAMERA_STOP: return "stop";
	case CELL_CAMERA_RESET: return "reset";
	default: return "unknown";
	}
}

/* An IPC-keyed queue: the camera library connects its own port to the key. */
static int create_queue(void)
{
	sys_event_queue_attribute_t attr;
	sys_event_queue_attribute_initialize(attr);
	for (unsigned n = 0; n < 64; n++) {
		queue_key = (sys_ipc_key_t)(UINT64_C(0x8000CA4E00000000) | (((uint64_t)sys_process_getpid() & 0xFFFFFF) << 8) | n);
		const int rc = sys_event_queue_create(&queue, &attr, queue_key, QUEUE_DEPTH);
		if ((uint32_t)rc != LV2_EEXIST) return rc;
	}
	return (int)LV2_EEXIST;
}

/* Wait for events: blocks up to RECEIVE_US for the first, then takes every
 * other pending one.  Returns the number taken (0 on timeout) or an error. */
static int take_events(sys_event_t *ev, int max)
{
	int rc = sys_event_queue_receive(queue, &ev[0], RECEIVE_US);
	if ((uint32_t)rc == LV2_ETIMEDOUT) return 0;
	if (rc) return rc;
	int more = 0;
	rc = sys_event_queue_tryreceive(queue, &ev[1], max - 1, &more);
	if (rc) return rc;
	return 1 + more;
}

typedef struct Phase {
	const char *name;
	int mode;
	unsigned events, frames, shown, skipped, empty, bad, buf_use[2], ts_backwards, complete_fail, other;
	uint64_t first_ts, last_ts, start_us, end_us;
	int rc;
	const char *why;
} Phase;

static int open_camera(CellCameraInfoEx *info, sys_memory_container_t *container, int *container_owned, int mode)
{
	memset(info, 0, sizeof *info);
	info->format = CELL_CAMERA_YUV422;
	info->resolution = CELL_CAMERA_VGA;
	info->framerate = 30;
	info->info_ver = CELL_CAMERA_INFO_VER;
	info->read_mode = mode;
	int size = cellCameraGetBufferSize(0, info);
	if (size < 0) return size;
	const size_t bytes = ((size_t)size + 0xFFFFF) & ~(size_t)0xFFFFF;
	int rc = sys_memory_container_create(container, bytes);
	if (rc) return rc;
	*container_owned = 1;
	info->container = *container;
	printf("CAMERA_EVENTS_BUFFER mode=%s needs=%d container=%u\n", mode == CELL_CAMERA_READ_DIRECT ? "direct" : "funccall",
	       size, (unsigned)bytes);
	return cellCameraOpenEx(0, info);
}

static void run_phase(Phase *ph)
{
	CellCameraInfoEx info;
	sys_memory_container_t container = 0;
	int container_owned = 0, open = 0, started = 0;
	sys_event_t ev[QUEUE_DEPTH];

	ph->rc = open_camera(&info, &container, &container_owned, ph->mode);
	if (ph->rc) { ph->why = "open"; goto done; }
	open = 1;
	printf("CAMERA_EVENTS_OPEN %s format=%d %dx%d fps=%d bytes=%d buffer=%p pbuf=%08x/%08x\n", ph->name, (int)info.format,
	       info.width, info.height, info.framerate, info.bytesize, (void *)info.buffer, (unsigned)info.pbuf[0],
	       (unsigned)info.pbuf[1]);
	if (info.width != WIDTH || info.height != HEIGHT || info.read_mode != ph->mode ||
	    (ph->mode == CELL_CAMERA_READ_DIRECT ? (!info.pbuf[0] || !info.pbuf[1]) : !info.buffer)) {
		ph->rc = -1; ph->why = "unexpected open result"; goto done;
	}
	if ((ph->rc = cellCameraStart(0))) { ph->why = "start"; goto done; }
	started = 1;
	ph->start_us = now_us();
	uint64_t last_frame_us = ph->start_us;

	while (ph->shown < PHASE_FRAMES) {
		const int p = pump(NULL);
		if (p < 0) { ph->rc = p; ph->why = "system callback"; goto done; }
		if (p == 1) { ph->rc = 1; ph->why = "exit requested"; goto done; }
		const int n = take_events(ev, QUEUE_DEPTH);
		if (n < 0) { ph->rc = n; ph->why = "event queue receive"; goto done; }
		if (n == 0 && now_us() - last_frame_us > NO_FRAME_US) { ph->rc = -1; ph->why = "no frame event for 3 s"; goto done; }

		/* The newest frame update of this batch is shown; the others are only accounted for. */
		int newest = -1;
		for (int i = 0; i < n; i++) {
			++ph->events;
			if (ev[i].data1 == CELL_CAMERA_FRAME_UPDATE) newest = i;
			else if (ev[i].data1 == CELL_CAMERA_DETACH) { ph->rc = -1; ph->why = "camera detached"; goto done; }
			else { ++ph->other; printf("CAMERA_EVENTS_EVENT %s data2=0x%" PRIx64 "\n", event_name(ev[i].data1), ev[i].data2); }
		}
		for (int i = 0; i < n; i++) {
			if (ev[i].data1 != CELL_CAMERA_FRAME_UPDATE) continue;
			++ph->frames;
			last_frame_us = now_us();
			if (ph->mode == CELL_CAMERA_READ_FUNCCALL) {
				if ((ev[i].data2 & 0xFFFF) != 0) { ++ph->bad; continue; }
				if (i != newest) { ++ph->skipped; continue; }
				CellCameraReadEx read;
				memset(&read, 0, sizeof read);
				read.version = CELL_CAMERA_READ_VER;
				read.pbuf = info.buffer;
				const int rc = cellCameraReadEx(0, &read);
				if (rc) { ph->rc = rc; ph->why = "cellCameraReadEx"; goto done; }
				if (!read.bytesread) { ++ph->empty; continue; }
				if (read.bytesread != FRAME_BYTES) { ++ph->bad; continue; }
				const uint64_t ts = (uint64_t)read.timestamp;
				if (ph->last_ts && ts < ph->last_ts) ++ph->ts_backwards;
				if (!ph->first_ts) ph->first_ts = ts;
				ph->last_ts = ts;
				if (eye_yuv422_rgba(info.buffer, read.bytesread, WIDTH * 2, rgba, RGBA_BYTES, WIDTH * 4, WIDTH, HEIGHT)) {
					ph->rc = -1; ph->why = "convert"; goto done;
				}
			} else {
				const uint32_t bytes = (uint32_t)(ev[i].data2 >> 32);
				const uint32_t buf = (uint32_t)(ev[i].data2 >> 16) & 0xFFFF, dev = (uint32_t)ev[i].data2 & 0xFFFF;
				const uint64_t ts = ev[i].data3;
				if (dev != 0 || buf > 1 || bytes != FRAME_BYTES) {
					++ph->bad;
					printf("CAMERA_EVENTS_BAD_EVENT data2=0x%016" PRIx64 " data3=0x%016" PRIx64 "\n", ev[i].data2, ev[i].data3);
					if (buf <= 1 && cellCameraReadComplete(0, buf, 0)) ++ph->complete_fail;
					continue;
				}
				++ph->buf_use[buf];
				if (ph->last_ts && ts < ph->last_ts) ++ph->ts_backwards;
				if (!ph->first_ts) ph->first_ts = ts;
				ph->last_ts = ts;
				int conv = 0;
				if (i == newest)
					conv = eye_yuv422_rgba((const uint8_t *)(uintptr_t)info.pbuf[buf], bytes, WIDTH * 2, rgba, RGBA_BYTES,
					                       WIDTH * 4, WIDTH, HEIGHT);
				else
					++ph->skipped;
				/* Hand the buffer back as soon as it has been read, shown or not. */
				if (cellCameraReadComplete(0, buf, 0)) ++ph->complete_fail;
				if (conv) { ph->rc = -1; ph->why = "convert"; goto done; }
				if (i != newest) continue;
			}
			/* An exit request seen while the flip drains is caught by the pump at the loop top. */
			const int rc = eye_display_present(rgba, RGBA_BYTES, pump, NULL);
			if (rc < 0) { ph->rc = rc; ph->why = "present"; goto done; }
			++ph->shown;
		}
	}
	ph->rc = 0;
done:
	ph->end_us = now_us();
	if (started) { const int rc = cellCameraStop(0); if (rc && !ph->rc) { ph->rc = rc; ph->why = "stop"; } }
	if (open) { const int rc = cellCameraClose(0); if (rc && !ph->rc) { ph->rc = rc; ph->why = "close"; } if (!rc) open = 0; }
	/* Events still queued from this phase must not reach the next one. */
	int left = 0;
	while (sys_event_queue_tryreceive(queue, ev, QUEUE_DEPTH, &left) == 0 && left > 0) {}
	if (container_owned && !open) sys_memory_container_destroy(container);
}

static int print_phase(const Phase *ph)
{
	const uint64_t us = ph->end_us - ph->start_us;
	const uint64_t fps_milli = us ? (uint64_t)ph->frames * UINT64_C(1000000000) / us : 0;
	const uint64_t span = ph->last_ts - ph->first_ts;
	printf("CAMERA_EVENTS_PHASE %s rc=0x%08x%s%s events=%u frame_updates=%u shown=%u skipped=%u empty=%u bad=%u "
	       "buffers=%u/%u ts_backwards=%u complete_fail=%u other=%u elapsed_us=%" PRIu64 " update_fps_milli=%" PRIu64
	       " ts_span=%" PRIu64 "\n",
	       ph->name, (unsigned)ph->rc, ph->why ? " " : "", ph->why ? ph->why : "", ph->events, ph->frames, ph->shown,
	       ph->skipped, ph->empty, ph->bad, ph->buf_use[0], ph->buf_use[1], ph->ts_backwards, ph->complete_fail, ph->other,
	       us, fps_milli, span);
	int ok = ph->rc == 0 && ph->shown == PHASE_FRAMES && ph->bad == 0 && ph->ts_backwards == 0 && ph->complete_fail == 0;
	if (ph->mode == CELL_CAMERA_READ_DIRECT) ok = ok && ph->buf_use[0] && ph->buf_use[1];   /* both buffers in turn */
	return ok;
}

int main(void)
{
	int rc = 0, callback = 0, display = 0, module = 0, init = 0, have_queue = 0, notify = 0, quit = 0;
	const char *stage = "allocate";
	Phase phases[2] = { { .name = "funccall", .mode = CELL_CAMERA_READ_FUNCCALL },
	                    { .name = "direct", .mode = CELL_CAMERA_READ_DIRECT } };
	int phases_ok = 0, no_camera = 0;

	rgba = malloc(RGBA_BYTES);
	if (!rgba) { rc = -1; goto finish; }
	stage = "register_callback";
	if ((rc = cellSysutilRegisterCallback(0, exit_callback, NULL))) goto finish;
	callback = 1;
	stage = "display_init";
	if ((rc = eye_display_init())) goto finish;
	display = 1;
	stage = "load_module";
	if ((rc = cellSysmoduleLoadModule(CELL_SYSMODULE_CAMERA))) goto finish;
	module = 1;
	stage = "init";
	if ((rc = cellCameraInit())) goto finish;
	init = 1;
	stage = "event_queue";
	if ((rc = create_queue())) goto finish;
	have_queue = 1;
	stage = "notify";
	if ((rc = cellCameraSetNotifyEventQueue2(queue_key, SYS_EVENT_PORT_NO_NAME, CELL_CAMERA_EFLAG_FRAME_UPDATE))) goto finish;
	notify = 1;
	printf("CAMERA_EVENTS_QUEUE key=0x%016" PRIx64 " depth=%d flags=frame_update\n", (uint64_t)queue_key, QUEUE_DEPTH);

	/* Device 0 must be attached; otherwise give an attach event a moment. */
	if (cellCameraIsAttached(0) != 1) {
		sys_event_t ev[QUEUE_DEPTH];
		const uint64_t t0 = now_us();
		int attached = 0;
		while (!attached && now_us() - t0 < ATTACH_WAIT_US) {
			if (pump(NULL)) { quit = 1; break; }
			const int n = take_events(ev, QUEUE_DEPTH);
			if (n < 0) { rc = n; stage = "attach wait"; goto finish; }
			for (int i = 0; i < n; i++) {
				printf("CAMERA_EVENTS_EVENT %s data2=0x%" PRIx64 "\n", event_name(ev[i].data1), ev[i].data2);
				if (ev[i].data1 == CELL_CAMERA_ATTACH && (ev[i].data2 & 0xFFFF) == 0) attached = 1;
			}
		}
		if (!attached) { no_camera = !quit; goto finish; }
	}
	stage = "capture";
	for (int i = 0; i < 2 && !quit; i++) {
		run_phase(&phases[i]);
		phases_ok += print_phase(&phases[i]);
		if (phases[i].rc == 1) quit = 1;
	}
finish:
	if (notify) {
		const int r = cellCameraRemoveNotifyEventQueue2(queue_key);
		printf("CAMERA_EVENTS_CLEANUP remove_notify rc=0x%08x\n", (unsigned)r);
		if (r && rc >= 0) rc = r;
	}
	if (have_queue) {
		const int r = sys_event_queue_destroy(queue, 0);
		printf("CAMERA_EVENTS_CLEANUP queue rc=0x%08x\n", (unsigned)r);
		if (r && rc >= 0) rc = r;
	}
	if (init) { const int r = cellCameraEnd(); if (r && rc >= 0) rc = r; }
	if (module) { const int r = cellSysmoduleUnloadModule(CELL_SYSMODULE_CAMERA); if (r && rc >= 0) rc = r; }
	if (display) eye_display_end();
	if (callback) cellSysutilUnregisterCallback(0);
	free(rgba);
	if (rc) { printf("CAMERA_EVENTS_FAIL %s rc=0x%08x\n", stage, (unsigned)rc); return 1; }
	if (quit) { puts("CAMERA_EVENTS_QUIT"); return 0; }
	if (no_camera) { puts("CAMERA_EVENTS_NO_CAMERA queue registered and removed cleanly; no camera attached"); return 0; }
	if (phases_ok != 2) { printf("CAMERA_EVENTS_FAIL %d of 2 phases passed\n", phases_ok); return 1; }
	puts("CAMERA_EVENTS_OK");
	return 0;
}
