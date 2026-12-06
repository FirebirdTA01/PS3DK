/* Display for hello-ppu-camera-settings: the 640x480 picture scaled onto the
 * screen by the RSX scaled image transfer, in one of four modes.
 *
 * The PPU converts each RGBA frame to big-endian X8R8G8B8 in a staging buffer
 * in IO-mapped main memory; the transfer engine (cellGcmSetTransferScaleMode
 * MAIN_TO_LOCAL + cellGcmSetTransferScaleSurface, SRCCOPY) copies it into the
 * back display buffer at the mode's size, then the buffer is flipped.  A
 * present waits for its flip, so the next frame's staging write can never
 * race the previous copy.  When the mode changes both display buffers are
 * cleared, so a smaller picture never leaves stale borders. */
#include "settings_display.h"
#include "eye_yuv.h"
#include <cell/gcm.h>
#include <sysutil/video.h>
#include <sys/sys_time.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "../../../gcm/common/gcm_host_buffer.h"

enum { WIDTH = 640, HEIGHT = 480, FIFO_BYTES = 1 << 20, HOST_BYTES = 4 << 20, STAGING_AT = 2 << 20 };
_Static_assert(ATOMIC_INT_LOCK_FREE == 2, "flip callback requires lock-free atomics");
static atomic_uint flips;
static uint8_t *pixels[2], *staging;
static uint32_t pixel_offset[2], staging_offset, pitch, display_width, display_height;
static unsigned current = 1;
static int ready, cleared_for[2] = { -1, -1 };

static const char *const names[SD_MODES] = { "Native 640x480", "Fit 4:3", "Fill (zoom)", "Stretch" };
const char *sd_mode_name(int mode) { return mode >= 0 && mode < SD_MODES ? names[mode] : "?"; }

static void flipped(uint32_t head)
{
	(void)head;
	atomic_fetch_add_explicit(&flips, 1, memory_order_release);
}

int sd_init(void)
{
	sys_addr_t host = 0;
	int rc = gcm_host_buffer_alloc(HOST_BYTES, &host);
	if (rc) return rc;
	rc = cellGcmInit(FIFO_BYTES, HOST_BYTES, (void *)(uintptr_t)host);
	if (rc) return rc;
	videoState state;
	videoResolution resolution;
	videoConfiguration video = { 0 };
	if ((rc = videoGetState(0, 0, &state))) return rc;
	if (state.state != 0) return -1;
	if ((rc = videoGetResolution(state.displayMode.resolution, &resolution))) return rc;
	display_width = resolution.width;
	display_height = resolution.height;
	if (display_width < WIDTH || display_height < HEIGHT || display_width > 4096 || display_height > 4096) return -1;
	pitch = (display_width * 4 + 63) & ~63u;
	video.resolution = state.displayMode.resolution;
	video.format = VIDEO_BUFFER_FORMAT_XRGB;
	video.aspect = state.displayMode.aspect;
	video.pitch = pitch;
	if ((rc = videoConfigure(0, &video, NULL, 0))) return rc;
	CellGcmConfig config;
	cellGcmGetConfiguration(&config);
	const size_t size = (size_t)pitch * display_height;
	if (!config.localAddress || (uint64_t)size * 2 > config.localSize) return -1;
	for (unsigned n = 0; n < 2; ++n) {
		pixels[n] = (uint8_t *)config.localAddress + n * size;
		if ((rc = cellGcmAddressToOffset(pixels[n], &pixel_offset[n]))) return rc;
		if ((rc = cellGcmSetDisplayBuffer((uint8_t)n, pixel_offset[n], pitch, display_width, display_height))) return rc;
	}
	staging = (uint8_t *)(uintptr_t)host + STAGING_AT;          /* past the FIFO, 1 MiB aligned */
	if ((rc = cellGcmAddressToOffset(staging, &staging_offset))) return rc;
	cellGcmSetFlipMode(GCM_FLIP_VSYNC);
	cellGcmSetFlipHandler(flipped);
	ready = 1;
	printf("SETTINGS_DISPLAY width=%u height=%u pitch=%u (RSX scaled transfer)\n", display_width, display_height, pitch);
	return 0;
}

/* The destination rectangle of each mode; it may extend past the screen
 * (Fill) and is clipped to it. */
