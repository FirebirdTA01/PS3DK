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
 * The loop, teardown and verdict are in events_core.c, which reaches the
 * camera only through the CeOps below (and is tested on the host against a
 * mock).  Events for another device are never acted on; a phase fails if no
 * frame is shown for 3 s whatever else arrives; a failure in a phase or its
 * teardown is never hidden by a later exit request.
 *
 * Prints CAMERA_EVENTS_OK, CAMERA_EVENTS_NO_CAMERA, CAMERA_EVENTS_QUIT, or
 * CAMERA_EVENTS_FAIL with the reason.  Conversion and display are
 * hello-ppu-camera's (eye_yuv.c, eye_display.c). */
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
#include "events_core.h"

SYS_PROCESS_PARAM(1001, 0x100000);

enum { WIDTH = 640, HEIGHT = 480, FRAME_BYTES = WIDTH * HEIGHT * 2, RGBA_BYTES = WIDTH * HEIGHT * 4 };
#define LV2_ETIMEDOUT 0x8001000Bu
#define LV2_EEXIST 0x80010014u
_Static_assert(CE_DETACH == CELL_CAMERA_DETACH && CE_ATTACH == CELL_CAMERA_ATTACH &&
               CE_FRAME_UPDATE == CELL_CAMERA_FRAME_UPDATE, "event codes");
_Static_assert(CE_FUNCCALL == CELL_CAMERA_READ_FUNCCALL && CE_DIRECT == CELL_CAMERA_READ_DIRECT, "read modes");
_Static_assert(ATOMIC_INT_LOCK_FREE == 2, "exit flag requires lock-free atomics");

static atomic_uint quitting;
typedef struct Camera {
	sys_event_queue_t queue;
	sys_ipc_key_t key;
	CellCameraInfoEx info;
	sys_memory_container_t container;
	uint8_t *rgba;
} Camera;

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

static uint64_t now(void *p) { (void)p; return (uint64_t)sys_time_get_system_time(); }
static int attached(void *p) { (void)p; return cellCameraIsAttached(0); }

static int open_camera(void *p, int mode)
{
	Camera *c = p;
	memset(&c->info, 0, sizeof c->info);
	c->info.format = CELL_CAMERA_YUV422;
	c->info.resolution = CELL_CAMERA_VGA;
	c->info.framerate = 30;
	c->info.info_ver = CELL_CAMERA_INFO_VER;
	c->info.read_mode = mode;
	const int size = cellCameraGetBufferSize(0, &c->info);
	if (size < 0) return size;
	const size_t bytes = ((size_t)size + 0xFFFFF) & ~(size_t)0xFFFFF;
	int rc = sys_memory_container_create(&c->container, bytes);
	if (rc) return rc;
	c->info.container = c->container;
	printf("CAMERA_EVENTS_BUFFER mode=%s needs=%d container=%u\n", mode == CE_DIRECT ? "direct" : "funccall", size,
	       (unsigned)bytes);
	rc = cellCameraOpenEx(0, &c->info);
	if (!rc) {
		printf("CAMERA_EVENTS_OPEN %s format=%d %dx%d fps=%d bytes=%d buffer=%p pbuf=%08x/%08x\n",
		       mode == CE_DIRECT ? "direct" : "funccall", (int)c->info.format, c->info.width, c->info.height,
		       c->info.framerate, c->info.bytesize, (void *)c->info.buffer, (unsigned)c->info.pbuf[0],
		       (unsigned)c->info.pbuf[1]);
		if (c->info.width == WIDTH && c->info.height == HEIGHT && c->info.read_mode == mode &&
		    (mode == CE_DIRECT ? (c->info.pbuf[0] && c->info.pbuf[1]) : c->info.buffer != NULL))
			return 0;
		puts("CAMERA_EVENTS_OPEN unexpected result");
		if (cellCameraClose(0)) return -1;      /* still open: the container stays the camera's */
		rc = -1;
	}
	const int destroyed = sys_memory_container_destroy(c->container);
	return rc ? rc : destroyed;
}

static int start(void *p) { (void)p; return cellCameraStart(0); }
static int stop(void *p) { (void)p; return cellCameraStop(0); }
static int close_camera(void *p) { (void)p; return cellCameraClose(0); }
static int release(void *p) { return sys_memory_container_destroy(((Camera *)p)->container); }

static int receive(void *p, CeEvent *out, int max, uint64_t timeout_us)
{
	Camera *c = p;
	sys_event_t ev[CE_MAX_EVENTS];
	int n = 0, more = 0, rc;
	if (max > CE_MAX_EVENTS) max = CE_MAX_EVENTS;
	if (timeout_us) {
		rc = sys_event_queue_receive(c->queue, &ev[0], timeout_us);
		if ((uint32_t)rc == LV2_ETIMEDOUT) return 0;
		if (rc) return rc;
		n = 1;
	}
	if ((rc = sys_event_queue_tryreceive(c->queue, &ev[n], max - n, &more))) return rc;
	n += more;
	for (int i = 0; i < n; i++) { out[i].data1 = ev[i].data1; out[i].data2 = ev[i].data2; out[i].data3 = ev[i].data3; }
	return n;
}

