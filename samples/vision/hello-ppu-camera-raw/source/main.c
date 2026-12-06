/* hello-ppu-camera-raw - the PlayStation Eye's RAW8 (Bayer) format.
 *
 * libcamera documents RAW8 for the Eye but not its Bayer order, so the
 * sample measures it:
 *   1. one YUV422 VGA frame is captured and converted to RGBA (the YUV picture);
 *   2. the camera is reopened in RAW8 VGA at 60 fps and one frame is taken;
 *   3. the RAW frame is demosaiced in each of the four orders (RGGB, GRBG,
 *      GBRG, BGGR) and each is scored by the normalised cross-correlation of
 *      its R, G and B channels with the YUV picture (bayer.c);
 *   4. the best order is used to show 300 live RAW frames, demosaiced on the
 *      PPU, with the frame rate and the demosaic time measured.
 *
 * With no camera attached (RPCS3) the pattern finder is still checked: a
 * generated picture is mosaicked in each order and must be recovered.
 *
 * Prints CAMERA_RAW_OK, CAMERA_RAW_NO_CAMERA, CAMERA_RAW_QUIT, or
 * CAMERA_RAW_FAIL with the reason.  Display and the YUV conversion are
 * hello-ppu-camera's (eye_display.c, eye_yuv.c). */
#include <inttypes.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/memory.h>
#include <sys/process.h>
#include <sys/sys_time.h>
#include <cell/camera.h>
#include <cell/sysmodule.h>
#include <cell/sysutil.h>
#include "eye_display.h"
#include "eye_yuv.h"
#include "bayer.h"
#ifdef CAMERA_RAW_DUMP
#include <cell/cell_fs.h>
/* Diagnostic build only (-DCAMERA_RAW_DUMP=ON): keep the frames for analysis
 * on a PC (fetched over FTP from /dev_hdd0/tmp). */
static void dump(const char *path, const void *data, uint64_t bytes)
{
	int fd = -1;
	uint64_t written = 0;
	int rc = cellFsOpen(path, CELL_FS_O_WRONLY | CELL_FS_O_CREAT | CELL_FS_O_TRUNC, &fd, NULL, 0);
	if (!rc) { rc = cellFsWrite(fd, data, bytes, &written); cellFsClose(fd); }
	printf("CAMERA_RAW_DUMP %s rc=0x%08x bytes=%llu\n", path, (unsigned)rc, (unsigned long long)written);
}
#endif

SYS_PROCESS_PARAM(1001, 0x100000);

enum { W = 640, H = 480, YUV_BYTES = W * H * 2, RAW_BYTES = W * H, RGBA_BYTES = W * H * 4, LIVE_FRAMES = 300 };
#define FRAME_WAIT_US UINT64_C(3000000)
#define MIN_SCORE 1500        /* channel score of 3000: the frames line up and the green sites are placed */
#define MIN_MARGIN 100        /* best over second best, channel + colour-difference score */
#define MIN_SPREAD 8          /* R - B spread of the YUV picture: enough colour to tell red from blue */

_Static_assert(ATOMIC_INT_LOCK_FREE == 2, "exit flag requires lock-free atomics");
static atomic_uint quitting;
static uint8_t *ref, *rgba, *scratch, *raw_copy;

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

typedef struct Session {
	CellCameraInfoEx info;
	sys_memory_container_t container;
	int container_owned, open, started;
} Session;

static int session_open(Session *s, CellCameraFormat format, int fps)
{
	memset(s, 0, sizeof *s);
	s->info.format = format;
	s->info.resolution = CELL_CAMERA_VGA;
	s->info.framerate = fps;
	s->info.info_ver = CELL_CAMERA_INFO_VER;
	s->info.read_mode = CELL_CAMERA_READ_FUNCCALL;
	const int size = cellCameraGetBufferSize(0, &s->info);
	if (size < 0) return size;
	int rc = sys_memory_container_create(&s->container, ((size_t)size + 0xFFFFF) & ~(size_t)0xFFFFF);
	if (rc) return rc;
	s->container_owned = 1;
	s->info.container = s->container;
	if ((rc = cellCameraOpenEx(0, &s->info))) return rc;
	s->open = 1;
	printf("CAMERA_RAW_OPEN format=%d -> %d %dx%d fps=%d bytes=%d\n", (int)format, (int)s->info.format, s->info.width,
	       s->info.height, s->info.framerate, s->info.bytesize);
	if ((rc = cellCameraStart(0))) return rc;
	s->started = 1;
	return 0;
}

