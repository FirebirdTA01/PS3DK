/*
 * hello-ppu-gcm-debug-check - the debug-checked GCM commands on the target.
 *
 * Built with CELL_GCM_DEBUG and linked against libgcm_cmddbg.a.  It runs
 * the clear-and-flip flow of hello-ppu-cellgcm-clear (valid commands only)
 * with checking enabled, then:
 *   - expects no diagnostic from the real rendering, and none from the
 *     ordinary cellGcmFinish, which is the debug finish point (it re-scans
 *     the command buffer; exactly one finish callback);
 *   - writes one bad packet (BEGIN_END 99) into a SCRATCH context backed by
 *     a local array, never submitted, and expects exactly one diagnostic
 *     (the hooks compiled into this program report);
 *   - checks a SCRATCH texture description with width 0 (never set on the
 *     GPU) and expects exactly one diagnostic.
 * Prints GCMDBG_OK, or GCMDBG_FAIL with the counts.  No invalid command
 * reaches the GPU.
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <malloc.h>
#include <unistd.h>

#include "../../common/gcm_host_buffer.h"

#include <ppu-lv2.h>
#include <ppu-types.h>
#include <sys/process.h>
#include <sysutil/video.h>
#include <io/pad.h>
#include <cell/gcm.h>
#include <rsx/rsx.h>     /* for rsxMemalign / rsxFree (PSL1GHT extensions) */

SYS_PROCESS_PARAM(1001, 0x100000);

#define CB_SIZE     0x100000
#define HOST_SIZE   (32 * 1024 * 1024)
#define MAX_BUFFERS 2

#define GCM_LABEL_INDEX 255

static unsigned g_diag;        /* diagnostics reported through the callback */
static uint32_t g_diag_word;   /* first word of the first reported packet */
static unsigned g_finish;      /* finish callbacks */

static void on_diag(uint32_t *cmd)
{
	if (!g_diag) g_diag_word = cmd ? cmd[0] : 0u;
	++g_diag;
}

static void on_finish(CellGcmContextData *c) { (void)c; ++g_finish; }

typedef struct {
	uint32_t *ptr;
	uint32_t  offset;
	uint16_t  width;
	uint16_t  height;
	int       id;
} display_buffer;

static u32  depth_pitch;
static u32  depth_offset;
static u32 *depth_buffer;

static void wait_rsx_idle(CellGcmContextData *ctx)
{
	uint32_t label = 1;
	cellGcmSetWriteBackEndLabel(ctx, GCM_LABEL_INDEX, label);
	cellGcmSetWaitLabel(ctx, GCM_LABEL_INDEX, label);
	label++;
	cellGcmSetWriteBackEndLabel(ctx, GCM_LABEL_INDEX, label);
	cellGcmFlush(ctx);
	while (*(vu32 *)cellGcmGetLabelAddress(GCM_LABEL_INDEX) != label)
		usleep(30);
}

static void wait_flip(void)
{
	while (cellGcmGetFlipStatus() != 0)
		usleep(200);
	cellGcmResetFlipStatus();
}

static int do_flip(CellGcmContextData *ctx, uint8_t buffer_id)
{
	if (cellGcmSetFlip(ctx, buffer_id) == 0) {
		cellGcmFlush(ctx);
		cellGcmSetWaitFlip(ctx);
		return 1;
	}
	return 0;
}

static int make_buffer(display_buffer *b, uint16_t width, uint16_t height, int id)
{
	int pitch = (int)(width * sizeof(uint32_t));
	int size  = pitch * height;

	b->ptr = (uint32_t *)rsxMemalign(64, size);
	if (!b->ptr)
		return 0;

	if (cellGcmAddressToOffset(b->ptr, &b->offset) != 0)
		return 0;

	if (cellGcmSetDisplayBuffer((uint8_t)id, b->offset, pitch, width, height) != 0)
		return 0;

	b->width  = width;
	b->height = height;
	b->id     = id;
	return 1;
}

