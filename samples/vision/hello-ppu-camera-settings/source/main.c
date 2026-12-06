/*
 * hello-ppu-camera-settings - the Eye's settings, live: the camera picture
 * with an on-screen panel listing each setting and the value the camera
 * reports for it, adjustable with the controller.
 *
 *   D-pad up/down   select a setting
 *   D-pad left/right change it (switches toggle; values step by 1, 8 with L1, 64 with R1;
 *                    held, a value keeps stepping after a short delay)
 *   START           exit
 *
 * Every change is SetAttribute followed by GetAttribute, and the panel shows
 * the value read back; a change the camera does not keep is counted.  At
 * startup each setting the camera accepts is round-tripped once (set to a
 * neighbouring value, read back, restored) and the result printed.  While an
 * auto mode is on (auto exposure, gain or white balance) the camera overrides
 * the matching manual values, and the panel marks them "(auto)".  The run
 * ends on START or the XMB; with no controller input it also ends after a
 * minute (SETTINGS_IDLE_US), so an unattended run finishes on its own.  Each
 * numeric setting's range is measured on the camera at startup (the largest
 * value it keeps), and the panel allows that full range.
 *
 * Capture, conversion and display are hello-ppu-camera's (eye_capture.c,
 * eye_yuv.c); the picture is scaled to the screen by the RSX transfer engine
 * (settings_display.c, a Display row picks native/fit/fill/stretch); the
 * panel font is libdbgfont's 8x9 atlas,
 * drawn into the picture on the PPU.
 *
 * Prints CAMERA_SETTINGS_OK, or CAMERA_SETTINGS_FAIL with the reason.
 */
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
#include <cell/pad.h>
#include <cell/sysmodule.h>
#include <cell/sysutil.h>
#include "eye_capture.h"
#include "settings_display.h"
#include "eye_yuv.h"

SYS_PROCESS_PARAM(1001, 0x100000);

enum { WIDTH = 640, HEIGHT = 480, FRAME_BYTES = WIDTH * HEIGHT * 2, RGBA_BYTES = WIDTH * HEIGHT * 4 };
#ifndef SETTINGS_IDLE_US
#define SETTINGS_IDLE_US UINT64_C(60000000)   /* the unattended limit, until the first controller input */
#endif

/* ---- the panel font: libdbgfont's 128x128 atlas, 8x9 glyphs for ' '..'\x7f' ---- */
static const uint8_t font_atlas[128 * 128] = {
#include "../../../../sdk/libdbgfont/src/dbgfont_atlas_data.h"
};
enum { GLYPH_W = 8, GLYPH_H = 9, LINE_H = 11 };

static void put_glyph(uint8_t *rgba, int x, int y, unsigned char c, const uint8_t color[3])
{
	if (c < 32 || c > 127) c = '?';
	const int ax = (c % 16) * GLYPH_W, ay = ((c / 16) - 2) * GLYPH_H + 1;
	for (int gy = 0; gy < GLYPH_H; gy++)
		for (int gx = 0; gx < GLYPH_W; gx++) {
			const unsigned a = font_atlas[(ay + gy) * 128 + ax + gx];
			const int px = x + gx, py = y + gy;
			if (!a || px < 0 || py < 0 || px >= WIDTH || py >= HEIGHT) continue;
			uint8_t *p = rgba + ((size_t)py * WIDTH + (size_t)px) * 4;
			for (int k = 0; k < 3; k++) p[k] = (uint8_t)((color[k] * a + p[k] * (255u - a)) / 255u);
		}
}

static void put_text(uint8_t *rgba, int x, int y, const char *s, const uint8_t color[3])
{
	for (; *s; s++, x += GLYPH_W + 1) put_glyph(rgba, x, y, (unsigned char)*s, color);
}

static void shade(uint8_t *rgba, int x0, int y0, int w, int h)
{
	for (int y = y0; y < y0 + h && y < HEIGHT; y++)
		for (int x = x0; x < x0 + w && x < WIDTH; x++) {
			uint8_t *p = rgba + ((size_t)y * WIDTH + (size_t)x) * 4;
			p[0] = (uint8_t)(p[0] / 3); p[1] = (uint8_t)(p[1] / 3); p[2] = (uint8_t)(p[2] / 3);
		}
}

