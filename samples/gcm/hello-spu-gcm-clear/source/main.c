/*
 * hello-spu-gcm-clear - GCM command lists built on the SPU.
 *
 * One SPU program (spu/main.c) builds six small call lists with the GCM
 * writers of <cell/gcm_spu.h> (clear colour, clear surface, return) and puts
 * them into RSX-visible main memory.  The PPU then:
 *   - checks each list word for word against the same list built on the PPU
 *     with <cell/gcm.h>;
 *   - each frame, sets the render target, CALLs the list of the current
 *     colour and flips (the clear flow of hello-ppu-cellgcm-clear, with the
 *     clear itself coming from the SPU list);
 *   - at the end of each colour period, waits for the RSX and reads back the
 *     centre pixel of the buffer it just cleared.
 * Prints GCMSPU_CLEAR_OK lists=6 words=6/6 pixels=6/6 frames=N and exits 0,
 * or GCMSPU_CLEAR_FAIL with the first difference and exits 1 (a failed or
 * timed-out wait or flip included).  START ends the run early with
 * GCMSPU_CLEAR_CANCELLED and exit status 2: no verdict.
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
#include <sys/spu.h>

#include "lists.h"
#include "spu_bin.h"

SYS_PROCESS_PARAM(1001, 0x100000);

#define CB_SIZE     0x100000
#define HOST_SIZE   (32 * 1024 * 1024)
#define MAX_BUFFERS 2

#define GCM_LABEL_INDEX 255

/* Failure controls, built with -DGCMSPU_CONTROL=n; each must end in
 * GCMSPU_CLEAR_FAIL and exit status 1:
 *   1  the third colour is judged against a wrong expected value
 *   2  the second fence is not submitted: the label still holds the first
 *      fence's token, and the wait must time out rather than pass
 *   3  the flip at frame 30 is reported as failed */
#ifndef GCMSPU_CONTROL
#define GCMSPU_CONTROL 0
#endif
/* The SPU lists live in the RSX-mapped host buffer, past the command buffer. */
#define LISTS_OFFSET_IN_HOST (4 * 1024 * 1024)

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

/* Set when an RSX wait times out: the RSX may still be busy, so teardown
 * skips the blocking cellGcmFinish. */
static int g_rsx_hung;

/* Bounded RSX fence.  Every wait uses a fresh token: the label keeps the
 * last value written, so a reused token would match at once, before the
 * new work ran.  Back-end label write + wait, then an ordered label read
 * (its sync keeps the framebuffer read that follows from being satisfied
 * early).  submit = 0 skips the write: the stale-label control.
 * One million 10 us polls means a hang.  Returns 1 when the token is seen. */
static uint32_t g_token;
static int wait_rsx_idle(CellGcmContextData *ctx, int submit)
{
	const volatile uint32_t *label =
	    (const volatile uint32_t *)cellGcmGetLabelAddress(GCM_LABEL_INDEX);
	uint32_t token = ++g_token;
	if (submit) {
		cellGcmSetWriteBackEndLabel(ctx, GCM_LABEL_INDEX, token);
		cellGcmSetWaitLabel(ctx, GCM_LABEL_INDEX, token);
		cellGcmFlush(ctx);
	}
	for (uint32_t i = 0; i < 1000000u; ++i) {
		if (cellGcmReadLabelOrdered(label) == token)
			return 1;
		usleep(10);
	}
	printf("  timeout waiting on label %u for token %u (it holds %u)\n", (unsigned)GCM_LABEL_INDEX,
	       (unsigned)token, (unsigned)*label);
	g_rsx_hung = 1;
	return 0;
}

/* Bounded wait for the previous flip (50000 polls of 200 us). */
static int wait_flip(void)
{
	for (uint32_t i = 0; i < 50000u; ++i) {
		if (cellGcmGetFlipStatus() == 0) {
			cellGcmResetFlipStatus();
			return 1;
		}
		usleep(200);
	}
	printf("  timeout waiting for the flip\n");
	g_rsx_hung = 1;
	return 0;
}

