/* hello-spu-camera-raw - PlayStation Eye RAW8 (Bayer) frames demosaiced on four
 * SPU threads, checked byte for byte against the PPU demosaic.
 *
 * Each SPU thread owns 120 rows (spu/source/spu_raw.c, bayer.c's arithmetic:
 * bilinear, integer, mirrored borders).  Per frame the PPU posts a sequence
 * number to every thread's mailbox and waits for each thread's status line.
 *
 *   1. Generated frames: 16 pseudo-random RAW frames, four in each Bayer
 *      order, every one compared with hello-ppu-camera-raw's bayer_rgba.
 *   2. The camera: RAW8 VGA at 60 fps, 300 frames demosaiced on the SPUs in
 *      the Eye's measured order (BGGR, hello-ppu-camera-raw) and shown; every
 *      10th frame is also demosaiced on the PPU and compared (measured on the
 *      console: the PPU takes ~23 ms a frame, the four SPUs ~4.5 ms).
 *
 * With no camera attached (RPCS3) only step 1 runs.  The SPU group teardown
 * is hello-spu-camera-convert's (convert_core.c): join only after every
 * thread posted EXITING, buffers released only once no thread can run.
 *
 * Prints SPU_RAW_OK, SPU_RAW_NO_CAMERA, SPU_RAW_QUIT or SPU_RAW_FAIL. */
#include <inttypes.h>
#include <malloc.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/memory.h>
#include <sys/process.h>
#include <sys/spu.h>
#include <sys/sys_time.h>
#include <cell/camera.h>
#include <cell/sysmodule.h>
#include <cell/sysutil.h>
#include "eye_display.h"
#include "bayer.h"
#include "convert_core.h"
#include "raw_job.h"
#include "spu_raw_bin.h"

SYS_PROCESS_PARAM(1001, 0x100000);

enum { W = RAW_W, H = RAW_H, RAW_BYTES = W * H, RGBA_BYTES = W * H * 4, CAMERA_FRAMES = 300, SYNTHETIC_FRAMES = 16,
       VERIFY_EVERY = 10, EYE_ORDER = BAYER_BGGR };
_Static_assert(H % (RAW_THREADS * RAW_CHUNK_ROWS) == 0, "bands of whole chunks");
_Static_assert((int)CV_THREADS == (int)RAW_THREADS &&
               (int)CV_JOIN_ALL_THREADS_EXIT == (int)SPU_THREAD_GROUP_JOIN_ALL_THREADS_EXIT, "teardown core");
#define EA(p) ((uint64_t)(uintptr_t)(p))
#define SPU_WAIT_US UINT64_C(1000000)
#define FRAME_WAIT_US UINT64_C(3000000)

_Static_assert(ATOMIC_INT_LOCK_FREE == 2, "exit flag requires lock-free atomics");
static atomic_uint quitting;

static struct {
	sysSpuImage image;
	sys_spu_group_t group;
	sys_spu_thread_t thread[RAW_THREADS];
	RawJob job[RAW_THREADS];
	volatile RawStatus status[RAW_THREADS];
	uint32_t seq;
} spu __attribute__((aligned(128)));
static CvGroup owned;
static uint8_t *raw, *rgba, *ref;
static uint64_t timebase;

typedef struct Totals { unsigned frames, verified, mismatched; uint64_t spu_us, ticks_max; } Totals;
static Totals synthetic, camera;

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

static int spu_start(void)
{
	int rc;
	if ((rc = sysSpuInitialize(6, 0))) return rc;
	if ((rc = sysSpuImageImport(&spu.image, spu_raw_bin, 0))) return rc;
	owned.image_open = 1;
	sysSpuThreadGroupAttribute ga = { .nsize = 7, .name = (const char *)EA("rawdem"), .type = 0 };
	if ((rc = sysSpuThreadGroupCreate(&spu.group, RAW_THREADS, 100, &ga))) return rc;
	owned.group_created = 1;
	for (unsigned i = 0; i < RAW_THREADS; i++) {
		RawJob *j = &spu.job[i];
		j->raw = EA(raw); j->rgba = EA(rgba); j->status = EA(&spu.status[i]);
		j->rows = H / RAW_THREADS; j->first_row = i * j->rows; j->pattern = EYE_ORDER;
		sysSpuThreadAttribute ta = { .name = (const char *)EA("rawspu"), .nsize = 7, .option = SPU_THREAD_ATTR_NONE };
		sysSpuThreadArgument arg = { .arg0 = EA(j) };
		if ((rc = sysSpuThreadInitialize(&spu.thread[i], spu.group, i, &spu.image, &ta, &arg))) return rc;
	}
	__asm__ volatile("sync" ::: "memory");
	if ((rc = sysSpuThreadGroupStart(spu.group))) return rc;
	owned.started = 1;
	return 0;
}

