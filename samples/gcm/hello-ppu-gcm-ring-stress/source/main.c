/*
 * hello-ppu-gcm-ring-stress — fill the GCM command ring fast, many times, and
 * check that the RSX executes every command in order.
 *
 * A 256 KB command buffer and ~12 KB of state writes per frame make the ring
 * wrap about every ten frames.  Once every 64 frames the frame also CALLs a small
 * command buffer outside the ring (which RETURNs), so most laps are linear (the
 * overlapped wrap) and a few contain a CALL (those wraps drain).
 * Each frame ends with a back-end label set to the frame number; the CPU
 * checks, without waiting, that the label never moves backward or ahead of the
 * frames submitted, waits for the frame two back before going on, and at the
 * end requires the label to reach the last frame.  So a stall, a backward
 * label or a run that never finishes is caught; it is a progress check, not a
 * proof that each frame's label was observed exactly once.
 *
 * Prints GCM_RING_STRESS lines: frames, label errors, wraps and the time spent
 * waiting for ring space (ps3tc_fifo_wrap_stats), and the frame time.
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "../../common/gcm_host_buffer.h"

#include <ppu-lv2.h>
#include <ppu-types.h>
#include <sys/process.h>
#include <sysutil/video.h>
#include <cell/gcm.h>
#include <cell/gcm/ps3tc_fifo_wrap.h>
#include <rsx/rsx.h>

SYS_PROCESS_PARAM(1001, 0x100000);

#define CB_SIZE      0x40000            /* 256 KB command ring */
#define HOST_SIZE    (32 * 1024 * 1024)
#define MAX_BUFFERS  2
#define FRAMES       900
#define STATE_WRITES 3000               /* SetClearColor pairs per frame: 6000 words */
#define FRAME_LABEL  200                /* an application label (69..239) */
#define EXT_OFFSET   (CB_SIZE + 0x10000) /* external CALL target inside the host buffer */

typedef struct { uint32_t *ptr; uint32_t offset; uint16_t width, height; int id; } display_buffer;

static u32 depth_pitch, depth_offset;
static u32 *depth_buffer;

static void wait_flip(void)
{
	while (cellGcmGetFlipStatus() != 0)
		usleep(100);
	cellGcmResetFlipStatus();
}

static int make_buffer(display_buffer *b, uint16_t w, uint16_t h, int id)
{
	int pitch = (int)(w * sizeof(uint32_t));
	b->ptr = (uint32_t *)rsxMemalign(64, pitch * h);
	if (!b->ptr || cellGcmAddressToOffset(b->ptr, &b->offset) != 0 ||
	    cellGcmSetDisplayBuffer((uint8_t)id, b->offset, pitch, w, h) != 0)
		return 0;
	b->width = w; b->height = h; b->id = id;
	return 1;
}

static int init_screen(void *host, uint16_t *ow, uint16_t *oh)
{
	videoState st; videoConfiguration vc; videoResolution res;
	if (cellGcmInit(CB_SIZE, HOST_SIZE, host) != 0) return 0;
	if (videoGetState(0, 0, &st) != 0 || st.state != 0) return 0;
	if (videoGetResolution(st.displayMode.resolution, &res) != 0) return 0;
	memset(&vc, 0, sizeof vc);
	vc.resolution = st.displayMode.resolution;
	vc.format = VIDEO_BUFFER_FORMAT_XRGB;
	vc.pitch = res.width * sizeof(uint32_t);
	vc.aspect = st.displayMode.aspect;
	if (videoConfigure(0, &vc, NULL, 0) != 0) return 0;
	cellGcmSetFlipMode(GCM_FLIP_HSYNC);
	depth_pitch = res.width * sizeof(uint32_t);
	depth_buffer = (u32 *)rsxMemalign(64, res.height * depth_pitch * 2);
	cellGcmAddressToOffset(depth_buffer, &depth_offset);
	cellGcmResetFlipStatus();
	*ow = res.width; *oh = res.height;
	return 1;
}

static void set_target(CellGcmContextData *ctx, display_buffer *b)
{
	CellGcmSurface sf = {0};
	sf.colorFormat = GCM_SURFACE_X8R8G8B8; sf.colorTarget = GCM_SURFACE_TARGET_0;
	sf.colorLocation[0] = sf.colorLocation[1] = sf.colorLocation[2] = sf.colorLocation[3] = GCM_LOCATION_RSX;
	sf.colorOffset[0] = b->offset; sf.colorPitch[0] = depth_pitch;
	sf.colorPitch[1] = sf.colorPitch[2] = sf.colorPitch[3] = 64;
	sf.depthFormat = GCM_SURFACE_ZETA_Z16; sf.depthLocation = GCM_LOCATION_RSX;
	sf.depthOffset = depth_offset; sf.depthPitch = depth_pitch;
	sf.type = GCM_SURFACE_TYPE_LINEAR; sf.antiAlias = GCM_SURFACE_CENTER_1;
	sf.width = b->width; sf.height = b->height;
	cellGcmSetSurface(ctx, &sf);
}