static int read_funccall(void *p, uint32_t *bytes, uint64_t *timestamp)
{
	Camera *c = p;
	CellCameraReadEx read;
	memset(&read, 0, sizeof read);
	read.version = CELL_CAMERA_READ_VER;
	read.pbuf = c->info.buffer;
	const int rc = cellCameraReadEx(0, &read);
	if (rc) return rc;
	*bytes = read.bytesread;
	*timestamp = (uint64_t)read.timestamp;
	return 0;
}

static int read_complete(void *p, uint32_t buffer) { (void)p; return cellCameraReadComplete(0, buffer, 0); }

static int convert(void *p, int mode, uint32_t buffer, uint32_t bytes)
{
	Camera *c = p;
	const uint8_t *src = mode == CE_DIRECT ? (const uint8_t *)(uintptr_t)c->info.pbuf[buffer] : c->info.buffer;
	return eye_yuv422_rgba(src, bytes, WIDTH * 2, c->rgba, RGBA_BYTES, WIDTH * 4, WIDTH, HEIGHT);
}

/* An exit request seen while the flip drains is caught by the pump at the
 * top of the core's loop. */
static int present(void *p) { return eye_display_present(((Camera *)p)->rgba, RGBA_BYTES, pump, p); }

/* An IPC-keyed queue: the camera library connects its own port to the key. */
static int create_queue(Camera *c)
{
	sys_event_queue_attribute_t attr;
	sys_event_queue_attribute_initialize(attr);
	for (unsigned n = 0; n < 64; n++) {
		c->key = (sys_ipc_key_t)(UINT64_C(0x8000CA4E00000000) | (((uint64_t)sys_process_getpid() & 0xFFFFFF) << 8) | n);
		const int rc = sys_event_queue_create(&c->queue, &attr, c->key, CE_MAX_EVENTS);
		if ((uint32_t)rc != LV2_EEXIST) return rc;
	}
	return (int)LV2_EEXIST;
}

int main(void)
{
	Camera camera;
	memset(&camera, 0, sizeof camera);
	int rc = 0, callback = 0, display = 0, module = 0, init = 0, have_queue = 0, notify = 0;
	const char *stage = "allocate";
	enum CeVerdict verdict = CE_FAIL;
	CeRun run;
	memset(&run, 0, sizeof run);

	camera.rgba = malloc(RGBA_BYTES);
	if (!camera.rgba) { rc = -1; goto finish; }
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
	if ((rc = create_queue(&camera))) goto finish;
	have_queue = 1;
	stage = "notify";
	if ((rc = cellCameraSetNotifyEventQueue2(camera.key, SYS_EVENT_PORT_NO_NAME, CELL_CAMERA_EFLAG_FRAME_UPDATE))) goto finish;
	notify = 1;
	printf("CAMERA_EVENTS_QUEUE key=0x%016" PRIx64 " depth=%d flags=frame_update\n", (uint64_t)camera.key, CE_MAX_EVENTS);

	stage = "capture";
	const CeOps ops = { &camera, attached, open_camera, start, stop, close_camera, release, receive,
	                    read_funccall, read_complete, convert, present, pump, now };
	const CeConfig config = { 150, FRAME_BYTES, UINT64_C(100000), UINT64_C(3000000), UINT64_C(3000000), 8 };
	verdict = ce_run(&ops, &config, &run);
finish:
	/* Teardown failures are recorded even after a clean capture. */
	if (notify) {
		const int r = cellCameraRemoveNotifyEventQueue2(camera.key);
		printf("CAMERA_EVENTS_CLEANUP remove_notify rc=0x%08x\n", (unsigned)r);
		if (r && !rc) { rc = r; stage = "remove_notify"; }
	}
	if (have_queue) {
		const int r = sys_event_queue_destroy(camera.queue, 0);
		printf("CAMERA_EVENTS_CLEANUP queue rc=0x%08x\n", (unsigned)r);
		if (r && !rc) { rc = r; stage = "queue_destroy"; }
	}
	if (init) { const int r = cellCameraEnd(); if (r && !rc) { rc = r; stage = "end"; } }
	if (module) { const int r = cellSysmoduleUnloadModule(CELL_SYSMODULE_CAMERA); if (r && !rc) { rc = r; stage = "unload"; } }
	if (display) eye_display_end();
	if (callback) cellSysutilUnregisterCallback(0);
	free(camera.rgba);

	if (rc) { printf("CAMERA_EVENTS_FAIL %s rc=0x%08x\n", stage, (unsigned)rc); return 1; }
	switch (verdict) {
	case CE_OK: puts("CAMERA_EVENTS_OK"); return 0;
	case CE_QUIT: puts("CAMERA_EVENTS_QUIT"); return 0;
	case CE_NO_CAMERA: puts("CAMERA_EVENTS_NO_CAMERA queue registered and removed cleanly; no camera attached"); return 0;
	default:
		if (run.failed) printf("CAMERA_EVENTS_FAIL %s rc=0x%08x\n", run.why, (unsigned)run.rc);
		else {
			const CePhase *ph = &run.phase[run.phases_run ? run.phases_run - 1 : 0];
			printf("CAMERA_EVENTS_FAIL phase %s: %s%s%s\n", ph->name, ph->why ? ph->why : "",
			       ph->why && ph->cleanup_why ? "; " : "", ph->cleanup_why ? ph->cleanup_why : (ph->why ? "" : "checks"));
		}
		return 1;
	}
}
