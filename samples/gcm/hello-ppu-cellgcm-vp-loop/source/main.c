/*
 * hello-ppu-cellgcm-vp-loop — basic GCM flip_immediate demo.
 *
 * Puts .cg vertex + fragment shaders through our toolchain end-to-end:
 *
 *   .cg source
 *     -> cgcomp (PSL1GHT cgcomp + libCg)
 *     -> .vpo / .fpo binary (NV40 + container)
 *     -> bin2s + as -> .o
 *     -> linked into PPU ELF
 *     -> loaded at runtime via cellGcmSetVertexProgram /
 *        cellGcmSetFragmentProgram (the Cg-aware bridge API;
 *        the legacy rsx*Program loaders read the blob as a legacy
 *        struct whose num_insn/num_const fields do not match the
 *        CgBinaryProgram container the compiler emits — see the
 *        "why we no longer use rsx*Program*" note below the includes.)
 *     -> RSX renders a triangle on screen
 *
 * Flip protocol follows the canonical flip_immediate pattern:
 *   - 4 colour buffers, queue depth 1 (PPU never more than 1 frame ahead)
 *   - cellGcmSetPrepareFlip + WriteBackEndLabel + Flush + label-based
 *     PPU/GPU sync (cellGcmSetWaitLabel / cellGcmSetWriteCommandLabel)
 *   - VBlank handler reads the prepared-buffer label and issues
 *     cellGcmSetFlipImmediate; flip handler clears buffer-busy state
 *   - HSYNC flip mode
 *
 * cellGcmSetFlip (without these handlers) is non-standard — no
 * canonical sample uses it.  Using it here desyncs the FIFO after the
 * first frame because the PUT/GET handshake is missing.
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <malloc.h>
#include <unistd.h>

#include <ppu-lv2.h>
#include <ppu-types.h>
#include <sys/process.h>
#include <sysutil/video.h>
#include <io/pad.h>
#include <cell/gcm.h>
#include <cell/sysutil.h>
#include <Cg/cg.h>
/* Migration note (mirrored across all gcm samples): the CgBinaryProgram
 * container produced by rsx-cg-compiler is read back by runtime through the
 * cellGcmCg* / cellGcmSet* bridge API. The legacy rsx*Program loaders
 * (rsxLoadVertexProgram, rsxVertexProgramGetConst, rsxSetVertexProgram
 * Parameter, rsxBindVertexArrayAttrib, rsxLoadFragmentProgramLocation)
 * interpret the same bytes as a fixed-layout struct: byte 10 is treated
 * as num_insn and the following field as num_const, which is correct for
 * cgcomp/libCg output but not for the CgBinaryProgram container — so a
 * sample loading a CgBinaryProgram through the legacy API sees a bogus
 * num_insn (= blob byte length) and, depending on layout, a num_const of
 * 0; rsxVertexProgramGetConst then walks an empty const table and
 * returns NULL for every parameter, including modelViewProj, which is
 * exactly the historical "mvp uniform: 0x0; VM read 0x8" failure.
 * Cube (samples/gcm/hello-ppu-cellgcm-cube) and triangle already use the
 * cellGcmCg* / cellGcmSetVertexProgram API and work; this sample is
 * being brought into the same pattern. Old call sites kept commented so
 * reviewers can grep for parity. */

#include <math.h>

#include "vpshader_vpo.h"
#include "fpshader_fpo.h"

SYS_PROCESS_PARAM(1001, 0x100000);

#define CB_SIZE              0x10000
#define HOST_SIZE            (1 * 1024 * 1024)
#define COLOR_BUFFER_NUM     4
#define MAX_QUEUE_FRAMES     1

/* Labels — same offsets the canonical flip_immediate sample uses. */
#define LABEL_PREPARED_BUFFER_OFFSET   0x41
#define LABEL_BUFFER_STATUS_OFFSET     0x42
#define BUFFER_IDLE                    0
#define BUFFER_BUSY                    1

typedef struct {
	float pos[3];
	float color[4];
} vertex_t;

static u32  display_width;
static u32  display_height;
static u32  color_pitch;
static u32  depth_pitch;
static u32  color_offset[COLOR_BUFFER_NUM];
static u32  depth_offset;

