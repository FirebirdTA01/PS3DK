/* hello-spu-camera-convert - PlayStation Eye frames converted on four SPU
 * threads: packed YUV422 to byte RGBA (shown on screen) and to planar Y, U, V.
 *
 * Each SPU thread owns a band of 120 rows; per frame the PPU posts a sequence
 * number to every thread's inbound mailbox, each thread converts its band
 * with SIMD code and double-buffered DMA, then writes the sequence number and
 * the decrementer ticks it spent to its own status line.  The PPU checks
 * every frame byte for byte against its own converter (hello-ppu-camera's
 * eye_yuv422_rgba, and a plain planar split) and times both.
 *
 * Before the camera, 16 generated frames (every Y and U byte value, random
 * second luma and V, so both clamp ends) go through the same path.  With no camera attached
 * (RPCS3) only that part runs, and the result is SPU_CONVERT_NO_CAMERA.
 *
 * Prints SPU_CONVERT_OK, SPU_CONVERT_NO_CAMERA, SPU_CONVERT_QUIT, or
 * SPU_CONVERT_FAIL with the reason. */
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
#include "eye_capture.h"
#include "eye_display.h"
#include "eye_yuv.h"
#include "spu_yuv_job.h"
#include "convert_core.h"
#include "spu_yuv_bin.h"

SYS_PROCESS_PARAM(1001, 0x100000);

enum { WIDTH = SPU_YUV_WIDTH, HEIGHT = SPU_YUV_HEIGHT, FRAME_BYTES = WIDTH * HEIGHT * 2, RGBA_BYTES = WIDTH * HEIGHT * 4,
       PLANE_Y = WIDTH * HEIGHT, PLANE_UV = WIDTH * HEIGHT / 2, CAMERA_FRAMES = 150, SYNTHETIC_FRAMES = 16 };
_Static_assert(HEIGHT % (SPU_YUV_THREADS * SPU_YUV_CHUNK_ROWS) == 0, "bands of whole DMA rounds");
_Static_assert((int)CV_THREADS == (int)SPU_YUV_THREADS &&
               (int)CV_JOIN_ALL_THREADS_EXIT == (int)SPU_THREAD_GROUP_JOIN_ALL_THREADS_EXIT, "teardown core");
#define EA(p) ((uint64_t)(uintptr_t)(p))
#define SPU_WAIT_US UINT64_C(1000000)

_Static_assert(ATOMIC_INT_LOCK_FREE == 2, "exit flag requires lock-free atomics");
static atomic_uint quitting;

typedef struct Totals {
	unsigned frames, mismatched, planar_mismatched;
	uint64_t spu_wall_us, ppu_us, spu_ticks_max;
} Totals;

static struct {
	sysSpuImage image;
	sys_spu_group_t group;
	sys_spu_thread_t thread[SPU_YUV_THREADS];
	SpuYuvJob job[SPU_YUV_THREADS];
	volatile SpuYuvStatus status[SPU_YUV_THREADS];
	int image_ok, group_ok, started;
	uint32_t seq;
} spu __attribute__((aligned(128)));

static uint8_t *yuv, *rgba, *ref, *plane_y, *plane_u, *plane_v;
static uint64_t timebase;
static Totals synthetic, camera_totals, *totals;
static CvGroup owned;