static int init_screen(void *host_addr, uint32_t size, uint16_t *out_w, uint16_t *out_h)
{
	videoState         state;
	videoConfiguration vcfg;
	videoResolution    res;

	if (cellGcmInit(CB_SIZE, size, host_addr) != 0)
		return 0;

	if (videoGetState(0, 0, &state) != 0 || state.state != 0)
		return 0;
	if (videoGetResolution(state.displayMode.resolution, &res) != 0)
		return 0;

	memset(&vcfg, 0, sizeof(vcfg));
	vcfg.resolution = state.displayMode.resolution;
	vcfg.format     = VIDEO_BUFFER_FORMAT_XRGB;
	vcfg.pitch      = res.width * sizeof(uint32_t);
	vcfg.aspect     = state.displayMode.aspect;

	wait_rsx_idle(CELL_GCM_CURRENT);

	if (videoConfigure(0, &vcfg, NULL, 0) != 0)
		return 0;
	if (videoGetState(0, 0, &state) != 0)
		return 0;

	cellGcmSetFlipMode(GCM_FLIP_VSYNC);

	depth_pitch  = res.width * sizeof(uint32_t);
	depth_buffer = (u32 *)rsxMemalign(64, res.height * depth_pitch * 2);
	cellGcmAddressToOffset(depth_buffer, &depth_offset);

	cellGcmResetFlipStatus();

	*out_w = res.width;
	*out_h = res.height;
	return 1;
}

static void set_render_target(CellGcmContextData *ctx, display_buffer *b)
{
	CellGcmSurface sf = {0};
	sf.colorFormat      = GCM_SURFACE_X8R8G8B8;
	sf.colorTarget      = GCM_SURFACE_TARGET_0;
	sf.colorLocation[0] = GCM_LOCATION_RSX;
	sf.colorOffset[0]   = b->offset;
	sf.colorPitch[0]    = depth_pitch;
	sf.colorLocation[1] = GCM_LOCATION_RSX;
	sf.colorLocation[2] = GCM_LOCATION_RSX;
	sf.colorLocation[3] = GCM_LOCATION_RSX;
	sf.colorPitch[1]    = 64;
	sf.colorPitch[2]    = 64;
	sf.colorPitch[3]    = 64;
	sf.depthFormat      = GCM_SURFACE_ZETA_Z16;
	sf.depthLocation    = GCM_LOCATION_RSX;
	sf.depthOffset      = depth_offset;
	sf.depthPitch       = depth_pitch;
	sf.type             = GCM_SURFACE_TYPE_LINEAR;
	sf.antiAlias        = GCM_SURFACE_CENTER_1;
	sf.width            = b->width;
	sf.height           = b->height;
	sf.x                = 0;
	sf.y                = 0;
	cellGcmSetSurface(ctx, &sf);
}