/* Local-memory bump allocator (matches the reference localMemoryAlloc). */
static u32 g_local_mem_heap;
static void *local_alloc(u32 size)
{
	u32 sz = (size + 1023) & ~1023u;
	u32 base = g_local_mem_heap;
	g_local_mem_heap += sz;
	return (void *)(uintptr_t)base;
}
static void *local_align(u32 alignment, u32 size)
{
	g_local_mem_heap = (g_local_mem_heap + alignment - 1) & ~(alignment - 1);
	return local_alloc(size);
}

/* Shader objects. */
static CGprogram   vpo;
static CGprogram   fpo;
static void       *vp_ucode;
static void       *fp_ucode;
static u32         fp_offset;
static CGparameter modelViewProjConst;
static CGparameter biasConst;
static CGparameter scaleConst;
static CGparameter rotConst;
static CGparameter tweakConst;
static CGparameter offsetConst;
/* Attribute indices recovered from the Cg parameter table (cube does
 * the same). The legacy rsxBindVertexArrayAttrib GCM_VERTEX_ATTRIB_POS /
 * GCM_VERTEX_ATTRIB_COLOR0 constants are no longer the right axis for
 * CgBinaryProgram; cellGcmSetVertexDataArray takes the Cg-side
 * parameter resource minus CG_ATTR0. */
static int position_index = 0;
static int color_index    = 3;

static vertex_t *vertex_buffer;
static u32       vertex_buffer_offset;

/* Flip state — read by VBlank/Flip handlers and main flip(). */
static volatile u32 g_buffer_on_display = 0;
static volatile u32 g_buffer_flipped    = 0;
static volatile u32 g_on_flip           = 0;
static u32          g_frame_index       = 0;

/* Sysutil event signals. DRAWING_PAUSED is set while the XMB is rendering
 * its overlay (between DRAWING_BEGIN and DRAWING_END / SYSTEM_MENU_CLOSE).
 * Apps that keep emitting draw commands while the overlay is up race the
 * XMB for the FIFO and visibly stutter on PS-button menu navigation. */
static volatile int g_exit_request   = 0;
static volatile int g_drawing_paused = 0;

static void on_sysutil_event(uint64_t status, uint64_t param, void *userdata)
{
	(void)param;
	(void)userdata;
	switch (status) {
	case CELL_SYSUTIL_REQUEST_EXITGAME:
		g_exit_request = 1;
		break;
	case CELL_SYSUTIL_DRAWING_BEGIN:
	case CELL_SYSUTIL_SYSTEM_MENU_OPEN:
		g_drawing_paused = 1;
		break;
	case CELL_SYSUTIL_DRAWING_END:
	case CELL_SYSUTIL_SYSTEM_MENU_CLOSE:
		g_drawing_paused = 0;
		break;
	default:
		break;
	}
}

/* ----------------------------------------------------------------
 * VBlank + Flip handlers — canonical flip_immediate pattern.
 * VBlank reads the "prepared buffer" label and issues an immediate
 * flip if there is a new buffer ready.  Flip handler marks all
 * scanned-out buffers IDLE so the main loop can reuse them.
 * ---------------------------------------------------------------- */
static void on_flip(const u32 head)
{
	(void)head;
	u32 v = g_buffer_flipped;
	for (u32 i = g_buffer_on_display; i != v; i = (i + 1) % COLOR_BUFFER_NUM)
		*(volatile u32 *)cellGcmGetLabelAddress(LABEL_BUFFER_STATUS_OFFSET + i) = BUFFER_IDLE;
	g_buffer_on_display = v;
	g_on_flip = 0;
}

static void on_vblank(const u32 head)
{
	(void)head;
	u32 data = *(volatile u32 *)cellGcmGetLabelAddress(LABEL_PREPARED_BUFFER_OFFSET);
	u32 buffer_to_flip = data >> 8;
	u32 index_to_flip  = data & 0x7;

	if (g_on_flip == 0 && buffer_to_flip != g_buffer_on_display) {
		g_on_flip = 1;
		s32 ret = cellGcmSetFlipImmediate((u8)index_to_flip);
		if (ret != 0) {
			printf("FlipImmediate failed: %d\n", ret);
			g_on_flip = 0;
			return;
		}
		g_buffer_flipped = buffer_to_flip;
	}
}

static int ppu_too_fast(void)
{
	u32 gpu = *(volatile u32 *)cellGcmGetLabelAddress(LABEL_PREPARED_BUFFER_OFFSET);
	gpu >>= 8;
	return (((g_frame_index + COLOR_BUFFER_NUM - gpu) % COLOR_BUFFER_NUM) > MAX_QUEUE_FRAMES);
}