/* ---- the settings ---- */
typedef struct Setting {
	const char *name;
	CellCameraAttribute attr;
	int arg;          /* which of the attribute's two values this row edits (0 or 1) */
	int toggle;       /* a switch: left/right flip it */
	int accepted;     /* GetAttribute succeeded */
	uint32_t v[2];    /* last values read back */
	uint32_t max;     /* largest value the camera keeps (measured at startup; 1 for switches) */
} Setting;

static Setting settings[] = {
	{ "Gain", CELL_CAMERA_GAIN, 0, 0, 0, { 0, 0 }, 0 },
	{ "Exposure", CELL_CAMERA_EXPOSURE, 0, 0, 0, { 0, 0 }, 0 },
	{ "Brightness", CELL_CAMERA_BRIGHTNESS, 0, 0, 0, { 0, 0 }, 0 },
	{ "Saturation", CELL_CAMERA_SATURATION, 0, 0, 0, { 0, 0 }, 0 },
	{ "Red gain", CELL_CAMERA_REDBLUEGAIN, 0, 0, 0, { 0, 0 }, 0 },
	{ "Blue gain", CELL_CAMERA_REDBLUEGAIN, 1, 0, 0, { 0, 0 }, 0 },
	{ "Green gain", CELL_CAMERA_GREENGAIN, 0, 0, 0, { 0, 0 }, 0 },
	{ "Gamma", CELL_CAMERA_GAMMA, 0, 0, 0, { 0, 0 }, 0 },
	{ "Auto exposure", CELL_CAMERA_AEC, 0, 1, 0, { 0, 0 }, 1 },
	{ "Auto gain", CELL_CAMERA_AGC, 0, 1, 0, { 0, 0 }, 1 },
	{ "Auto white bal", CELL_CAMERA_AWB, 0, 1, 0, { 0, 0 }, 1 },
	{ "Backlight comp", CELL_CAMERA_BACKLIGHTCOMP, 0, 1, 0, { 0, 0 }, 1 },
	{ "LED", CELL_CAMERA_LED, 0, 1, 0, { 0, 0 }, 1 },
	{ "Mirror", CELL_CAMERA_MIRRORFLAG, 0, 1, 0, { 0, 0 }, 1 },
};
enum { NSET = sizeof settings / sizeof settings[0] };
enum { ROW_AEC = 8, ROW_AGC = 9, ROW_AWB = 10 };

/* The auto mode that overrides a manual value while it is on, or -1. */
static int auto_row(int i)
{
	switch (i) {
	case 0: return ROW_AGC;                 /* Gain */
	case 1: return ROW_AEC;                 /* Exposure */
	case 4: case 5: case 6: return ROW_AWB; /* Red, blue, green gain */
	default: return -1;
	}
}

static int selected;                 /* 0..NSET-1 a setting, NSET the Display row */
static int display_mode = SD_FIT;
enum { ROWS = NSET + 1 };
static unsigned changes, mismatches;
static uint16_t held1, held2;
static int pad_ok, input_seen;
static uint64_t run_start_us;
_Static_assert(ATOMIC_INT_LOCK_FREE == 2, "exit flag requires lock-free atomics");
static atomic_uint quitting;

static void refresh(Setting *s)
{
	uint32_t a = 0, b = 0;
	s->accepted = cellCameraGetAttribute(0, s->attr, &a, &b) == 0;
	if (s->accepted) { s->v[0] = a; s->v[1] = b; }
}

static int set_value(Setting *s, uint32_t want)
{
	return cellCameraSetAttribute(0, s->attr, s->arg ? s->v[0] : want, s->arg ? want : s->v[1]);
}

/* Largest value the camera keeps for a numeric setting: probe 2^k - 1 up to
 * 65535, then search between the last kept and the first not kept probe.
 * "Kept" means GetAttribute reads back exactly the value set.  The caller
 * has turned the auto modes off; the original value is restored. */
static uint32_t measure_max(Setting *s)
{
	refresh(s);
	const uint32_t was0 = s->v[0], was1 = s->v[1];
	uint32_t lo = 0, hi = 0;
	for (int k = 1; k <= 16; k++) {
		const uint32_t v = (1u << k) - 1u;
		set_value(s, v);
		refresh(s);
		const int kept = s->accepted && s->v[s->arg] == v;
		s->v[0] = was0; s->v[1] = was1;
		if (kept) lo = v; else { hi = v; break; }
	}
	if (hi) {
		while (hi - lo > 1) {
			const uint32_t mid = lo + (hi - lo) / 2;
			set_value(s, mid);
			refresh(s);
			const int kept = s->accepted && s->v[s->arg] == mid;
			s->v[0] = was0; s->v[1] = was1;
			if (kept) lo = mid; else hi = mid;
		}
	}
	cellCameraSetAttribute(0, s->attr, was0, was1);
	refresh(s);
	return lo;
}