static int spu_wait(uint32_t seq)
{
	const uint64_t t0 = now_us();
	for (;;) {
		unsigned done = 0;
		for (unsigned i = 0; i < RAW_THREADS; i++) done += spu.status[i].seq == seq;
		if (done == RAW_THREADS) { __asm__ volatile("lwsync" ::: "memory"); return 0; }
		if (now_us() - t0 > SPU_WAIT_US) return -1;
	}
}

/* Demosaic raw[] in `pattern` on the SPUs; compare with the PPU when asked. */
static int demosaic(Totals *t, unsigned pattern, int verify)
{
	/* One mailbox word carries the frame and its order: (sequence << 2) | order. */
	__asm__ volatile("sync" ::: "memory");
	const uint32_t seq = (++spu.seq << 2) | (pattern & 3u);
	const uint64_t t0 = now_us();
	for (unsigned i = 0; i < RAW_THREADS; i++) {
		const int rc = sysSpuThreadWriteMb(spu.thread[i], seq);
		if (rc) { printf("SPU_RAW_FAIL mailbox thread %u rc=0x%08x\n", i, (unsigned)rc); return rc; }
	}
	if (spu_wait(seq)) { puts("SPU_RAW_FAIL SPU threads did not finish within 1 s"); return -1; }
	t->spu_us += now_us() - t0;
	uint32_t m = 0;
	for (unsigned i = 0; i < RAW_THREADS; i++) if (spu.status[i].ticks > m) m = spu.status[i].ticks;
	t->ticks_max += m;
	t->frames++;
	if (verify) {
		if (bayer_rgba(raw, W, H, (enum BayerPattern)pattern, ref)) return -1;
		t->verified++;
		if (memcmp(rgba, ref, RGBA_BYTES)) {
			if (!t->mismatched) {
				size_t at = 0;
				while (rgba[at] == ref[at]) at++;
				printf("SPU_RAW_MISMATCH frame %u pattern %s byte %u spu %u ppu %u\n", t->frames, bayer_name((enum BayerPattern)pattern),
				       (unsigned)at, rgba[at], ref[at]);
			}
			t->mismatched++;
		}
	}
	return 0;
}

static void print_totals(const char *what, const Totals *t)
{
	const uint64_t n = t->frames ? t->frames : 1;
	printf("SPU_RAW_%s frames=%u verified=%u mismatched=%u spu_us_per_frame=%" PRIu64 " spu_busy_us_per_frame=%" PRIu64 "\n", what,
	       t->frames, t->verified, t->mismatched, t->spu_us / n, timebase ? t->ticks_max * UINT64_C(1000000) / timebase / n : 0);
}

/* ---- the camera (hello-ppu-camera-raw's session handling) ---- */
typedef struct Session { CellCameraInfoEx info; sys_memory_container_t container; int container_owned, open, started; } Session;

static int session_open(Session *s)
{
	memset(s, 0, sizeof *s);
	s->info.format = CELL_CAMERA_RAW8; s->info.resolution = CELL_CAMERA_VGA; s->info.framerate = 60;
	s->info.info_ver = CELL_CAMERA_INFO_VER; s->info.read_mode = CELL_CAMERA_READ_FUNCCALL;
	const int size = cellCameraGetBufferSize(0, &s->info);
	if (size < 0) return size;
	int rc = sys_memory_container_create(&s->container, ((size_t)size + 0xFFFFF) & ~(size_t)0xFFFFF);
	if (rc) return rc;
	s->container_owned = 1;
	s->info.container = s->container;
	if ((rc = cellCameraOpenEx(0, &s->info))) return rc;
	s->open = 1;
	printf("SPU_RAW_OPEN format=%d %dx%d fps=%d bytes=%d\n", (int)s->info.format, s->info.width, s->info.height, s->info.framerate,
	       s->info.bytesize);
	if (s->info.format != CELL_CAMERA_RAW8 || s->info.width != W || s->info.height != H || s->info.bytesize != RAW_BYTES) return -1;
	if ((rc = cellCameraStart(0))) return rc;
	s->started = 1;
	return 0;
}