/* ----------------------------------------------------------------
 * Render-state setup.
 * ---------------------------------------------------------------- */
static void set_render_target(CellGcmContextData *ctx, u32 idx)
{
	CellGcmSurface sf = {0};
	sf.colorFormat      = GCM_SURFACE_X8R8G8B8;
	sf.colorTarget      = GCM_SURFACE_TARGET_0;
	sf.colorLocation[0] = GCM_LOCATION_RSX;
	sf.colorOffset[0]   = color_offset[idx];
	sf.colorPitch[0]    = color_pitch;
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
	sf.width            = display_width;
	sf.height           = display_height;
	sf.x                = 0;
	sf.y                = 0;
	cellGcmSetSurface(ctx, &sf);
}

static void set_draw_env(CellGcmContextData *ctx)
{
	cellGcmSetColorMask(ctx,
		GCM_COLOR_MASK_R | GCM_COLOR_MASK_G | GCM_COLOR_MASK_B | GCM_COLOR_MASK_A);
	cellGcmSetColorMaskMrt(ctx, 0);

	float min = 0.0f, max = 1.0f;
	float scale[4]  = { display_width * 0.5f, display_height * -0.5f, (max - min) * 0.5f, 0.0f };
	float offset[4] = { display_width * 0.5f, display_height *  0.5f, (max + min) * 0.5f, 0.0f };
	cellGcmSetViewport(ctx, 0, 0, display_width, display_height, min, max, scale, offset);
	rsxSetScissor(ctx, 0, 0, display_width, display_height);

	cellGcmSetDepthTestEnable(ctx, GCM_TRUE);
	cellGcmSetDepthFunc(ctx, GCM_LESS);
	cellGcmSetDepthMask(ctx, GCM_TRUE);
	cellGcmSetShadeModel(ctx, GCM_SHADE_MODEL_SMOOTH);
	cellGcmSetFrontFace(ctx, GCM_FRONTFACE_CCW);
	cellGcmSetCullFaceEnable(ctx, GCM_FALSE);
	cellGcmSetBlendEnable(ctx, GCM_FALSE);
}

static void set_render_state(CellGcmContextData *ctx)
{
	/* Identity defaults for the four mat4 uniforms — visually a no-op
	 * for position math, but each multiply still costs hardware
	 * instructions in the compiled VP, which is what gets us past the
	 * 7-instruction "rest" branch in LoadVertexProgramBlock and into
	 * the count=4-per-instruction loop branch this sample exists to
	 * exercise. */
	static const float identity[16] = {
		1, 0, 0, 0,
		0, 1, 0, 0,
		0, 0, 1, 0,
		0, 0, 0, 1,
	};
	/* tweak.x = 1.0 → c.r/g/b * 1 (passthrough); .yzw = 0 → no per-
	 * channel bias; offset.xyzw = 0 → no per-channel translation. The
	 * vertex colours come through unchanged, so we keep the canonical
	 * RGB-gradient triangle. */
	static const float tweak[4]  = { 1.0f, 0.0f, 0.0f, 0.0f };
	static const float offset[4] = { 0.0f, 0.0f, 0.0f, 0.0f };

	if (!modelViewProjConst) {
		/* Required for position; a NULL here means the VP parameter table
		 * did not resolve — historically the sample then crashed
		 * (VM read 0x8) at the first SetVertexProgramParameter call.
		 * Fail loudly at init instead. See init_shaders(). */
		perror("set_render_state: modelViewProj parameter is NULL");
		return;
	}

	cellGcmSetVertexProgram(ctx, vpo, vp_ucode);
	cellGcmSetVertexProgramParameter(ctx, modelViewProjConst, identity);
	if (biasConst)   cellGcmSetVertexProgramParameter(ctx, biasConst,   identity);
	if (scaleConst)  cellGcmSetVertexProgramParameter(ctx, scaleConst,  identity);
	if (rotConst)    cellGcmSetVertexProgramParameter(ctx, rotConst,    identity);
	if (tweakConst)  cellGcmSetVertexProgramParameter(ctx, tweakConst,  tweak);
	if (offsetConst) cellGcmSetVertexProgramParameter(ctx, offsetConst, offset);

	cellGcmSetVertexDataArray(ctx, position_index, 0, sizeof(vertex_t), 3,
	                          CELL_GCM_VERTEX_F, CELL_GCM_LOCATION_LOCAL,
	                          vertex_buffer_offset + offsetof(vertex_t, pos));
	cellGcmSetVertexDataArray(ctx, color_index, 0, sizeof(vertex_t), 4,
	                          CELL_GCM_VERTEX_F, CELL_GCM_LOCATION_LOCAL,
	                          vertex_buffer_offset + offsetof(vertex_t, color));

	/*   rsxLoadVertexProgram(ctx, vpo, vp_ucode);
	 *   rsxSetVertexProgramParameter(ctx, vpo, modelViewProjConst, identity);
	 *   rsxBindVertexArrayAttrib(ctx, GCM_VERTEX_ATTRIB_POS, 0, ...);
	 *   rsxBindVertexArrayAttrib(ctx, GCM_VERTEX_ATTRIB_COLOR0, 0, ...);
	 *   rsxLoadFragmentProgramLocation(ctx, fpo, fp_offset, GCM_LOCATION_RSX);
	 *   ^ legacy callers of the CgBinaryProgram blob — see include note.
	 */
	cellGcmSetFragmentProgram(ctx, fpo, fp_offset);
}