int main(int argc, const char **argv)
{
	(void)argc;
	(void)argv;

	sys_addr_t           host_addr = 0;
	display_buffer       buffers[MAX_BUFFERS];
	int                  cur = 0;
	uint16_t             width = 0, height = 0;
	padInfo              padinfo;
	CellGcmContextData  *ctx;

	printf("hello-ppu-gcm-debug-check: CELL_GCM_DEBUG with libgcm_cmddbg\n");

	/* Before any thread uses the checker (policy: callbacks are not
	 * replaced while checks can run). */
	gCellGcmDebugCheckCallback = on_diag;
	gCellGcmDebugCallback = on_finish;
	cellGcmDebugCheckEnable(1);

	/* Host buffer from LV2 (1 MiB pages), not the sbrk heap: see
	 * gcm_host_buffer.h for why (the heap keeps the pages a large
	 * memalign takes for the life of the process). */
	host_addr = 0;
	if (gcm_host_buffer_alloc(HOST_SIZE, &host_addr) != 0) {
		printf("  gcm_host_buffer_alloc(%d MiB) failed\n", HOST_SIZE / (1024 * 1024));
		return 1;
	}
	/* From here on the RSX maps the buffer and may fetch from it, so it is
	 * never freed: it stays allocated until the process exits, including
	 * on the failure paths below. */
	if (!init_screen((void *)(uintptr_t)host_addr, HOST_SIZE, &width, &height)) {
		printf("  init_screen failed\n");
		return 1;
	}
	ctx = CELL_GCM_CURRENT;
	printf("  RSX up at %ux%u (ctx=%p)\n", width, height, (void *)ctx);

	ioPadInit(7);

	for (int i = 0; i < MAX_BUFFERS; i++) {
		if (!make_buffer(&buffers[i], width, height, i)) {
			printf("  make_buffer[%d] failed\n", i);
			cellGcmFinish(ctx, 0);
			return 1;
		}
	}
	do_flip(ctx, MAX_BUFFERS - 1);

	static const uint32_t palette[] = {
		0xff800000,  /* dim red */
		0xff408000,  /* dim green */
		0xff004080,  /* dim blue */
		0xff808000,  /* dim yellow */
		0xff800080,  /* dim magenta */
		0xff008080,  /* dim cyan */
	};
	const int n_colors    = (int)(sizeof(palette) / sizeof(palette[0]));
	const int frames_each = 20;
	const int total       = n_colors * frames_each;

	int          frame = 0;
	volatile int exit_request = 0;

	while (frame < total && !exit_request) {
		ioPadGetInfo(&padinfo);
		for (int i = 0; i < MAX_PADS; i++) {
			if (padinfo.status[i]) {
				padData paddata = {0};
				ioPadGetData(i, &paddata);
				/* Detect rising edge — only exit on press, not hold */
				static uint16_t prev_start[MAX_PADS];
				uint16_t cur = paddata.BTN_START;
				if (cur && !prev_start[i]) {
					exit_request = 1; break;
				}
				prev_start[i] = cur;
			}
		}

		set_render_target(ctx, &buffers[cur]);

		uint32_t color = palette[(frame / frames_each) % n_colors];
		cellGcmSetClearColor(ctx, color);
		cellGcmSetClearSurface(ctx, GCM_CLEAR_R | GCM_CLEAR_G | GCM_CLEAR_B | GCM_CLEAR_A);

		wait_flip();
		do_flip(ctx, (uint8_t)buffers[cur].id);

		cur = (cur + 1) % MAX_BUFFERS;
		frame++;
	}

	printf("  drew %d frames; cycled through %d colors\n", frame, n_colors);
	if (exit_request)
		printf("  early exit on START button\n");

	cellGcmSetWaitFlip(ctx);
	const unsigned run_diag = g_diag;
	const uint32_t run_word = g_diag_word;
	/* The ordinary finish is the debug finish point: it re-scans the
	 * command buffer and runs the finish callback once. */
	cellGcmFinish(ctx, 1);
	const unsigned finish_diag = g_diag - run_diag;

	/* Scratch context: a local array the GPU never sees. */
	static uint32_t scratch_words[64] __attribute__((aligned(16)));
	CellGcmContextData scratch;
	memset(&scratch, 0, sizeof scratch);
	scratch.begin = scratch.current = scratch_words;
	scratch.end = scratch_words + 64;
	unsigned before = g_diag;
	cellGcmSetDrawBegin(&scratch, 99);             /* BEGIN_END 99: not a primitive */
	const unsigned scratch_diag = g_diag - before;

	CellGcmTexture bad;
	memset(&bad, 0, sizeof bad);
	bad.format = CELL_GCM_TEXTURE_A8R8G8B8 | CELL_GCM_TEXTURE_LN;
	bad.mipmap = 1; bad.dimension = 2; bad.height = 16; bad.depth = 1; bad.pitch = 64;
	bad.width = 0;                                 /* invalid */
	before = g_diag;
	cellGcmDebugTextureCheck(0, &bad, 0);
	const unsigned texture_diag = g_diag - before;

	printf("GCMDBG enabled=%u run_diag=%u (first 0x%08x) finish_diag=%u finish_callbacks=%u scratch_diag=%u texture_diag=%u\n",
	       (unsigned)cellGcmIsDebugCheckEnabled(), run_diag, (unsigned)run_word, finish_diag, g_finish,
	       scratch_diag, texture_diag);
	if (run_diag == 0 && finish_diag == 0 && g_finish == 1 && scratch_diag == 1 && texture_diag == 1)
		printf("GCMDBG_OK frames=%d\n", frame);
	else
		printf("GCMDBG_FAIL\n");
	printf("hello-ppu-gcm-debug-check: done\n");

	/*
	 * rsxFree is allocator-only. Process exit reclaims RSX memory; for
	 * full structured teardown see the system sampleBasic pattern.
	 */
	ioPadEnd();

	return 0;
}
