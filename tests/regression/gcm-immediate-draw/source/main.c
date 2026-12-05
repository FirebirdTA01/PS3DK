/*
 * gcm-immediate-draw - immediate-mode draws next to vertex-array draws.
 *
 * Each round renders four 32x32 cells into a 64x64 off-screen target:
 * two as immediate-mode quads (cellGcmSetDrawBegin, a colour and a
 * position attribute write per vertex, cellGcmSetDrawEnd, with the
 * vertex arrays disabled) and two as array quads (cellGcmSetDrawArrays
 * from vertex data the CPU writes before every round).  Which
 * cells are immediate alternates each round, and every colour changes
 * every round.  The target is copied to main memory with the image
 * transfer engine and every pixel is compared with the colour the PPU
 * expects.  Prints IMMEDIATE_DRAW_OK, or IMMEDIATE_DRAW_FAIL with the
 * first bad pixels; every GPU wait has a two-second deadline.
 *
 * The display/off-screen setup follows tests/regression/shader-readback.
 */

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <malloc.h>
#include <unistd.h>

#include "../../../../samples/gcm/common/gcm_host_buffer.h"

#include <ppu-lv2.h>
#include <ppu-types.h>
#include <sys/process.h>
#include <sys/sys_time.h>
#include <sysutil/video.h>
#include <cell/gcm.h>
#include <rsx/rsx.h>

#include "imm_vp_vpo.h"
#include "imm_fp_fpo.h"

SYS_PROCESS_PARAM(1001, 0x100000);

#define CB_SIZE        0x100000
#define HOST_SIZE      (16 * 1024 * 1024)
#define MAX_BUFFERS    2
#define LABEL_SYNC     217           /* application range (docs/gcm-labels.md) */
#define WAIT_US        2000000ull
#define RT_W           64
#define RT_H           64
#define CELL           32
#define ROUNDS         60
#define CLEAR_SENTINEL 0xFF000000u   /* readback fill: no expectation uses it */
#define GPU_CLEAR_MARK 0xFF102030u   /* GPU clear: no expectation uses it    */
#define TOLERANCE      2             /* per channel, 8-bit steps              */

typedef struct { float pos[4]; float col[4]; } vertex_t;

static u32 g_local_heap;
static void *local_align(u32 alignment, u32 size)
{
	g_local_heap = (g_local_heap + alignment - 1u) & ~(alignment - 1u);
	void *p = (void *)(uintptr_t)g_local_heap;
	g_local_heap += (size + 1023u) & ~1023u;
	return p;
}

static int g_hang;

/* Fresh-token label wait with a deadline: write current + 1 through the
 * pipeline (a value the slot cannot already hold) and wait for it.  The
 * label is read with cellGcmReadLabelOrdered (a load then sync), so the
 * readback loads that follow a completed wait cannot run ahead of it. */
static int wait_rsx_idle(CellGcmContextData *ctx)
{
	vu32 *slot = (vu32 *)cellGcmGetLabelAddress(LABEL_SYNC);
	uint32_t target = *slot + 1u;
	cellGcmSetWriteBackEndLabel(ctx, LABEL_SYNC, target);
	cellGcmFlush(ctx);
	uint64_t t0 = (uint64_t)sys_time_get_system_time();
	while (cellGcmReadLabelOrdered(slot) != target) {
		if ((uint64_t)sys_time_get_system_time() - t0 > WAIT_US) {
			g_hang = 1;
			return 0;
		}
		usleep(30);
	}
	return 1;
}

/* ---- display init (as shader-readback) ---- */

static u32 display_pitch, display_w, display_h, disp_depth_offset;