static void mode_rect(int mode, int *x, int *y, int *w, int *h)
{
	const int dw = (int)display_width, dh = (int)display_height;
	switch (mode) {
	case SD_FIT:     *h = dh; *w = dh * 4 / 3; break;
	case SD_FILL:    *w = dw; *h = dw * 3 / 4; break;
	case SD_STRETCH: *w = dw; *h = dh; break;
	default:         *w = WIDTH; *h = HEIGHT; break;
	}
	*x = (dw - *w) / 2;
	*y = (dh - *h) / 2;
}

int sd_present(const uint8_t *rgba, size_t bytes, int mode, int (*pump)(void *), void *context)
{
	if (!ready) return -1;
	if (mode < 0 || mode >= SD_MODES) mode = SD_NATIVE;
	if (cleared_for[current] != mode) {              /* new mode: clear this buffer once */
		memset(pixels[current], 0, (size_t)pitch * display_height);
		cleared_for[current] = mode;
	}
	if (eye_rgba_xrgb(rgba, bytes, WIDTH * 4, staging, (size_t)WIDTH * HEIGHT * 4, WIDTH * 4, WIDTH, HEIGHT)) return -1;
	__asm__ volatile("sync" ::: "memory");

	int x, y, w, h;
	mode_rect(mode, &x, &y, &w, &h);
	CellGcmTransferScale scale;
	CellGcmTransferSurface surface;
	memset(&scale, 0, sizeof scale);
	memset(&surface, 0, sizeof surface);
	scale.conversion = CELL_GCM_TRANSFER_CONVERSION_TRUNCATE;
	scale.format = CELL_GCM_TRANSFER_SCALE_FORMAT_A8R8G8B8;
	scale.operation = CELL_GCM_TRANSFER_OPERATION_SRCCOPY;   /* the plain copy: no raster op */
	scale.clipX = 0;
	scale.clipY = 0;
	scale.clipW = (uint16_t)display_width;
	scale.clipH = (uint16_t)display_height;
	scale.outX = (int16_t)x;
	scale.outY = (int16_t)y;
	scale.outW = (uint16_t)w;
	scale.outH = (uint16_t)h;
	scale.ratioX = (int32_t)(((int64_t)WIDTH << 20) / w);    /* source / destination, 12.20 fixed point */
	scale.ratioY = (int32_t)(((int64_t)HEIGHT << 20) / h);
	scale.inW = WIDTH;
	scale.inH = HEIGHT;
	scale.pitch = WIDTH * 4;
	scale.origin = CELL_GCM_TRANSFER_ORIGIN_CORNER;
	scale.interp = mode == SD_NATIVE ? CELL_GCM_TRANSFER_INTERPOLATOR_NEAREST : CELL_GCM_TRANSFER_INTERPOLATOR_LINEAR;
	scale.offset = staging_offset;
	scale.inX = 0;
	scale.inY = 0;
	surface.format = CELL_GCM_TRANSFER_SURFACE_FORMAT_A8R8G8B8;
	surface.pitch = (uint16_t)pitch;
	surface.offset = pixel_offset[current];
	cellGcmSetTransferScaleMode(CELL_GCM_CURRENT, CELL_GCM_TRANSFER_MAIN_TO_LOCAL, CELL_GCM_TRANSFER_SURFACE);
	cellGcmSetTransferScaleSurface(CELL_GCM_CURRENT, &scale, &surface);

	const unsigned before = atomic_load_explicit(&flips, memory_order_acquire);
	cellGcmResetFlipStatus();
	int rc = cellGcmSetFlip(CELL_GCM_CURRENT, (uint8_t)current);
	if (rc) return rc;
	cellGcmFlush(CELL_GCM_CURRENT);
	const uint64_t start = (uint64_t)sys_time_get_system_time();
	for (;;) {
		const unsigned after = atomic_load_explicit(&flips, memory_order_acquire);
		if (after - before > 1) return -1;
		if (after == before + 1 && cellGcmGetFlipStatus() == 0) break;
		rc = pump(context);
		if (rc < 0) return rc;
		if ((uint64_t)sys_time_get_system_time() - start >= 2000000) return -1;
		usleep(500);
	}
	current ^= 1;
	return 0;
}

void sd_end(void)
{
	if (ready) cellGcmSetFlipHandler(NULL);
	ready = 0;
}