static int startup_check(void);
static int check_result;

static void measure_ranges(void)
{
	static const int autos[3] = { ROW_AEC, ROW_AGC, ROW_AWB };
	uint32_t was[3];
	for (int a = 0; a < 3; a++) {          /* auto modes off while measuring: they override the values */
		refresh(&settings[autos[a]]);
		was[a] = settings[autos[a]].v[0];
		cellCameraSetAttribute(0, settings[autos[a]].attr, 0, settings[autos[a]].v[1]);
	}
	for (int i = 0; i < NSET; i++) {
		Setting *s = &settings[i];
		if (s->toggle) continue;
		refresh(s);
		if (!s->accepted) continue;
		s->max = measure_max(s);
		printf("SETTINGS_RANGE %s: 0..%u (now %u)\n", s->name, s->max, s->v[s->arg]);
	}
	check_result = startup_check();     /* still with the auto modes off: they move the values they control */
	for (int a = 0; a < 3; a++) {
		refresh(&settings[autos[a]]);
		cellCameraSetAttribute(0, settings[autos[a]].attr, was[a], settings[autos[a]].v[1]);
		refresh(&settings[autos[a]]);
	}
}

static void change(Setting *s, int dir, int step)
{
	refresh(s);
	if (!s->accepted) return;
	uint32_t want = s->v[s->arg];
	if (s->toggle) want = !want;
	else {
		int64_t n = (int64_t)want + (int64_t)dir * step;
		want = (uint32_t)(n < 0 ? 0 : n > (int64_t)s->max ? s->max : n);
	}
	int rc = set_value(s, want);
	refresh(s);
	++changes;
	const int kept = rc == 0 && s->accepted && s->v[s->arg] == want;
	if (!kept) ++mismatches;
	printf("SETTINGS_CHANGE %s -> %u: set rc=0x%08x read %u%s\n", s->name, want, (unsigned)rc, s->v[s->arg],
	       kept ? "" : " (not kept)");
}

/* Once at startup: each accepted setting set to a neighbouring value, read
 * back, restored.  Returns the number that did not round-trip. */
static int startup_check(void)
{
	int accepted = 0, bad = 0;
	for (int i = 0; i < NSET; i++) {
		Setting *s = &settings[i];
		refresh(s);
		if (!s->accepted) { printf("SETTINGS_CHECK %s: not accepted\n", s->name); continue; }
		++accepted;
		const uint32_t was0 = s->v[0], was1 = s->v[1], cur = s->v[s->arg];
		const uint32_t want = s->toggle ? !cur : (cur > 0 ? cur - 1 : cur + 1);
		int set = cellCameraSetAttribute(0, s->attr, s->arg ? was0 : want, s->arg ? want : was1);
		refresh(s);
		const int ok = set == 0 && s->accepted && s->v[s->arg] == want;
		int back = cellCameraSetAttribute(0, s->attr, was0, was1);
		refresh(s);
		printf("SETTINGS_CHECK %s: %u -> %u %s, restored rc=0x%08x\n", s->name, cur, want, ok ? "kept" : "NOT KEPT",
		       (unsigned)back);
		bad += !ok || back != 0;
	}
	printf("SETTINGS_CHECK accepted %d of %d, %d did not round-trip\n", accepted, NSET, bad);
	return accepted == 0 ? -1 : bad;
}