static int init_screen(void *host_addr, uint32_t size)
{
	videoState state;
	videoConfiguration vcfg;
	videoResolution res;

	if (cellGcmInit(CB_SIZE, size, host_addr) != 0) return 0;
	if (videoGetState(0, 0, &state) != 0 || state.state != 0) return 0;
	if (videoGetResolution(state.displayMode.resolution, &res) != 0) return 0;

	memset(&vcfg, 0, sizeof(vcfg));
	vcfg.resolution = state.displayMode.resolution;
	vcfg.format     = VIDEO_BUFFER_FORMAT_XRGB;
	vcfg.pitch      = res.width * sizeof(uint32_t);
	vcfg.aspect     = state.displayMode.aspect;

	if (!wait_rsx_idle(CELL_GCM_CURRENT)) return 0;
	if (videoConfigure(0, &vcfg, NULL, 0) != 0) return 0;
	if (videoGetState(0, 0, &state) != 0) return 0;

	cellGcmSetFlipMode(GCM_FLIP_VSYNC);
	CellGcmConfig cfg;
	cellGcmGetConfiguration(&cfg);
	g_local_heap = (u32)(uintptr_t)cfg.localAddress;

	display_w = res.width;
	display_h = res.height;
	display_pitch = res.width * sizeof(uint32_t);
	void *dd = local_align(64, display_h * display_pitch);
	cellGcmAddressToOffset(dd, &disp_depth_offset);
	cellGcmResetFlipStatus();
	return 1;
}

static int make_buffer(u32 *offset, int id)
{
	u32 size = display_pitch * display_h;
	void *p = local_align(64, size);
	if (!p || cellGcmAddressToOffset(p, offset) != 0) return 0;
	return cellGcmSetDisplayBuffer((uint8_t)id, *offset, display_pitch, display_w, display_h) == 0;
}

static void set_rt_surface(CellGcmContextData *ctx, u32 color_off, u32 depth_off, u32 pitch, u16 w, u16 h)
{
	CellGcmSurface sf;
	memset(&sf, 0, sizeof(sf));
	sf.colorFormat      = GCM_SURFACE_A8R8G8B8;
	sf.colorTarget      = GCM_SURFACE_TARGET_0;
	sf.colorLocation[0] = GCM_LOCATION_RSX;
	sf.colorOffset[0]   = color_off;
	sf.colorPitch[0]    = pitch;
	sf.colorLocation[1] = GCM_LOCATION_RSX;
	sf.colorLocation[2] = GCM_LOCATION_RSX;
	sf.colorLocation[3] = GCM_LOCATION_RSX;
	sf.colorPitch[1]    = 64;
	sf.colorPitch[2]    = 64;
	sf.colorPitch[3]    = 64;
	sf.depthFormat      = GCM_SURFACE_ZETA_Z24S8;
	sf.depthLocation    = GCM_LOCATION_RSX;
	sf.depthOffset      = depth_off;
	sf.depthPitch       = pitch;
	sf.type             = GCM_SURFACE_TYPE_LINEAR;
	sf.antiAlias        = GCM_SURFACE_CENTER_1;
	sf.width            = w;
	sf.height           = h;
	cellGcmSetSurface(ctx, &sf);
}

static void set_draw_env(CellGcmContextData *ctx, u16 w, u16 h)
{
	cellGcmSetColorMask(ctx, GCM_COLOR_MASK_R | GCM_COLOR_MASK_G | GCM_COLOR_MASK_B | GCM_COLOR_MASK_A);
	cellGcmSetColorMaskMrt(ctx, 0);
	float scale[4]  = { w * 0.5f, h * -0.5f, 0.5f, 0.0f };
	float offset[4] = { w * 0.5f, h *  0.5f, 0.5f, 0.0f };
	cellGcmSetViewport(ctx, 0, 0, w, h, 0.0f, 1.0f, scale, offset);
	cellGcmSetScissor(ctx, 0, 0, w, h);
	cellGcmSetDepthTestEnable(ctx, GCM_FALSE);
	cellGcmSetShadeModel(ctx, GCM_SHADE_MODEL_SMOOTH);
	cellGcmSetCullFaceEnable(ctx, GCM_FALSE);
	cellGcmSetBlendEnable(ctx, GCM_FALSE);
}

/* ---- the judged scene ---- */

static int pos_idx, col_idx;
/* ROUNDS regions of 4 quads x 4 vertices in local memory; round r draws
 * from region r.  Rewriting one region every round is fine on a retail
 * console, but RPCS3 then keeps drawing the bytes the region held at its
 * previous use (measured), so each round gets bytes no earlier round used. */