typedef struct Camera {
	CellCameraInfoEx info;
	sys_memory_container_t container;
	int open;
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

static uint64_t now_us(void) { return (uint64_t)sys_time_get_system_time(); }

static int spu_start(void)
{
	int rc;
	if ((rc = sysSpuInitialize(6, 0))) return rc;
	if ((rc = sysSpuImageImport(&spu.image, spu_yuv_bin, 0))) return rc;
	spu.image_ok = owned.image_open = 1;
	sysSpuThreadGroupAttribute ga = { .nsize = 8, .name = (const char *)EA("yuvconv"), .type = 0 };
	if ((rc = sysSpuThreadGroupCreate(&spu.group, SPU_YUV_THREADS, 100, &ga))) return rc;
	spu.group_ok = owned.group_created = 1;
	for (unsigned i = 0; i < SPU_YUV_THREADS; i++) {
		SpuYuvJob *j = &spu.job[i];
		j->yuv = EA(yuv); j->rgba = EA(rgba); j->y = EA(plane_y); j->u = EA(plane_u); j->v = EA(plane_v);
		j->status = EA(&spu.status[i]);
		j->rows = HEIGHT / SPU_YUV_THREADS;
		j->first_row = i * j->rows;
		j->width = WIDTH;
		sysSpuThreadAttribute ta = { .name = (const char *)EA("yuvspu"), .nsize = 7, .option = SPU_THREAD_ATTR_NONE };
		sysSpuThreadArgument arg = { .arg0 = EA(j) };
		if ((rc = sysSpuThreadInitialize(&spu.thread[i], spu.group, i, &spu.image, &ta, &arg))) return rc;
	}
	__asm__ volatile("sync" ::: "memory");
	if ((rc = sysSpuThreadGroupStart(spu.group))) return rc;
	spu.started = owned.started = 1;
	return 0;
}

/* Wait until every thread's status reads `seq`; 0, or -1 after SPU_WAIT_US. */
static int spu_wait(uint32_t seq)
{
	const uint64_t t0 = now_us();
	for (;;) {
		unsigned done = 0;
		for (unsigned i = 0; i < SPU_YUV_THREADS; i++) done += spu.status[i].seq == seq;
		if (done == SPU_YUV_THREADS) { __asm__ volatile("lwsync" ::: "memory"); return 0; }
		if (now_us() - t0 > SPU_WAIT_US) return -1;
	}
}

/* Convert the frame in yuv[] on the SPUs, check it against the PPU, count. */
static int convert_and_check(void)
{
	const uint32_t seq = ++spu.seq;
	__asm__ volatile("sync" ::: "memory");                       /* the frame is in memory before the SPUs read it */
	const uint64_t t0 = now_us();
	for (unsigned i = 0; i < SPU_YUV_THREADS; i++) {
		const int rc = sysSpuThreadWriteMb(spu.thread[i], seq);
		if (rc) { printf("SPU_CONVERT_FAIL mailbox thread %u rc=0x%08x\n", i, (unsigned)rc); return rc; }
	}
	if (spu_wait(seq)) { puts("SPU_CONVERT_FAIL SPU threads did not finish within 1 s"); return -1; }
	const uint64_t t1 = now_us();
	if (eye_yuv422_rgba(yuv, FRAME_BYTES, WIDTH * 2, ref, RGBA_BYTES, WIDTH * 4, WIDTH, HEIGHT)) return -1;
	const uint64_t t2 = now_us();
	uint32_t max_ticks = 0;
	for (unsigned i = 0; i < SPU_YUV_THREADS; i++) if (spu.status[i].ticks > max_ticks) max_ticks = spu.status[i].ticks;
	if (memcmp(rgba, ref, RGBA_BYTES)) {
		if (!totals->mismatched) {
			size_t at = 0;
			while (rgba[at] == ref[at]) at++;
			printf("SPU_CONVERT_MISMATCH rgba frame=%u byte=%u spu=%u ppu=%u\n", totals->frames, (unsigned)at, rgba[at], ref[at]);
		}
		++totals->mismatched;
	}
	int planar_bad = 0;
	for (size_t p = 0; p < (size_t)WIDTH * HEIGHT / 2 && !planar_bad; p++) {
		const uint8_t *s = yuv + p * 4;
		planar_bad = plane_y[p * 2] != s[0] || plane_y[p * 2 + 1] != s[2] || plane_u[p] != s[1] || plane_v[p] != s[3];
	}
	totals->planar_mismatched += planar_bad;
	totals->frames++;
	totals->spu_wall_us += t1 - t0;
	totals->ppu_us += t2 - t1;
	totals->spu_ticks_max += max_ticks;
	return 0;
}

/* Frame n of the generated set: every Y and U byte value appears in each
 * frame (at shifted positions), the second luma and V are pseudo-random, so
 * the clamps at both ends are reached many times over. */
static void synthetic_frame(unsigned n)
{
	uint32_t x = 0x9E3779B9u * (n + 1);
	for (size_t i = 0; i < FRAME_BYTES; i += 4) {
		x ^= x << 13; x ^= x >> 17; x ^= x << 5;
		const size_t px = i / 4;
		yuv[i] = (uint8_t)(px + n * 16);                          /* Y0: every value in every row */
		yuv[i + 1] = (uint8_t)(px / 2 + n * 37);                  /* U  */
		yuv[i + 2] = (uint8_t)x;                                  /* Y1 */
		yuv[i + 3] = (uint8_t)(x >> 8);                           /* V  */
	}
}

static void print_totals(const char *what, const Totals *t)
{
	const uint64_t n = t->frames ? t->frames : 1;
	printf("SPU_CONVERT_%s frames=%u rgba_mismatched=%u planar_mismatched=%u spu_us_per_frame=%" PRIu64
	       " spu_busy_us_per_frame=%" PRIu64 " ppu_us_per_frame=%" PRIu64 " threads=%d\n",
	       what, t->frames, t->mismatched, t->planar_mismatched, t->spu_wall_us / n,
	       timebase ? t->spu_ticks_max * UINT64_C(1000000) / timebase / n : 0, t->ppu_us / n, SPU_YUV_THREADS);
}

/* ---- capture through hello-ppu-camera's loop ---- */
static int control(void *p, enum EyeStage stage)
{
	Camera *c = p;
	int rc;
	switch (stage) {
	case EYE_LOAD: rc = cellSysmoduleLoadModule(CELL_SYSMODULE_CAMERA); break;
	case EYE_INIT: rc = cellCameraInit(); break;
	case EYE_OPEN:
		if (cellCameraIsAttached(0) != 1) { rc = (int)CELL_CAMERA_ERROR_DEVICE_NOT_FOUND; break; }
		c->info.format = CELL_CAMERA_YUV422;
		c->info.resolution = CELL_CAMERA_VGA;
		c->info.framerate = 30;
		c->info.info_ver = CELL_CAMERA_INFO_VER;
		c->info.container = c->container;
		c->info.read_mode = CELL_CAMERA_READ_FUNCCALL;
		rc = cellCameraOpenEx(0, &c->info);
		if (!rc) c->open = 1;
		break;
	case EYE_START:
		if (c->info.format != CELL_CAMERA_YUV422 || c->info.width != WIDTH || c->info.height != HEIGHT ||
		    c->info.bytesize != FRAME_BYTES || !c->info.buffer) { rc = EYE_INVALID_FRAME; break; }
		rc = cellCameraStart(0); break;
	case EYE_STOP: rc = cellCameraStop(0); break;
	case EYE_CLOSE: rc = cellCameraClose(0); if (!rc) c->open = 0; break;
	case EYE_END: rc = cellCameraEnd(); break;
	case EYE_UNLOAD: rc = cellSysmoduleUnloadModule(CELL_SYSMODULE_CAMERA); break;
	default: rc = EYE_BAD_ARGUMENT; break;
	}
	if (rc) printf("SPU_CONVERT_CAMERA stage %d rc=0x%08x\n", (int)stage, (unsigned)rc);
	return rc;
}

static int read_frame(void *p, EyeFrame *frame)
{
	Camera *c = p;
	CellCameraReadEx read;
	memset(&read, 0, sizeof read);
	read.version = CELL_CAMERA_READ_VER;
	read.pbuf = c->info.buffer;
	const int rc = cellCameraReadEx(0, &read);
	if ((uint32_t)rc == CELL_CAMERA_ERROR_BUSY || (uint32_t)rc == CELL_CAMERA_ERROR_TIMEOUT) return 1;
	if (rc) return rc;
	if (!read.bytesread) return 1;
	if (read.bytesread != FRAME_BYTES) return EYE_INVALID_FRAME;
	frame->data = c->info.buffer;
	frame->bytes = read.bytesread;
	frame->number = read.frame;
	frame->timestamp = (uint64_t)read.timestamp;
	return 0;
}

static int present(void *p, const EyeFrame *frame)
{
	memcpy(yuv, frame->data, FRAME_BYTES);                       /* the SPUs read an aligned copy */
	const int rc = convert_and_check();
	if (rc) return rc;
	return eye_display_present(rgba, RGBA_BYTES, pump, p);
}

static uint64_t now(void *p) { (void)p; return now_us(); }
static void wait_frame(void *p) { (void)p; usleep(500); }

/* ---- the teardown core's view of lv2 ---- */
static int op_write_mb(void *p, unsigned i, uint32_t v) { (void)p; return sysSpuThreadWriteMb(spu.thread[i], v); }
static int op_wait_exiting(void *p) { (void)p; return spu_wait(SPU_YUV_EXITING); }
static int op_terminate(void *p) { (void)p; return sysSpuThreadGroupTerminate(spu.group, -1); }
static int op_join(void *p, uint32_t *cause, uint32_t *status) { (void)p; return sysSpuThreadGroupJoin(spu.group, cause, status); }
static int op_exit_status(void *p, unsigned i, int32_t *status) { (void)p; return sysSpuThreadGetExitStatus(spu.thread[i], status); }
static int op_destroy(void *p) { (void)p; return sysSpuThreadGroupDestroy(spu.group); }
static int op_image_close(void *p) { (void)p; return sysSpuImageClose(&spu.image); }

int main(void)
{
	Camera camera;
	memset(&camera, 0, sizeof camera);
	EyeStats stats;
	memset(&stats, 0, sizeof stats);
	int rc = 0, callback = 0, display = 0, container = 0, capture_rc = 0, capture_ran = 0;
	const char *stage = "allocate";

	yuv = memalign(128, FRAME_BYTES); rgba = memalign(128, RGBA_BYTES); ref = memalign(128, RGBA_BYTES);
	plane_y = memalign(128, PLANE_Y); plane_u = memalign(128, PLANE_UV); plane_v = memalign(128, PLANE_UV);
	if (!yuv || !rgba || !ref || !plane_y || !plane_u || !plane_v) { rc = -1; goto finish; }
	timebase = sys_time_get_timebase_frequency();
	stage = "register_callback";
	if ((rc = cellSysutilRegisterCallback(0, exit_callback, NULL))) goto finish;
	callback = 1;
	stage = "display_init";
	if ((rc = eye_display_init())) goto finish;
	display = 1;
	stage = "spu_start";
	if ((rc = spu_start())) goto finish;

	/* Generated frames first: every byte value, every clamp. */
	stage = "synthetic";
	totals = &synthetic;
	for (unsigned n = 0; n < SYNTHETIC_FRAMES; n++) {
		synthetic_frame(n);
		if ((rc = convert_and_check())) goto finish;
		if ((rc = eye_display_present(rgba, RGBA_BYTES, pump, NULL)) < 0) goto finish;
		rc = 0;
	}
	print_totals("SYNTHETIC", &synthetic);

	/* Then the camera, if there is one. */
	stage = "container";
	if ((rc = sys_memory_container_create(&camera.container, 2 * 1024 * 1024))) goto finish;
	container = 1;
	stage = "capture";
	totals = &camera_totals;
	EyeOps ops = { &camera, control, read_frame, present, pump, now, wait_frame };
	capture_rc = eye_capture_run(&ops, CAMERA_FRAMES, UINT64_C(30000000), &stats);
	capture_ran = 1;
	if (camera_totals.frames) print_totals("CAMERA", &camera_totals);
finish:;
	const CvOps ops_spu = { NULL, op_write_mb, op_wait_exiting, op_terminate, op_join, op_exit_status, op_destroy,
	                        op_image_close };
	const CvTeardown td = cv_teardown(&ops_spu, &owned);
	printf("SPU_CONVERT_CLEANUP failed_steps=0x%02x rc=0x%08x%s%s quiesced=%d retained=%d cause=%u status=%u\n", td.failed, (unsigned)td.rc,
	       td.why ? " " : "", td.why ? td.why : "", td.quiesced, td.retained, td.cause, td.status);
	if (container && !camera.open) {
		const int r = sys_memory_container_destroy(camera.container);
		if (r && !rc) { rc = r; stage = "container_destroy"; }
	}
	if (display) eye_display_end();
	if (callback) cellSysutilUnregisterCallback(0);
	/* Buffers the SPUs read or write are released only once no thread can run;
	 * otherwise they stay for the process teardown to reclaim. */
	free(ref);
	if (td.quiesced) { free(yuv); free(rgba); free(plane_y); free(plane_u); free(plane_v); }
	else puts("SPU_CONVERT_CLEANUP SPU shutdown not confirmed: worker buffers, group and image retained");

	if (rc) { printf("SPU_CONVERT_FAIL %s rc=0x%08x\n", stage, (unsigned)rc); return 1; }
	const CvTotals syn = { synthetic.frames, synthetic.mismatched, synthetic.planar_mismatched };
	const CvTotals cam = { camera_totals.frames, camera_totals.mismatched, camera_totals.planar_mismatched };
	const CvCapture cap = { capture_rc, stats.first_error, (int)stats.error_stage, stats.cleanup_failures, stats.displayed };
	const char *why = 0;
	switch (cv_verdict(0, &syn, SYNTHETIC_FRAMES, &cap, capture_ran, &cam, CAMERA_FRAMES, &td, (int)EYE_OPEN,
	                   (int)CELL_CAMERA_ERROR_DEVICE_NOT_FOUND, &why)) {
	case CV_OK: puts("SPU_CONVERT_OK"); return 0;
	case CV_QUIT: puts("SPU_CONVERT_QUIT"); return 0;
	case CV_NO_CAMERA: puts("SPU_CONVERT_NO_CAMERA generated frames verified; no camera attached"); return 0;
	default:
		printf("SPU_CONVERT_FAIL %s (capture rc=0x%08x stage=%d cleanup_failures=%u)\n", why ? why : "?",
		       (unsigned)capture_rc, (int)stats.error_stage, stats.cleanup_failures);
		return 1;
	}
}