/* Stop, close and release; the first failure. */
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

/* The next non-empty frame of exactly `bytes`; 0, 1 on an exit request, or an error. */
static int next_frame(Session *s, uint32_t bytes, uint32_t *number)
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
		if (!rc && read.bytesread == bytes && read.frame != *number) { *number = read.frame; return 0; }
		if (!rc && read.bytesread && read.bytesread != bytes) {
			printf("CAMERA_RAW_FAIL frame of %u bytes, expected %u\n", read.bytesread, bytes);
			return -1;
		}
		if (now_us() - t0 > FRAME_WAIT_US) { puts("CAMERA_RAW_FAIL no frame within 3 s"); return -1; }
		usleep(1000);
	}
}

/* Without a camera: every order must be recovered from a generated picture. */
static int self_check(void)
{
	for (unsigned y = 0; y < H; y++)
		for (unsigned x = 0; x < W; x++) {
			uint8_t *p = ref + ((size_t)y * W + x) * 4;
			p[0] = (uint8_t)(x * 255 / (W - 1)); p[1] = (uint8_t)(y * 255 / (H - 1));
			p[2] = (uint8_t)((((x / 32) ^ (y / 32)) & 1) ? 220 : 30); p[3] = 255;
		}
	int ok = 0;
	for (int p = 0; p < BAYER_PATTERNS; p++) {
		int score[BAYER_PATTERNS], chroma[BAYER_PATTERNS];
		bayer_mosaic(ref, W, H, (enum BayerPattern)p, raw_copy);
		const int found = bayer_find(raw_copy, ref, W, H, 4, scratch, score, chroma);
		printf("CAMERA_RAW_SELF_CHECK mosaic %s -> found %s scores %d/%d/%d/%d\n", bayer_name((enum BayerPattern)p),
		       bayer_name((enum BayerPattern)found), score[0], score[1], score[2], score[3]);
		ok += found == p;
	}
	return ok == BAYER_PATTERNS ? 0 : -1;
}