static vertex_t *vbuf;
static u32 vbuf_off;
static volatile u32 *g_readback;   /* GPU-written: always read volatile */
static u32 g_readback_off;

/* Colour channel of cell k in round r: an 8-bit value in [30, 229], so no
 * expectation can equal GPU_CLEAR_MARK (red 0x10) or CLEAR_SENTINEL. */
static unsigned chan(unsigned r, unsigned k, unsigned c)
{
	return 30u + (r * 37u + k * 61u + c * 23u + r * k * 7u) % 200u;
}

static u32 cell_argb(unsigned r, unsigned k)
{
	return 0xFF000000u | (chan(r, k, 0) << 16) | (chan(r, k, 1) << 8) | chan(r, k, 2);
}

static int cell_immediate(unsigned r, unsigned k) { return ((k + r) & 1u) == 0u; }

/* Cell k's quad corners in clip space: cells 0,1 on the top row (clip +y is
 * the top), 1,3 on the right.  Edges fall on pixel boundaries. */
static void cell_quad(unsigned k, float xy[4][2])
{
	float x0 = (k & 1u) ? 0.0f : -1.0f, y0 = (k & 2u) ? -1.0f : 0.0f;
	xy[0][0] = x0;        xy[0][1] = y0 + 1.0f;
	xy[1][0] = x0 + 1.0f; xy[1][1] = y0 + 1.0f;
	xy[2][0] = x0 + 1.0f; xy[2][1] = y0;
	xy[3][0] = x0;        xy[3][1] = y0;
}

static void draw_round(CellGcmContextData *ctx, unsigned r)
{
	for (unsigned k = 0; k < 4; k++) {
		float xy[4][2];
		cell_quad(k, xy);
		const float rgba[4] = { chan(r, k, 0) / 255.0f, chan(r, k, 1) / 255.0f, chan(r, k, 2) / 255.0f, 1.0f };
		if (cell_immediate(r, k)) {
			cellGcmSetVertexDataArray(ctx, (uint8_t)pos_idx, 0, 0, 0, CELL_GCM_VERTEX_F, CELL_GCM_LOCATION_LOCAL, 0);
			cellGcmSetVertexDataArray(ctx, (uint8_t)col_idx, 0, 0, 0, CELL_GCM_VERTEX_F, CELL_GCM_LOCATION_LOCAL, 0);
			cellGcmSetDrawBegin(ctx, CELL_GCM_PRIMITIVE_QUADS);
			for (unsigned v = 0; v < 4; v++) {
				const float pos[4] = { xy[v][0], xy[v][1], 0.0f, 1.0f };
				cellGcmSetVertexData4f(ctx, (uint8_t)col_idx, rgba);
				cellGcmSetVertexData4f(ctx, (uint8_t)pos_idx, pos);   /* position last: emits the vertex */
			}
			cellGcmSetDrawEnd(ctx);
		} else {
			const u32 base = vbuf_off + r * 16u * (u32)sizeof(vertex_t);
			cellGcmSetVertexDataArray(ctx, (uint8_t)pos_idx, 0, sizeof(vertex_t), 4, CELL_GCM_VERTEX_F,
			                          CELL_GCM_LOCATION_LOCAL, base + offsetof(vertex_t, pos));
			cellGcmSetVertexDataArray(ctx, (uint8_t)col_idx, 0, sizeof(vertex_t), 4, CELL_GCM_VERTEX_F,
			                          CELL_GCM_LOCATION_LOCAL, base + offsetof(vertex_t, col));
			cellGcmSetDrawArrays(ctx, CELL_GCM_PRIMITIVE_QUADS, 4u * k, 4);
		}
	}
}