/* ----------------------------------------------------------------
 * flip() — canonical flip_immediate pattern.
 *  1. SetPrepareFlip enqueues a PREPARE_FLIP command in the CB.
 *  2. WriteBackEndLabel writes (frame_index<<8 | qid) to label
 *     LABEL_PREPARED_BUFFER_OFFSET so VBlank handler knows what to flip.
 *  3. Flush so the GPU can start consuming.
 *  4. Throttle PPU if it's >MAX_QUEUE_FRAMES ahead of GPU.
 *  5. Re-emit draw env / render state — they don't persist across
 *     buffer cycles.
 *  6. Bump frame_index, mark next buffer BUSY, set new render target.
 * ---------------------------------------------------------------- */
static void flip(CellGcmContextData *ctx)
{
	s32 qid = cellGcmSetPrepareFlip(ctx, (u8)g_frame_index);
	while (qid < 0) {
		usleep(1000);
		qid = cellGcmSetPrepareFlip(ctx, (u8)g_frame_index);
	}

	cellGcmSetWriteBackEndLabel(ctx, LABEL_PREPARED_BUFFER_OFFSET,
	                            (g_frame_index << 8) | (u32)qid);
	cellGcmFlush(ctx);

	while (ppu_too_fast())
		usleep(3000);

	set_draw_env(ctx);
	set_render_state(ctx);

	g_frame_index = (g_frame_index + 1) % COLOR_BUFFER_NUM;

	cellGcmSetWaitLabel(ctx, LABEL_BUFFER_STATUS_OFFSET + g_frame_index, BUFFER_IDLE);
	cellGcmSetWriteCommandLabel(ctx, LABEL_BUFFER_STATUS_OFFSET + g_frame_index, BUFFER_BUSY);

	set_render_target(ctx, g_frame_index);
}

/* ----------------------------------------------------------------
 * Init helpers.
 * ---------------------------------------------------------------- */
static int init_display(void)
{
	videoState         state;
	videoConfiguration vcfg;
	videoResolution    res;

	if (videoGetState(0, 0, &state) != 0 || state.state != 0) return 0;
	if (videoGetResolution(state.displayMode.resolution, &res) != 0) return 0;

	display_width  = res.width;
	display_height = res.height;
	color_pitch    = display_width * sizeof(uint32_t); /* X8R8G8B8 = 4 B/px */
	depth_pitch    = display_width * sizeof(uint16_t); /* Z16        = 2 B/px */

	memset(&vcfg, 0, sizeof(vcfg));
	vcfg.resolution = state.displayMode.resolution;
	vcfg.format     = VIDEO_BUFFER_FORMAT_XRGB;
	vcfg.pitch      = color_pitch;
	vcfg.aspect     = state.displayMode.aspect;
	if (videoConfigure(0, &vcfg, NULL, 0) != 0) return 0;

	cellGcmSetFlipMode(GCM_FLIP_HSYNC);

	CellGcmConfig cfg;
	cellGcmGetConfiguration(&cfg);
	g_local_mem_heap = (u32)(uintptr_t)cfg.localAddress;

	u32 color_size = color_pitch * display_height;
	u32 depth_size = depth_pitch * display_height;

	void *color_base = local_align(64, COLOR_BUFFER_NUM * color_size);
	for (int i = 0; i < COLOR_BUFFER_NUM; i++) {
		void *addr = (void *)((uintptr_t)color_base + (u32)i * color_size);
		cellGcmAddressToOffset(addr, &color_offset[i]);
		cellGcmSetDisplayBuffer((u8)i, color_offset[i],
		                        color_pitch, display_width, display_height);
	}

	void *depth_addr = local_align(64, depth_size);
	cellGcmAddressToOffset(depth_addr, &depth_offset);

	for (int i = 0; i < COLOR_BUFFER_NUM; i++)
		*(volatile u32 *)cellGcmGetLabelAddress(LABEL_BUFFER_STATUS_OFFSET + i) = BUFFER_IDLE;
	*(volatile u32 *)cellGcmGetLabelAddress(LABEL_PREPARED_BUFFER_OFFSET) = (g_buffer_on_display << 8);
	*(volatile u32 *)cellGcmGetLabelAddress(LABEL_BUFFER_STATUS_OFFSET + g_buffer_on_display) = BUFFER_BUSY;
	g_frame_index = (g_buffer_on_display + 1) % COLOR_BUFFER_NUM;

	cellGcmSetVBlankHandler(on_vblank);
	cellGcmSetFlipHandler(on_flip);
	return 1;
}