int main(void)
{
	int measured = 0;
	int rc = 0, callback = 0, display = 0, module = 0, init = 0, quit = 0, no_camera = 0, pattern = -1;
	BayerDecision decision;
	memset(&decision, 0, sizeof decision);
	decision.verdict = BAYER_ERROR;
	unsigned shown = 0;
	uint64_t demosaic_us = 0, live_us = 0;
	const char *stage = "allocate";
	Session s;
	memset(&s, 0, sizeof s);

	ref = malloc(RGBA_BYTES); rgba = malloc(RGBA_BYTES); scratch = malloc(RGBA_BYTES); raw_copy = malloc(RAW_BYTES);
	if (!ref || !rgba || !scratch || !raw_copy) { rc = -1; goto finish; }
	stage = "register_callback";
	if ((rc = cellSysutilRegisterCallback(0, exit_callback, NULL))) goto finish;
	callback = 1;
	stage = "display_init";
	if ((rc = eye_display_init())) goto finish;
	display = 1;
	stage = "self_check";
	if ((rc = self_check())) goto finish;
	stage = "load_module";
	if ((rc = cellSysmoduleLoadModule(CELL_SYSMODULE_CAMERA))) goto finish;
	module = 1;
	stage = "init";
	if ((rc = cellCameraInit())) goto finish;
	init = 1;
	if (cellCameraIsAttached(0) != 1) { no_camera = 1; goto finish; }
	CellCameraType type = CELL_CAMERA_TYPE_UNKNOWN;
	cellCameraGetType(0, &type);
	printf("CAMERA_RAW_TYPE %d%s\n", (int)type, type == CELL_CAMERA_EYETOY2 ? " (PlayStation Eye)" : "");

	/* 0. Does the Eye give JPEG frames?  libcamera lists only RAW8 and YUV422
	 * for it; record what an open with CELL_CAMERA_JPG actually does. */
	{
		static const struct { CellCameraResolution res; int fps; const char *name; } jp[2] = {
			{ CELL_CAMERA_VGA, 30, "VGA/30" }, { CELL_CAMERA_QVGA, 30, "QVGA/30" } };
		for (int i = 0; i < 2; i++) {
			CellCameraInfoEx info;
			memset(&info, 0, sizeof info);
			info.format = CELL_CAMERA_JPG;
			info.resolution = jp[i].res;
			info.framerate = jp[i].fps;
			info.info_ver = CELL_CAMERA_INFO_VER;
			info.read_mode = CELL_CAMERA_READ_FUNCCALL;
			const int size = cellCameraGetBufferSize(0, &info);
			int open_rc = 1;
			sys_memory_container_t c = 0;
			if (size > 0 && sys_memory_container_create(&c, ((size_t)size + 0xFFFFF) & ~(size_t)0xFFFFF) == 0) {
				info.container = c;
				open_rc = cellCameraOpenEx(0, &info);
				if (open_rc == 0) {
					printf("CAMERA_RAW_JPG_PROBE %s OPENED: returned format=%d %dx%d fps=%d bytes=%d\n", jp[i].name,
					       (int)info.format, info.width, info.height, info.framerate, info.bytesize);
					if ((rc = cellCameraClose(0))) { stage = "jpg_probe_close"; goto finish; }   /* container stays the camera's */
				}
				if ((rc = sys_memory_container_destroy(c))) { stage = "jpg_probe_container"; goto finish; }
			}
			printf("CAMERA_RAW_JPG_PROBE %s buffer_size=0x%08x open=0x%08x%s\n", jp[i].name, (unsigned)size, (unsigned)open_rc,
			       open_rc == 0 ? " (accepted)" : size < 0 || open_rc != 1 ? " (refused)" : " (not attempted)");
		}
	}

	/* 1. The YUV picture. */
	stage = "yuv_open";
	if ((rc = session_open(&s, CELL_CAMERA_YUV422, 30))) goto finish;
	uint32_t number = UINT32_MAX;
	stage = "yuv_frame";
	for (int skip = 0; skip < 10 && !rc; skip++) rc = next_frame(&s, YUV_BYTES, &number);   /* let exposure settle */
	if (rc == 1) { quit = 1; rc = 0; }
	if (rc || quit) goto finish;
#ifdef CAMERA_RAW_DUMP
	dump("/dev_hdd0/tmp/camraw_yuv422.bin", s.info.buffer, YUV_BYTES);
#endif
	if ((rc = eye_yuv422_rgba(s.info.buffer, YUV_BYTES, W * 2, ref, RGBA_BYTES, W * 4, W, H))) goto finish;
	stage = "yuv_close";
	if ((rc = session_close(&s))) goto finish;

	/* 2. RAW8 at 60 fps, and 3. the pattern. */
	stage = "raw_open";
	if ((rc = session_open(&s, CELL_CAMERA_RAW8, 60))) goto finish;
	stage = "raw_frame";
	number = UINT32_MAX;
	for (int skip = 0; skip < 10 && !rc; skip++) rc = next_frame(&s, RAW_BYTES, &number);
	if (rc == 1) { quit = 1; rc = 0; }
	if (rc || quit) goto finish;
	memcpy(raw_copy, s.info.buffer, RAW_BYTES);
#ifdef CAMERA_RAW_DUMP
	dump("/dev_hdd0/tmp/camraw_raw8.bin", raw_copy, RAW_BYTES);
#endif
	/* The decision over all four orientations of the YUV picture (bayer.c). */
	decision = bayer_decide(raw_copy, ref, W, H, 4, MIN_SCORE, MIN_SPREAD, MIN_MARGIN, rgba, scratch);
	measured = 1;
	for (int o = 0; o < 4; o++)
		printf("CAMERA_RAW_ORIENTATION %s channel RGGB=%d GRBG=%d GBRG=%d BGGR=%d colour-difference RGGB=%d GRBG=%d GBRG=%d BGGR=%d\n",
		       bayer_orientation_name(o), decision.score[o][0], decision.score[o][1], decision.score[o][2], decision.score[o][3],
		       decision.chroma[o][0], decision.chroma[o][1], decision.chroma[o][2], decision.chroma[o][3]);
	printf("CAMERA_RAW_PATTERN best=%s orientation=%s margin=%d colour_spread=%d\n",
	       bayer_name((enum BayerPattern)decision.pattern), bayer_orientation_name(decision.orientation), decision.margin,
	       decision.spread);
	if (decision.verdict != BAYER_DECIDED) goto finish;      /* reported below; no live view without an order */
	pattern = decision.pattern;

	/* 4. Live RAW frames in that order. */
	stage = "live";
	const uint64_t t0 = now_us();
	while (shown < LIVE_FRAMES) {
		if ((rc = next_frame(&s, RAW_BYTES, &number))) { if (rc == 1) { quit = 1; rc = 0; } break; }
		const uint64_t d0 = now_us();
		if ((rc = bayer_rgba(s.info.buffer, W, H, (enum BayerPattern)pattern, rgba))) break;
		demosaic_us += now_us() - d0;
		if ((rc = eye_display_present(rgba, RGBA_BYTES, pump, NULL)) < 0) break;
		rc = 0;
		++shown;
	}
	live_us = now_us() - t0;
finish:
	{
		const int r = session_close(&s);
		if (r && !rc) { rc = r; stage = "close"; }
	}
	if (init) { const int r = cellCameraEnd(); if (r && !rc) { rc = r; stage = "end"; } }
	if (module) { const int r = cellSysmoduleUnloadModule(CELL_SYSMODULE_CAMERA); if (r && !rc) { rc = r; stage = "unload"; } }
	if (display) eye_display_end();
	if (callback) cellSysutilUnregisterCallback(0);
	free(ref); free(rgba); free(scratch); free(raw_copy);

	if (shown)
		printf("CAMERA_RAW_LIVE shown=%u fps_milli=%" PRIu64 " demosaic_us_per_frame=%" PRIu64 "\n", shown,
		       live_us ? (uint64_t)shown * UINT64_C(1000000000) / live_us : 0, demosaic_us / shown);
	const char *why = 0;
	switch (camera_raw_verdict(rc, measured, &decision, quit, no_camera, shown, LIVE_FRAMES, &why)) {
	case CAMERA_RAW_V_OK: printf("CAMERA_RAW_OK Bayer order %s\n", bayer_name((enum BayerPattern)decision.pattern)); return 0;
	case CAMERA_RAW_V_QUIT: puts("CAMERA_RAW_QUIT"); return 0;
	case CAMERA_RAW_V_NO_CAMERA: puts("CAMERA_RAW_NO_CAMERA pattern finder self-check passed; no camera attached"); return 0;
	default: break;
	}
	if (rc) printf("CAMERA_RAW_FAIL %s rc=0x%08x\n", stage, (unsigned)rc);
	else if (measured && decision.verdict == BAYER_TOO_GREY)
		printf("CAMERA_RAW_FAIL the scene is too grey to tell red from blue (colour spread %d, need %d): light it or put something colourful in view\n",
		       decision.spread, MIN_SPREAD);
	else if (measured && decision.verdict == BAYER_NOT_ALIGNED)
		printf("CAMERA_RAW_FAIL the RAW and YUV frames do not line up (channel %d, need %d): light the scene and keep it still\n",
		       decision.pattern >= 0 ? decision.score[decision.orientation][decision.pattern] : 0, MIN_SCORE);
	else if (measured && decision.verdict == BAYER_AMBIGUOUS)
		printf("CAMERA_RAW_FAIL ambiguous Bayer order: %s leads the next order by only %d (need %d)\n",
		       bayer_name((enum BayerPattern)decision.pattern), decision.margin, MIN_MARGIN);
	else printf("CAMERA_RAW_FAIL %s\n", why ? why : "?");
	return 1;
}