/* CPU write of round r's array quads into region r; the GPU is idle here. */
static void fill_vbuf(unsigned r)
{
	for (unsigned k = 0; k < 4; k++) {
		float xy[4][2];
		cell_quad(k, xy);
		for (unsigned v = 0; v < 4; v++) {
			vertex_t *p = &vbuf[16u * r + 4u * k + v];
			p->pos[0] = xy[v][0]; p->pos[1] = xy[v][1]; p->pos[2] = 0.0f; p->pos[3] = 1.0f;
			p->col[0] = chan(r, k, 0) / 255.0f;
			p->col[1] = chan(r, k, 1) / 255.0f;
			p->col[2] = chan(r, k, 2) / 255.0f;
			p->col[3] = 1.0f;
		}
	}
	__asm__ __volatile__("sync" ::: "memory");
}

static int copy_rt(CellGcmContextData *ctx, u32 rt_off, u32 rt_pitch)
{
	cellGcmSetTransferImage(ctx, CELL_GCM_TRANSFER_LOCAL_TO_MAIN, g_readback_off, rt_pitch, 0, 0,
	                        rt_off, rt_pitch, 0, 0, RT_W, RT_H, 4);
	return wait_rsx_idle(ctx);
}

static int chan_ok(u32 got, u32 want, int shift)
{
	int d = (int)((got >> shift) & 0xff) - (int)((want >> shift) & 0xff);
	return d >= -TOLERANCE && d <= TOLERANCE;
}

/* Bad pixels of round r in the readback; prints the first few. */
static unsigned judge(unsigned r, u32 rt_pitch, unsigned *printed)
{
	unsigned bad = 0;
	for (unsigned py = 0; py < RT_H; py++)
		for (unsigned px = 0; px < RT_W; px++) {
			unsigned k = (py >= CELL ? 2u : 0u) + (px >= CELL ? 1u : 0u);
			u32 want = cell_argb(r, k);
			u32 got = g_readback[py * (rt_pitch / 4u) + px];
			if (chan_ok(got, want, 24) && chan_ok(got, want, 16) && chan_ok(got, want, 8) && chan_ok(got, want, 0))
				continue;
			if (*printed < 6) {
				printf("  round %u cell %u (%s) pixel (%u,%u): got 0x%08x want 0x%08x\n", r, k,
				       cell_immediate(r, k) ? "immediate" : "array", px, py, got, want);
				++*printed;
			}
			++bad;
		}
	return bad;
}