static void poll_pad(void)
{
	if (!pad_ok) return;
	CellPadData d;
	memset(&d, 0, sizeof d);
	/* len 0 means no change since the last call: the same buttons are still
	 * held (needed for the hold-to-repeat below). */
	if (cellPadGetData(0, &d) != 0 || d.len < 0) return;
	const uint16_t b1 = d.len ? d.button[CELL_PAD_BTN_OFFSET_DIGITAL1] : held1;
	const uint16_t b2 = d.len ? d.button[CELL_PAD_BTN_OFFSET_DIGITAL2] : held2;
	const uint16_t press1 = (uint16_t)(b1 & ~held1), press2 = (uint16_t)(b2 & ~held2);
	held1 = b1; held2 = b2;
	if ((press1 || press2) && !input_seen) {
		input_seen = 1;
		puts("SETTINGS_INPUT controller input: no time limit now (START or the XMB exits)");
	}
	const int step = (b2 & CELL_PAD_CTRL_R1) ? 64 : (b2 & CELL_PAD_CTRL_L1) ? 8 : 1;
	if (press1 & CELL_PAD_CTRL_UP) selected = (selected + ROWS - 1) % ROWS;
	if (press1 & CELL_PAD_CTRL_DOWN) selected = (selected + 1) % ROWS;
	if (selected == NSET) {               /* the Display row: left/right cycle the mode, no repeat */
		if (press1 & CELL_PAD_CTRL_LEFT) display_mode = (display_mode + SD_MODES - 1) % SD_MODES;
		if (press1 & CELL_PAD_CTRL_RIGHT) display_mode = (display_mode + 1) % SD_MODES;
		if (press1 & (CELL_PAD_CTRL_LEFT | CELL_PAD_CTRL_RIGHT)) printf("SETTINGS_DISPLAY_MODE %s\n", sd_mode_name(display_mode));
		if (press1 & CELL_PAD_CTRL_START) atomic_store_explicit(&quitting, 1, memory_order_release);
		return;
	}
	/* Left/right: a press steps once; held, it repeats after REPEAT_DELAY polls
	 * (about 0.4 s at 30 fps), then every REPEAT_EVERY polls.  Switches do not
	 * repeat: a held toggle would flicker. */
	enum { REPEAT_DELAY = 12, REPEAT_EVERY = 2 };
	static unsigned held_polls;
	const int dir = (b1 & CELL_PAD_CTRL_LEFT) ? -1 : (b1 & CELL_PAD_CTRL_RIGHT) ? +1 : 0;
	if (press1 & (CELL_PAD_CTRL_LEFT | CELL_PAD_CTRL_RIGHT)) {
		held_polls = 0;
		change(&settings[selected], (press1 & CELL_PAD_CTRL_LEFT) ? -1 : +1, step);
	} else if (dir && !settings[selected].toggle) {
		++held_polls;
		if (held_polls >= REPEAT_DELAY && (held_polls - REPEAT_DELAY) % REPEAT_EVERY == 0)
			change(&settings[selected], dir, step);
	} else {
		held_polls = 0;
	}
	if (press1 & CELL_PAD_CTRL_START) atomic_store_explicit(&quitting, 1, memory_order_release);
}

static void draw_panel(uint8_t *rgba)
{
	static const uint8_t white[3] = { 235, 235, 235 }, yellow[3] = { 255, 220, 40 }, grey[3] = { 130, 130, 130 };
	const int x0 = 8, y0 = 8, w = 340, h = (ROWS + 3) * LINE_H + 8;
	shade(rgba, x0, y0, w, h);
	put_text(rgba, x0 + 6, y0 + 4, "Eye settings", white);
	char line[48];
	for (int i = 0; i < NSET; i++) {
		const Setting *s = &settings[i];
		if (!s->accepted) snprintf(line, sizeof line, "%c %-15s   n/a", i == selected ? '>' : ' ', s->name);
		else if (s->toggle) snprintf(line, sizeof line, "%c %-15s %5s", i == selected ? '>' : ' ', s->name, s->v[s->arg] ? "on" : "off");
		else {
			const int a = auto_row(i);
			const int overridden = a >= 0 && settings[a].accepted && settings[a].v[0];
			snprintf(line, sizeof line, "%c %-15s %5u/%-5u%s", i == selected ? '>' : ' ', s->name, s->v[s->arg],
			         s->max, overridden ? " (auto)" : "");
		}
		put_text(rgba, x0 + 6, y0 + 4 + (i + 1) * LINE_H, line, i == selected ? yellow : s->accepted ? white : grey);
	}
	snprintf(line, sizeof line, "%c %-15s %s", selected == NSET ? '>' : ' ', "Display", sd_mode_name(display_mode));
	put_text(rgba, x0 + 6, y0 + 4 + (NSET + 1) * LINE_H, line, selected == NSET ? yellow : white);
	put_text(rgba, x0 + 6, y0 + 4 + (ROWS + 1) * LINE_H + 3, "Up/Down select  Left/Right change", grey);
	put_text(rgba, x0 + 6, y0 + 4 + (ROWS + 2) * LINE_H + 3, input_seen ? "L1 x8  R1 x64  START = exit" : "L1 x8  R1 x64  START = exit  (1 min)", grey);
}