static int init_shaders(void)
{
	u32 vpsize = 0, fpsize = 0;
	vpo = (CGprogram)vpshader_vpo;
	fpo = (CGprogram)fpshader_fpo;

	cellGcmCgInitProgram(vpo);
	cellGcmCgInitProgram(fpo);

	cellGcmCgGetUCode(vpo, &vp_ucode, &vpsize);
	modelViewProjConst = cellGcmCgGetNamedParameter(vpo, "modelViewProj");
	biasConst          = cellGcmCgGetNamedParameter(vpo, "bias");
	scaleConst         = cellGcmCgGetNamedParameter(vpo, "scale");
	rotConst           = cellGcmCgGetNamedParameter(vpo, "rot");
	tweakConst         = cellGcmCgGetNamedParameter(vpo, "tweak");
	offsetConst        = cellGcmCgGetNamedParameter(vpo, "offset");

	/* modelViewProj is load-bearing for this sample (it multiplies the
	 * vertex position). A NULL here is a hard failure: the legacy code
	 * would continue and crash at the first rsxSetVertexProgramParameter
	 * (VM read 0x8) — exactly the historical defect. Refuse to draw.
	 * The four remaining uniforms are optional decorations for this
	 * sample's position-math (they are identity matrices and only
	 * multiply the same value again). */
	if (!modelViewProjConst) {
		perror("init_shaders: VP parameter table does not contain "modelViewProj" "
		        "- refusing to render (legacy rsx*Program loaders read this blob as a "
		        "CgBinaryProgram mislabeled as num_insn/num_const, and the legacy "
		        "const table comes back empty)");
		return 0;
	}

	/* Attribute indices: Cg-side parameter resource; cube does the same. */
	{
		CGparameter pos = cellGcmCgGetNamedParameter(vpo, "in_position");
		CGparameter col = cellGcmCgGetNamedParameter(vpo, "in_color");
		position_index  = pos ? (int)cellGcmCgGetParameterResource(vpo, pos) - CG_ATTR0 : 0;
		color_index    = col ? (int)cellGcmCgGetParameterResource(vpo, col) - CG_ATTR0 : 3;
	}

	void *fp_ucode_blob;
	cellGcmCgGetUCode(fpo, &fp_ucode_blob, &fpsize);
	fp_ucode = local_align(64, fpsize);
	memcpy(fp_ucode, fp_ucode_blob, fpsize);
	cellGcmAddressToOffset(fp_ucode, &fp_offset);

	printf("  vp ucode: %u bytes; mvp uniform: %p\n", vpsize, (void *)modelViewProjConst);
	printf("  fp ucode: %u bytes (rsx-local at offset 0x%08x)\n", fpsize, fp_offset);

	/*   vpo = (rsxVertexProgram   *)vpshader_vpo;
	 *   fpo = (rsxFragmentProgram *)fpshader_fpo;
	 *   rsxVertexProgramGetUCode(vpo, &vp_ucode, &vpsize);
	 *   modelViewProjConst = rsxVertexProgramGetConst(vpo, "modelViewProj");
	 *   biasConst = rsxVertexProgramGetConst(vpo, "bias"); ... // x5
	 *   ^ legacy callers of the CgBinaryProgram blob — see include note.
	 */

	return 1;
}