int main(void)
{
	printf("gcm-immediate-draw: %u rounds\n", ROUNDS);
	sys_addr_t host_addr = 0;
	if (gcm_host_buffer_alloc(HOST_SIZE, &host_addr) != 0 || !init_screen((void *)(uintptr_t)host_addr, HOST_SIZE)) {
		printf("gcm-immediate-draw: init failed\nIMMEDIATE_DRAW_FAIL\n");
		return 1;
	}
	CellGcmContextData *ctx = (CellGcmContextData *)gCellGcmCurrentContext;

	u32 buf_off[MAX_BUFFERS];
	for (int i = 0; i < MAX_BUFFERS; i++)
		if (!make_buffer(&buf_off[i], i)) {
			printf("gcm-immediate-draw: buffer init failed\nIMMEDIATE_DRAW_FAIL\n");
			return 1;
		}
	set_rt_surface(ctx, buf_off[0], disp_depth_offset, display_pitch, (u16)display_w, (u16)display_h);
	if (!wait_rsx_idle(ctx)) { printf("gcm-immediate-draw: first wait timed out\nIMMEDIATE_DRAW_FAIL\n"); return 1; }

	CGprogram vpo = (CGprogram)imm_vp_vpo, fpo = (CGprogram)imm_fp_fpo;
	void *vp_ucode, *fp_blob;
	u32 vpsize = 0, fpsize = 0, fp_off = 0;
	cellGcmCgInitProgram(vpo);
	cellGcmCgGetUCode(vpo, &vp_ucode, &vpsize);
	CGparameter pp = cellGcmCgGetNamedParameter(vpo, "in_position");
	CGparameter cp = cellGcmCgGetNamedParameter(vpo, "in_color");
	if (!pp || !cp) { printf("gcm-immediate-draw: vertex inputs not found\nIMMEDIATE_DRAW_FAIL\n"); return 1; }
	pos_idx = (int)cellGcmCgGetParameterResource(vpo, pp) - CG_ATTR0;
	col_idx = (int)cellGcmCgGetParameterResource(vpo, cp) - CG_ATTR0;
	cellGcmCgInitProgram(fpo);
	cellGcmCgGetUCode(fpo, &fp_blob, &fpsize);
	void *fp_ucode = local_align(64, fpsize);
	memcpy(fp_ucode, fp_blob, fpsize);
	cellGcmAddressToOffset(fp_ucode, &fp_off);

	vbuf = (vertex_t *)local_align(128, ROUNDS * 16u * (u32)sizeof(vertex_t));
	cellGcmAddressToOffset(vbuf, &vbuf_off);
	g_readback = (volatile u32 *)((char *)(uintptr_t)host_addr + HOST_SIZE - (64 * 1024));
	u32 rt_pitch = RT_W * 4;
	void *rt = local_align(64, rt_pitch * RT_H), *rt_depth = local_align(64, rt_pitch * RT_H);
	u32 rt_off = 0, rt_depth_off = 0;
	if (cellGcmAddressToOffset((void *)(uintptr_t)g_readback, &g_readback_off) != 0 || cellGcmAddressToOffset(rt, &rt_off) != 0 ||
	    cellGcmAddressToOffset(rt_depth, &rt_depth_off) != 0) {
		printf("gcm-immediate-draw: offsets failed\nIMMEDIATE_DRAW_FAIL\n");
		return 1;
	}

	set_rt_surface(ctx, rt_off, rt_depth_off, rt_pitch, RT_W, RT_H);
	set_draw_env(ctx, RT_W, RT_H);
	cellGcmSetVertexProgram(ctx, vpo, vp_ucode);
	cellGcmCgUploadInternalConsts(ctx, vpo);
	cellGcmSetFragmentProgram(ctx, fpo, fp_off);

	unsigned bad_rounds = 0, bad_pixels = 0, printed = 0, warm_tries = 1;
	for (unsigned r = 0; r < ROUNDS && !g_hang; r++) {
		fill_vbuf(r);
		for (u32 i = 0; i < (rt_pitch / 4u) * RT_H; i++) g_readback[i] = CLEAR_SENTINEL;
		cellGcmSetClearColor(ctx, GPU_CLEAR_MARK);
		cellGcmSetClearSurface(ctx, GCM_CLEAR_R | GCM_CLEAR_G | GCM_CLEAR_B | GCM_CLEAR_A);
		/* New vertex data was written: invalidate the vertex cache before
		 * drawing from it. */
		cellGcmSetInvalidateVertexCache(ctx);
		draw_round(ctx, r);
		if (!wait_rsx_idle(ctx) || !copy_rt(ctx, rt_off, rt_pitch)) break;
		/* RPCS3 skips draws whose shaders are still compiling on a cold
		 * cache: in round 0 only, redraw until a cell is drawn. */
		while (r == 0 && warm_tries < 10 && g_readback[0] == GPU_CLEAR_MARK) {
			usleep(200000);
			draw_round(ctx, r);
			if (!wait_rsx_idle(ctx) || !copy_rt(ctx, rt_off, rt_pitch)) break;
			++warm_tries;
		}
		unsigned bad = judge(r, rt_pitch, &printed);
		if (bad) { ++bad_rounds; bad_pixels += bad; }
	}

	if (warm_tries > 1) printf("gcm-immediate-draw: round 0 drawn %u times (shader warm-up)\n", warm_tries);
	if (g_hang) {
		printf("gcm-immediate-draw: a GPU wait passed its deadline\nIMMEDIATE_DRAW_FAIL\n");
		return 1;
	}
	printf("gcm-immediate-draw: %u of %u rounds bad, %u bad pixels\n", bad_rounds, ROUNDS, bad_pixels);
	printf("%s\n", bad_rounds ? "IMMEDIATE_DRAW_FAIL" : "IMMEDIATE_DRAW_OK");
	return bad_rounds ? 1 : 0;
}