/* ---- capture plumbing (as hello-ppu-camera) ---- */
typedef struct Camera {
	CellCameraInfoEx info;
	sys_memory_container_t container;
	uint8_t *rgba;
	int open;
} Camera;
static int check_result = -2;
static unsigned frames_drawn;

static void exit_callback(uint64_t status, uint64_t param, void *data)
{
	(void)param; (void)data;
	if (status == CELL_SYSUTIL_REQUEST_EXITGAME) atomic_store_explicit(&quitting, 1, memory_order_release);
}

static int pump(void *p)
{
	(void)p;
	int rc = cellSysutilCheckCallback();
	if (rc) return rc;
	if (atomic_load_explicit(&quitting, memory_order_acquire)) return 1;
	/* Unattended: a minute, until the first controller input; then no limit. */
	if (!input_seen && run_start_us && (uint64_t)sys_time_get_system_time() - run_start_us >= SETTINGS_IDLE_US) {
		static int said;
		if (!said++) puts("SETTINGS_IDLE no controller input for a minute: exiting");
		return 1;
	}
	return 0;
}

static int control(void *p, enum EyeStage stage)
{
	Camera *camera = p;
	int rc;
	switch (stage) {
	case EYE_LOAD: rc = cellSysmoduleLoadModule(CELL_SYSMODULE_CAMERA); break;
	case EYE_INIT: rc = cellCameraInit(); break;
	case EYE_OPEN:
		if (cellCameraIsAttached(0) != 1) { rc = (int)CELL_CAMERA_ERROR_DEVICE_NOT_FOUND; break; }
		camera->info.format = CELL_CAMERA_YUV422;
		camera->info.resolution = CELL_CAMERA_VGA;
		camera->info.framerate = 30;
		camera->info.info_ver = CELL_CAMERA_INFO_VER;
		camera->info.container = camera->container;
		camera->info.read_mode = CELL_CAMERA_READ_FUNCCALL;
		rc = cellCameraOpenEx(0, &camera->info);
		if (!rc) camera->open = 1;
		break;
	case EYE_START:
		if (camera->info.format != CELL_CAMERA_YUV422 || camera->info.width != WIDTH || camera->info.height != HEIGHT ||
		    camera->info.bytesize != FRAME_BYTES || !camera->info.buffer) { rc = EYE_INVALID_FRAME; break; }
		measure_ranges();
		run_start_us = (uint64_t)sys_time_get_system_time();
		rc = cellCameraStart(0);
		break;
	case EYE_STOP: rc = cellCameraStop(0); break;
	case EYE_CLOSE:
		rc = cellCameraClose(0);
		if (!rc) camera->open = 0;
		break;
	case EYE_END: rc = cellCameraEnd(); break;
	case EYE_UNLOAD: rc = cellSysmoduleUnloadModule(CELL_SYSMODULE_CAMERA); break;
	default: rc = EYE_BAD_ARGUMENT; break;
	}
	printf("SETTINGS_STAGE %d rc=0x%08x\n", (int)stage, (unsigned)rc);
	return rc;
}

static int read_frame(void *p, EyeFrame *frame)
{
	Camera *camera = p;
	CellCameraReadEx read = { 0 };
	read.version = CELL_CAMERA_READ_VER;
	read.pbuf = camera->info.buffer;
	int rc = cellCameraReadEx(0, &read);
	if ((uint32_t)rc == CELL_CAMERA_ERROR_BUSY || (uint32_t)rc == CELL_CAMERA_ERROR_TIMEOUT) return 1;
	if (rc) return rc;
	if (!read.bytesread) return 1;
	if (read.bytesread != FRAME_BYTES) return EYE_INVALID_FRAME;
	frame->data = camera->info.buffer;
	frame->bytes = read.bytesread;
	frame->number = read.frame;
	frame->timestamp = (uint64_t)read.timestamp;
	return 0;
}

static int present(void *p, const EyeFrame *frame)
{
	Camera *camera = p;
	if (eye_yuv422_rgba(frame->data, frame->bytes, WIDTH * 2, camera->rgba, RGBA_BYTES, WIDTH * 4, WIDTH, HEIGHT))
		return EYE_INVALID_FRAME;
	poll_pad();
	if (++frames_drawn % 60 == 0)                     /* show the camera's own changes (auto modes) */
		for (int i = 0; i < NSET; i++) refresh(&settings[i]);
	draw_panel(camera->rgba);
	return sd_present(camera->rgba, RGBA_BYTES, display_mode, pump, p);
}