static void init_geometry(void)
{
	vertex_buffer = (vertex_t *)local_align(128, 3 * sizeof(vertex_t));
	vertex_buffer[0] = (vertex_t){{ 0.0f,  0.6f, 0.0f}, {1.0f, 0.0f, 0.0f, 1.0f}};
	vertex_buffer[1] = (vertex_t){{-0.6f, -0.6f, 0.0f}, {0.0f, 1.0f, 0.0f, 1.0f}};
	vertex_buffer[2] = (vertex_t){{ 0.6f, -0.6f, 0.0f}, {0.0f, 0.0f, 1.0f, 1.0f}};
	cellGcmAddressToOffset(vertex_buffer, &vertex_buffer_offset);
}

static void program_exit(CellGcmContextData *ctx)
{
	cellGcmFinish(ctx, 1);
	u32 last = *(volatile u32 *)cellGcmGetLabelAddress(LABEL_PREPARED_BUFFER_OFFSET) >> 8;
	while (g_buffer_on_display != last)
		usleep(1000);
}

/* ---------------------------------------------------------------- */
int main(int argc, const char **argv)
{
	(void)argc;
	(void)argv;

	void               *host_addr;
	CellGcmContextData *ctx;

	printf("hello-ppu-cellgcm-vp-loop: cg shaders + PSL1GHT cgcomp\n");

	host_addr = memalign(1024 * 1024, HOST_SIZE);
	if (cellGcmInit(CB_SIZE, HOST_SIZE, host_addr) != 0) {
		printf("  cellGcmInit failed\n");
		free(host_addr);
		return 1;
	}
	if (!init_display()) {
		printf("  init_display failed\n");
		free(host_addr);
		return 1;
	}
	ctx = CELL_GCM_CURRENT;
	printf("  RSX up at %ux%u\n", display_width, display_height);

	ioPadInit(7);
	cellSysutilRegisterCallback(0, on_sysutil_event, NULL);

	if (!init_shaders()) {
		perror("init_shaders failed — aborting before any draw call");
		program_exit(ctx);
		free(host_addr);
		ioPadEnd();
		return 1;
	}
	init_geometry();

	/* First-time draw env / render state install + render-target set. */
	set_draw_env(ctx);
	set_render_state(ctx);
	set_render_target(ctx, g_frame_index);
	cellGcmSetWriteCommandLabel(ctx, LABEL_BUFFER_STATUS_OFFSET + g_frame_index, BUFFER_BUSY);

	const int total = 600;  /* 10 s @ 60Hz */
	int       frame = 0;

	while (frame < total && !g_exit_request) {
		cellSysutilCheckCallback();

		padInfo padinfo;
		ioPadGetInfo(&padinfo);
		for (int i = 0; i < MAX_PADS; i++) {
			if (padinfo.status[i]) {
				padData paddata = {0};
				ioPadGetData(i, &paddata);
				/* Detect rising edge — only exit on press, not hold */
				static uint16_t prev_start[MAX_PADS];
				uint16_t cur = paddata.BTN_START;
				if (cur && !prev_start[i]) {
					g_exit_request = 1; break;
				}
				prev_start[i] = cur;
			}
		}

		/* Yield the FIFO to the XMB while it owns the overlay. usleep
		 * matches a vblank interval so we still service callbacks and
		 * pad input promptly when the overlay closes. */
		if (g_drawing_paused) {
			usleep(16000);
			continue;
		}

		cellGcmSetClearColor(ctx, 0xff404040);
		cellGcmSetClearDepthStencil(ctx, 0xffffff00);
		cellGcmSetClearSurface(ctx,
			GCM_CLEAR_R | GCM_CLEAR_G | GCM_CLEAR_B | GCM_CLEAR_A |
			GCM_CLEAR_Z | GCM_CLEAR_S);

		rsxDrawVertexArray(ctx, GCM_TYPE_TRIANGLES, 0, 3);

		flip(ctx);
		frame++;
	}

	printf("  drew %d frames\n", frame);
	if (g_exit_request) printf("  early exit on user request\n");

	program_exit(ctx);
	free(host_addr);
	ioPadEnd();

	printf("hello-ppu-cellgcm-vp-loop: done\n");
	return 0;
}