static int session_close(Session *s)
{
	int rc = 0, r;
	if (s->started && (r = cellCameraStop(0)) && !rc) rc = r;
	if (s->open) { if ((r = cellCameraClose(0))) { if (!rc) rc = r; } else s->open = 0; }
	if (s->container_owned && !s->open) {
		if ((r = sys_memory_container_destroy(s->container))) { if (!rc) rc = r; }
		else s->container_owned = 0;
	}
	return rc;
}

/* The next new frame copied to raw[]; 0, 1 on an exit request, or an error. */
static int next_frame(Session *s, uint32_t *number)
{
	const uint64_t t0 = now_us();
	for (;;) {
		const int p = pump(NULL);
		if (p) return p;
		CellCameraReadEx read;
		memset(&read, 0, sizeof read);
		read.version = CELL_CAMERA_READ_VER;
		read.pbuf = s->info.buffer;
		const int rc = cellCameraReadEx(0, &read);
		if (rc && (uint32_t)rc != CELL_CAMERA_ERROR_BUSY && (uint32_t)rc != CELL_CAMERA_ERROR_TIMEOUT) return rc;
		if (!rc && read.bytesread == RAW_BYTES && read.frame != *number) {
			*number = read.frame;
			memcpy(raw, s->info.buffer, RAW_BYTES);
			return 0;
		}
		if (!rc && read.bytesread && read.bytesread != RAW_BYTES) { printf("SPU_RAW_FAIL frame of %u bytes\n", read.bytesread); return -1; }
		if (now_us() - t0 > FRAME_WAIT_US) { puts("SPU_RAW_FAIL no frame within 3 s"); return -1; }
		usleep(500);
	}
}

/* ---- the teardown core's view of lv2 ---- */
static int op_write_mb(void *p, unsigned i, uint32_t v) { (void)p; return sysSpuThreadWriteMb(spu.thread[i], v); }
static int op_wait_exiting(void *p) { (void)p; return spu_wait(RAW_EXITING); }
static int op_terminate(void *p) { (void)p; return sysSpuThreadGroupTerminate(spu.group, -1); }
static int op_join(void *p, uint32_t *c, uint32_t *s) { (void)p; return sysSpuThreadGroupJoin(spu.group, c, s); }
static int op_exit_status(void *p, unsigned i, int32_t *s) { (void)p; return sysSpuThreadGetExitStatus(spu.thread[i], s); }
static int op_destroy(void *p) { (void)p; return sysSpuThreadGroupDestroy(spu.group); }
static int op_image_close(void *p) { (void)p; return sysSpuImageClose(&spu.image); }