/* No camera attached (RPCS3): still exercise the display path - a generated
 * test pattern with the panel, 20 frames in each display mode.  Returns the
 * number of modes that presented every frame. */
static int display_test(uint8_t *rgba)
{
	int modes_ok = 0;
	for (int m = 0; m < SD_MODES; m++) {
		int ok = 1;
		for (int f = 0; f < 20 && ok; f++) {
			for (int y = 0; y < HEIGHT; y++)
				for (int x = 0; x < WIDTH; x++) {
					uint8_t *px = rgba + ((size_t)y * WIDTH + (size_t)x) * 4;
					px[0] = (uint8_t)(x * 255 / (WIDTH - 1));
					px[1] = (uint8_t)(y * 255 / (HEIGHT - 1));
					px[2] = (uint8_t)(((x / 40) ^ (y / 40)) & 1 ? 200 : 40);
					px[3] = 255;
				}
			display_mode = m;
			selected = NSET;
			draw_panel(rgba);
			ok = sd_present(rgba, RGBA_BYTES, m, pump, NULL) == 0;
		}
		printf("SETTINGS_DISPLAY_TEST %s: %s\n", sd_mode_name(m), ok ? "presented 20 frames" : "FAILED");
		modes_ok += ok;
	}
	return modes_ok;
}

static uint64_t now(void *p) { (void)p; return (uint64_t)sys_time_get_system_time(); }
static void wait_frame(void *p) { (void)p; usleep(500); }

int main(void)
{
	Camera camera = { 0 };
	EyeStats stats = { 0 };
	int rc = 0, callback_owned = 0, container_owned = 0, display_modes_ok = -1;
	camera.rgba = malloc(RGBA_BYTES);
	if (!camera.rgba) { puts("CAMERA_SETTINGS_FAIL allocate"); return 1; }
	if ((rc = sys_memory_container_create(&camera.container, 2 * 1024 * 1024)) != 0) goto finish;
	container_owned = 1;
	if ((rc = cellSysutilRegisterCallback(0, exit_callback, NULL)) != 0) goto finish;
	callback_owned = 1;
	pad_ok = cellPadInit(1) == 0;
	printf("SETTINGS_PAD %s\n", pad_ok ? "ready" : "unavailable");
	if ((rc = sd_init()) != 0) goto finish;
	EyeOps ops = { &camera, control, read_frame, present, pump, now, wait_frame };
	/* No frame or time limit of its own: the run ends through pump (START, the
	 * XMB, or the unattended minute), which eye_capture_run reports as 1. */
	rc = eye_capture_run(&ops, 0xFFFFFFFFu, UINT64_C(0x7FFFFFFFFFFFFFFF), &stats);
finish:
	if (rc == (int)CELL_CAMERA_ERROR_DEVICE_NOT_FOUND && camera.rgba) display_modes_ok = display_test(camera.rgba);
	sd_end();
	if (pad_ok) cellPadEnd();
	if (callback_owned) cellSysutilUnregisterCallback(0);
	if (container_owned && !camera.open) sys_memory_container_destroy(camera.container);
	free(camera.rgba);
	printf("SETTINGS_SUMMARY frames=%u fresh=%u changes=%u not_kept=%u startup_check=%d rc=0x%08x\n", frames_drawn,
	       stats.fresh, changes, mismatches, check_result, (unsigned)rc);
	if (display_modes_ok >= 0) {
		printf("CAMERA_SETTINGS_NO_CAMERA display test %d of %d modes\n", display_modes_ok, (int)SD_MODES);
		return display_modes_ok == SD_MODES ? 0 : 1;
	}
	if (rc < 0) { printf("CAMERA_SETTINGS_FAIL capture rc=0x%08x\n", (unsigned)rc); return 1; }
	if (check_result != 0) { printf("CAMERA_SETTINGS_FAIL startup check %d\n", check_result); return 1; }
	if (mismatches) { printf("CAMERA_SETTINGS_FAIL %u change(s) not kept\n", mismatches); return 1; }
	puts("CAMERA_SETTINGS_OK");
	return 0;
}