int main(int argc, const char **argv)
{
	(void)argc; (void)argv;
	sys_addr_t host = 0;
	display_buffer buf[MAX_BUFFERS];
	uint16_t w = 0, h = 0;

	printf("hello-ppu-gcm-ring-stress: start\n");
	if (gcm_host_buffer_alloc(HOST_SIZE, &host) != 0 || !init_screen((void *)(uintptr_t)host, &w, &h)) {
		printf("GCM_RING_STRESS init failed\n");
		return 1;
	}
	CellGcmContextData *ctx = CELL_GCM_CURRENT;
	for (int i = 0; i < MAX_BUFFERS; i++)
		if (!make_buffer(&buf[i], w, h, i)) { printf("GCM_RING_STRESS make_buffer failed\n"); return 1; }
	/* One flip up front, so the first wait_flip below finds a completed flip. */
	if (cellGcmSetFlip(ctx, (uint8_t)buf[MAX_BUFFERS - 1].id) == 0) {
		cellGcmFlush(ctx);
		cellGcmSetWaitFlip(ctx);
	}

	/* The external command buffer: one clear-colour write, then RETURN. */
	uint32_t *ext = (uint32_t *)(uintptr_t)(host + EXT_OFFSET);
	uint32_t ext_off = 0;
	if (cellGcmAddressToOffset(ext, &ext_off) != 0) { printf("GCM_RING_STRESS ext offset failed\n"); return 1; }
	ext[0] = (1u << 18) | 0x1d90u;   /* NV40TCL_CLEAR_VALUE_COLOR, 1 word */
	ext[1] = 0xff102030u;
	ext[2] = 0x00020000u;            /* RETURN */
	__asm__ __volatile__("sync" ::: "memory");

	volatile uint32_t *label = (volatile uint32_t *)cellGcmGetLabelAddress(FRAME_LABEL);
	*label = 0;
	ps3tc_fifo_wrap_stats_reset();
	uint32_t seen = 0;
	unsigned long errors = 0, calls = 0;
	const uint64_t t0 = __builtin_ppc_get_timebase();

	for (uint32_t frame = 1; frame <= FRAMES; frame++) {
		set_target(ctx, &buf[frame % MAX_BUFFERS]);
		for (int i = 0; i < STATE_WRITES; i++)
			cellGcmSetClearColor(ctx, 0xff000000u | (frame * 2654435761u + (uint32_t)i));
		if ((frame & 63u) == 32u) { cellGcmSetCallCommand(ctx, ext_off); calls++; }
		cellGcmSetClearColor(ctx, 0xff000000u | ((frame * 37u) & 0xffffffu));
		cellGcmSetClearSurface(ctx, GCM_CLEAR_R | GCM_CLEAR_G | GCM_CLEAR_B | GCM_CLEAR_A);
		cellGcmSetWriteBackEndLabel(ctx, FRAME_LABEL, frame);
		cellGcmFlush(ctx);

		/* Labels only move forward; check what the RSX has written so far. */
		uint32_t v = *label;
		if (v < seen || v > frame) { errors++; if (errors < 5) printf("GCM_RING_STRESS bad label %u (seen %u, frame %u)\n", v, seen, frame); }
		if (v > seen) seen = v;

		/* Keep at most two frames in flight. */
		if (frame > 2) {
			unsigned spins = 0;
			while (*label < frame - 2u) {
				usleep(20);
				if (++spins > 500000u) { printf("GCM_RING_STRESS HANG at frame %u label %u\n", frame, *label); return 2; }
			}
		}
		if ((frame & 63u) == 0u) { wait_flip(); if (cellGcmSetFlip(ctx, (uint8_t)buf[frame % MAX_BUFFERS].id) == 0) cellGcmFlush(ctx); }
	}

	unsigned spins = 0;
	while (*label != FRAMES && ++spins < 500000u) usleep(20);
	const uint64_t ticks = __builtin_ppc_get_timebase() - t0;
	uint64_t wraps = 0, stall_us = 0, max_us = 0;
	ps3tc_fifo_wrap_stats(&wraps, &stall_us, &max_us);
	printf("GCM_RING_STRESS frames=%u final_label=%u label_errors=%lu calls=%lu wraps=%llu stall_us=%llu max_stall_us=%llu total_ms=%llu\n",
	       (unsigned)FRAMES, (unsigned)*label, errors, calls, (unsigned long long)wraps,
	       (unsigned long long)stall_us, (unsigned long long)max_us,
	       (unsigned long long)(ticks / 79800u));
	printf("GCM_RING_STRESS %s\n", (*label == FRAMES && errors == 0) ? "PASS" : "FAIL");
	cellGcmFinish(ctx, 1);
	return (*label == FRAMES && errors == 0) ? 0 : 1;
}