int main(void)
{
	int rc = 0, callback = 0, display = 0, module = 0, init = 0, quit = 0, no_camera = 0;
	unsigned shown = 0;
	uint64_t live_us = 0;
	const char *stage = "allocate";
	Session s;
	memset(&s, 0, sizeof s);

	raw = memalign(128, RAW_BYTES); rgba = memalign(128, RGBA_BYTES); ref = memalign(128, RGBA_BYTES);
	if (!raw || !rgba || !ref) { rc = -1; goto finish; }
	timebase = sys_time_get_timebase_frequency();
	stage = "register_callback";
	if ((rc = cellSysutilRegisterCallback(0, exit_callback, NULL))) goto finish;
	callback = 1;
	stage = "display_init";
	if ((rc = eye_display_init())) goto finish;
	display = 1;
	stage = "spu_start";
	if ((rc = spu_start())) goto finish;

	/* 1. Generated frames, every order, every frame verified. */
	stage = "synthetic";
	uint32_t x = 0x2545F491u;
	for (unsigned n = 0; n < SYNTHETIC_FRAMES; n++) {
		for (size_t i = 0; i < RAW_BYTES; i++) { x ^= x << 13; x ^= x >> 17; x ^= x << 5; raw[i] = (uint8_t)x; }
		if ((rc = demosaic(&synthetic, n % BAYER_PATTERNS, 1))) goto finish;
		if ((rc = eye_display_present(rgba, RGBA_BYTES, pump, NULL)) < 0) goto finish;
		rc = 0;
	}
	print_totals("SYNTHETIC", &synthetic);

	/* 2. The camera. */
	stage = "camera_module";
	if ((rc = cellSysmoduleLoadModule(CELL_SYSMODULE_CAMERA))) goto finish;
	module = 1;
	stage = "camera_init";
	if ((rc = cellCameraInit())) goto finish;
	init = 1;
	if (cellCameraIsAttached(0) != 1) { no_camera = 1; goto finish; }
	stage = "camera_open";
	if ((rc = session_open(&s))) goto finish;
	stage = "camera_frames";
	uint32_t number = UINT32_MAX;
	for (int skip = 0; skip < 5 && !rc; skip++) rc = next_frame(&s, &number);
	if (rc == 1) { quit = 1; rc = 0; }
	if (rc || quit) goto finish;
	const uint64_t t0 = now_us();
	while (shown < CAMERA_FRAMES) {
		if ((rc = next_frame(&s, &number))) { if (rc == 1) { quit = 1; rc = 0; } break; }
		if ((rc = demosaic(&camera, EYE_ORDER, shown % VERIFY_EVERY == 0))) break;
		if ((rc = eye_display_present(rgba, RGBA_BYTES, pump, NULL)) < 0) break;
		rc = 0;
		shown++;
	}
	live_us = now_us() - t0;
	print_totals("CAMERA", &camera);
finish:;
	const int sc = session_close(&s);
	if (sc && !rc) { rc = sc; stage = "camera_close"; }
	if (init) { const int r = cellCameraEnd(); if (r && !rc) { rc = r; stage = "camera_end"; } }
	if (module) { const int r = cellSysmoduleUnloadModule(CELL_SYSMODULE_CAMERA); if (r && !rc) { rc = r; stage = "camera_unload"; } }
	const CvOps ops = { NULL, op_write_mb, op_wait_exiting, op_terminate, op_join, op_exit_status, op_destroy, op_image_close };
	const CvTeardown td = cv_teardown(&ops, &owned);
	printf("SPU_RAW_CLEANUP failed_steps=0x%02x rc=0x%08x quiesced=%d retained=%d cause=%u status=%u\n", td.failed, (unsigned)td.rc,
	       td.quiesced, td.retained, td.cause, td.status);
	if (display) eye_display_end();
	if (callback) cellSysutilUnregisterCallback(0);
	free(ref);
	if (td.quiesced) { free(raw); free(rgba); }
	if (shown)
		printf("SPU_RAW_LIVE shown=%u fps_milli=%" PRIu64 "\n", shown, live_us ? (uint64_t)shown * UINT64_C(1000000000) / live_us : 0);
	if (rc) { printf("SPU_RAW_FAIL %s rc=0x%08x\n", stage, (unsigned)rc); return 1; }
	if (td.rc) { printf("SPU_RAW_FAIL SPU teardown: %s\n", td.why ? td.why : "?"); return 1; }
	if (synthetic.mismatched || synthetic.verified != SYNTHETIC_FRAMES) { puts("SPU_RAW_FAIL generated frames differ from the PPU demosaic"); return 1; }
	if (camera.mismatched) { puts("SPU_RAW_FAIL camera frames differ from the PPU demosaic"); return 1; }
	if (quit) { puts("SPU_RAW_QUIT"); return 0; }
	if (no_camera) { puts("SPU_RAW_NO_CAMERA generated frames verified; no camera attached"); return 0; }
	if (shown != CAMERA_FRAMES) { puts("SPU_RAW_FAIL incomplete"); return 1; }
	puts("SPU_RAW_OK");
	return 0;
}