static int do_flip(CellGcmContextData *ctx, uint8_t buffer_id, int frame)
{
#if GCMSPU_CONTROL == 3
	if (frame == 30) {
		printf("  control 3: flip at frame %d reported as failed\n", frame);
		return 0;
	}
#else
	(void)frame;
#endif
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

	/* the fence tokens start at 1; the label memory starts undefined */
	*(volatile uint32_t *)cellGcmGetLabelAddress(GCM_LABEL_INDEX) = 0;
	if (!wait_rsx_idle(CELL_GCM_CURRENT, 1))
		return 0;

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

/* Run the SPU program once: it fills *lists and exits. */
static int build_lists_on_spu(spu_lists *lists)
{
	sysSpuImage image;
	u32 thread_id, group_id, cause = 0, status = 0;
	s32 exit_status = -1;
	sysSpuThreadArgument arg = { (u64)(uintptr_t)lists, 0, 0, 0 };
	sysSpuThreadGroupAttribute grpattr = { .nsize = sizeof("gcmspu"), .name = "gcmspu", .type = 0 };
	sysSpuThreadAttribute attr = { .name = "gcmspu", .nsize = sizeof("gcmspu"), .option = SPU_THREAD_ATTR_NONE };

	if (sysSpuInitialize(6, 0) != 0
	        || sysSpuImageImport(&image, spu_bin, 0) != 0
	        || sysSpuThreadGroupCreate(&group_id, 1, 100, &grpattr) != 0
	        || sysSpuThreadInitialize(&thread_id, group_id, 0, &image, &attr, &arg) != 0
	        || sysSpuThreadGroupStart(group_id) != 0
	        || sysSpuThreadGroupJoin(group_id, &cause, &status) != 0
	        || sysSpuThreadGetExitStatus(thread_id, &exit_status) != 0) {
		printf("GCMSPU_CLEAR_FAIL spu thread setup\n");
		return 0;
	}
	sysSpuThreadGroupDestroy(group_id);
	sysSpuImageClose(&image);
	if (exit_status != 0 || lists->done != LISTS_DONE_MAGIC) {
		printf("GCMSPU_CLEAR_FAIL spu exit %d done=%08x\n", (int)exit_status, (unsigned)lists->done);
		return 0;
	}
	return 1;
}

/* Each SPU list against the same list built here; returns how many match. */
static int check_lists(const spu_lists *lists)
{
	static uint32_t mine[LIST_SLOT_WORDS] __attribute__((aligned(128)));
	int equal = 0;
	for (int k = 0; k < LIST_COUNT; ++k) {
		CellGcmContextData c;
		memset(mine, 0, sizeof(mine));
		cellGcmSetupContextData(&c, mine, sizeof(mine), 0);
		BUILD_LIST(&c, list_colors[k]);
		uint32_t n = (uint32_t)(c.current - c.begin);
		if (n != lists->count[k]) {
			printf("  list %d: %u words on the SPU, %u here\n", k, (unsigned)lists->count[k], (unsigned)n);
			continue;
		}
		if (memcmp(mine, lists->words[k], n * sizeof(uint32_t)) != 0) {
			for (uint32_t i = 0; i < n; ++i)
				if (mine[i] != lists->words[k][i]) {
					printf("  list %d word %u: spu %08x ppu %08x\n", k, (unsigned)i,
					       (unsigned)lists->words[k][i], (unsigned)mine[i]);
					break;
				}
			continue;
		}
		++equal;
	}
	return equal;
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

	printf("hello-spu-gcm-clear: GCM command lists built on the SPU\n");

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
	if (!do_flip(ctx, MAX_BUFFERS - 1, -1)) {
		printf("GCMSPU_CLEAR_FAIL first flip\n");
		cellGcmFinish(ctx, 0);
		return 1;
	}

	/* The SPU lists, in the RSX-mapped host buffer. */
	spu_lists *lists = (spu_lists *)(uintptr_t)(host_addr + LISTS_OFFSET_IN_HOST);
	uint32_t lists_offset = 0;
	memset(lists, 0, sizeof(*lists));
	if (cellGcmAddressToOffset(lists, &lists_offset) != 0) {
		printf("GCMSPU_CLEAR_FAIL list buffer is not RSX-mapped\n");
		cellGcmFinish(ctx, 0);
		return 1;
	}
	if (!build_lists_on_spu(lists)) {
		cellGcmFinish(ctx, 0);
		return 1;
	}
	const int words_equal = check_lists(lists);
	printf("  SPU built %d lists; %d word-for-word equal to the PPU's\n", LIST_COUNT, words_equal);
	if (words_equal != LIST_COUNT) {
		/* never CALL a list that differs */
		printf("GCMSPU_CLEAR_FAIL lists differ (%d/%d equal)\n", words_equal, LIST_COUNT);
		cellGcmFinish(ctx, 0);
		return 1;
	}

	const int n_colors    = LIST_COUNT;
	const int frames_each = 60;
	const int total       = n_colors * frames_each;

	int          frame = 0;
	int          pixels_ok = 0, pixels_checked = 0;
	volatile int exit_request = 0;
	const char  *failure = NULL;   /* first failed wait / flip, if any */

	while (frame < total && !exit_request && !failure) {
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

		const int k = (frame / frames_each) % n_colors;
		/* the clear comes from the SPU-built list k (it ends in RETURN) */
		cellGcmSetCallCommand(ctx, lists_offset + (uint32_t)(k * LIST_SLOT_WORDS * sizeof(uint32_t)));

		if (frame % frames_each == frames_each - 1) {
			/* last frame of the colour: fence, then read the centre */
			int submit = 1;
#if GCMSPU_CONTROL == 2
			if (k == 1) {
				printf("  control 2: second fence not submitted (label holds %u)\n",
				       (unsigned)*(const volatile uint32_t *)cellGcmGetLabelAddress(GCM_LABEL_INDEX));
				submit = 0;
			}
#endif
			if (!wait_rsx_idle(ctx, submit)) {
				failure = "rsx wait timeout";
				break;
			}
			const volatile uint32_t *fb = buffers[cur].ptr;
			uint32_t px = fb[(height / 2) * width + width / 2];
			uint32_t want = list_colors[k];
#if GCMSPU_CONTROL == 1
			if (k == 2) {
				want ^= 0x00000001u;
				printf("  control 1: colour %d judged against %08x\n", k, (unsigned)want);
			}
#endif
			++pixels_checked;
			if ((px & 0x00ffffffu) == (want & 0x00ffffffu))
				++pixels_ok;
			else
				printf("  colour %d: centre pixel %08x, expected %08x\n", k, (unsigned)px,
				       (unsigned)want);
		}

		if (!wait_flip()) {
			failure = "flip wait timeout";
			break;
		}
		if (!do_flip(ctx, (uint8_t)buffers[cur].id, frame)) {
			failure = "flip failed";
			break;
		}

		cur = (cur + 1) % MAX_BUFFERS;
		frame++;
	}

	printf("  drew %d frames; cycled through %d colors\n", frame, n_colors);
	if (exit_request)
		printf("  early exit on START button\n");

	/* A timed-out wait means the RSX may never get there: no blocking
	 * finish on that path. */
	if (g_rsx_hung) {
		printf("  RSX did not answer: skipping the final finish\n");
	} else {
		cellGcmSetWaitFlip(ctx);
		cellGcmFinish(ctx, 1);
	}

	/* Exit status: 0 = every list and pixel checked and equal; 1 = any
	 * failure (wait, flip, pixel); 2 = START pressed before the end, so
	 * there is no verdict (user cancellation is not a pass). */
	int rc;
	if (failure) {
		printf("GCMSPU_CLEAR_FAIL %s pixels=%d/%d frames=%d\n", failure, pixels_ok, pixels_checked, frame);
		rc = 1;
	} else if (exit_request) {
		printf("GCMSPU_CLEAR_CANCELLED pixels=%d/%d frames=%d (START pressed: no verdict)\n", pixels_ok,
		       pixels_checked, frame);
		rc = 2;
	} else if (pixels_checked == n_colors && pixels_ok == n_colors) {
		printf("GCMSPU_CLEAR_OK lists=%d words=%d/%d pixels=%d/%d frames=%d\n", LIST_COUNT,
		       words_equal, LIST_COUNT, pixels_ok, pixels_checked, frame);
		rc = 0;
	} else {
		printf("GCMSPU_CLEAR_FAIL pixels=%d/%d frames=%d\n", pixels_ok, pixels_checked, frame);
		rc = 1;
	}
	printf("hello-spu-gcm-clear: done\n");

	/*
	 * rsxFree is allocator-only. Process exit reclaims RSX memory; for
	 * full structured teardown see the system sampleBasic pattern.
	 */
	ioPadEnd();

	return rc;
}
