/*
 * hello-ppu-gcm-measure - command segments sized exactly with
 * cellGcm<X>MeasureSize, then CALLed.
 *
 * Each round builds one frame as a separate command segment in main memory:
 * surface, colour mask, viewport, scissor, vertex and fragment program,
 * clear colour and clear, vertex-cache invalidate, two vertex arrays, one
 * quad draw of 1 to 4 cells, a back-end label and a RETURN.  The segment's
 * size is the sum of the commands' MeasureSize; the segment gets exactly
 * that many words, and is written through a context whose end is the
 * measured size and whose callback records any call.  The round checks that
 * the context ends exactly at the measured size, the callback never ran and
 * the guard words after the segment are untouched; then the main command
 * buffer CALLs the segment, and every pixel of the 64x64 target is judged
 * (drawn cells in that round's colours, the rest the clear colour).
 *
 * Prints MEASURE_SAMPLE_OK, or MEASURE_SAMPLE_FAIL with the first problems;
 * every GPU wait has a two-second deadline.
 */

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "../../common/gcm_host_buffer.h"

#include <ppu-types.h>
#include <sys/process.h>
#include <sys/sys_time.h>
#include <sysutil/video.h>
#include <cell/gcm.h>

#include "vpshader_vpo.h"
#include "fpshader_fpo.h"

SYS_PROCESS_PARAM(1001, 0x100000);

#define CB_SIZE        0x100000
#define HOST_SIZE      (16 * 1024 * 1024)
#define LABEL_SYNC     217           /* application labels (docs/gcm-labels.md) */
#define LABEL_SEG      218
#define WAIT_US        2000000ull
#define RT_W           64
#define RT_H           64
#define CELL           32
#define ROUNDS         32
#define SEG_STRIDE     0x1000u       /* one segment region per round (bytes) */
#define SEG_OFFSET     0x400000u     /* segments start 4 MiB into the host buffer */
#define GUARD_WORDS    16u
#define SENT           0xa5a5a5a5u
#define CLEAR_COLOR    0xFF102030u
#define CLEAR_SENTINEL 0xFF000000u
#define TOLERANCE      2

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

static int wait_label(u32 index, u32 target)
{
	vu32 *slot = (vu32 *)cellGcmGetLabelAddress((uint8_t)index);
	uint64_t t0 = (uint64_t)sys_time_get_system_time();
	while (cellGcmReadLabelOrdered(slot) != target) {
		if ((uint64_t)sys_time_get_system_time() - t0 > WAIT_US) { g_hang = 1; return 0; }
		usleep(30);
	}
	return 1;
}

/* Fresh-token idle wait: a value the label cannot already hold. */
static int wait_rsx_idle(CellGcmContextData *ctx)
{
	vu32 *slot = (vu32 *)cellGcmGetLabelAddress(LABEL_SYNC);
	u32 target = *slot + 1u;
	cellGcmSetWriteBackEndLabel(ctx, LABEL_SYNC, target);
	cellGcmFlush(ctx);
	return wait_label(LABEL_SYNC, target);
}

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

/* ---- the frame segment ---- */

static CGprogram vpo, fpo;
static void *vp_ucode;
static u32 fp_off;
static int pos_idx, col_idx;
static vertex_t *vbuf;            /* ROUNDS regions of 16 vertices, local memory */
static u32 vbuf_off;
static CellGcmSurface rt_surface;
static volatile u32 *g_readback;
static u32 g_readback_off;

static unsigned chan(unsigned r, unsigned k, unsigned c)
{
	return 30u + (r * 41u + k * 67u + c * 29u + r * k * 5u) % 200u;
}
static u32 cell_argb(unsigned r, unsigned k)
{
	return 0xFF000000u | (chan(r, k, 0) << 16) | (chan(r, k, 1) << 8) | chan(r, k, 2);
}
static unsigned cells_in(unsigned r) { return 1u + r % 4u; }

static void fill_vbuf(unsigned r)
{
	for (unsigned k = 0; k < 4; k++) {
		float x0 = (k & 1u) ? 0.0f : -1.0f, y0 = (k & 2u) ? -1.0f : 0.0f;
		const float xy[4][2] = { { x0, y0 + 1.0f }, { x0 + 1.0f, y0 + 1.0f }, { x0 + 1.0f, y0 }, { x0, y0 } };
		for (unsigned v = 0; v < 4; v++) {
			vertex_t *p = &vbuf[16u * r + 4u * k + v];
			p->pos[0] = xy[v][0]; p->pos[1] = xy[v][1]; p->pos[2] = 0.0f; p->pos[3] = 1.0f;
			p->col[0] = chan(r, k, 0) / 255.0f; p->col[1] = chan(r, k, 1) / 255.0f;
			p->col[2] = chan(r, k, 2) / 255.0f; p->col[3] = 1.0f;
		}
	}
	__asm__ __volatile__("sync" ::: "memory");
}

static const float vp_scale[4]  = { RT_W * 0.5f, RT_H * -0.5f, 0.5f, 0.0f };
static const float vp_offset[4] = { RT_W * 0.5f, RT_H *  0.5f, 0.5f, 0.0f };

/* The frame's words, from the commands' MeasureSize. */
static u32 measure_frame(unsigned r, u32 seg_token)
{
	const u32 base = vbuf_off + r * 16u * (u32)sizeof(vertex_t);
	u32 n = 0;
	n = cellGcmSetSurfaceMeasureSize(n, &rt_surface);
	n = cellGcmSetColorMaskMeasureSize(n, CELL_GCM_COLOR_MASK_R | CELL_GCM_COLOR_MASK_G | CELL_GCM_COLOR_MASK_B | CELL_GCM_COLOR_MASK_A);
	n = cellGcmSetViewportMeasureSize(n, 0, 0, RT_W, RT_H, 0.0f, 1.0f, vp_scale, vp_offset);
	n = cellGcmSetScissorMeasureSize(n, 0, 0, RT_W, RT_H);
	n = cellGcmSetVertexProgramMeasureSize(n, vpo, vp_ucode);
	n = cellGcmSetFragmentProgramMeasureSize(n, fpo, fp_off);
	n = cellGcmSetClearColorMeasureSize(n, CLEAR_COLOR);
	n = cellGcmSetClearSurfaceMeasureSize(n, CELL_GCM_CLEAR_R | CELL_GCM_CLEAR_G | CELL_GCM_CLEAR_B | CELL_GCM_CLEAR_A);
	n = cellGcmSetInvalidateVertexCacheMeasureSize(n);
	n = cellGcmSetVertexDataArrayMeasureSize(n, (uint8_t)pos_idx, 0, sizeof(vertex_t), 4, CELL_GCM_VERTEX_F,
	                                         CELL_GCM_LOCATION_LOCAL, base + offsetof(vertex_t, pos));
	n = cellGcmSetVertexDataArrayMeasureSize(n, (uint8_t)col_idx, 0, sizeof(vertex_t), 4, CELL_GCM_VERTEX_F,
	                                         CELL_GCM_LOCATION_LOCAL, base + offsetof(vertex_t, col));
	n = cellGcmSetDrawArraysMeasureSize(n, CELL_GCM_PRIMITIVE_QUADS, 0, 4u * cells_in(r));
	n = cellGcmSetWriteBackEndLabelMeasureSize(n, LABEL_SEG, seg_token);
	n = cellGcmSetReturnCommandMeasureSize(n);
	return n;
}

static void write_frame(CellGcmContextData *c, unsigned r, u32 seg_token)
{
	const u32 base = vbuf_off + r * 16u * (u32)sizeof(vertex_t);
	cellGcmSetSurface(c, &rt_surface);
	cellGcmSetColorMask(c, CELL_GCM_COLOR_MASK_R | CELL_GCM_COLOR_MASK_G | CELL_GCM_COLOR_MASK_B | CELL_GCM_COLOR_MASK_A);
	cellGcmSetViewport(c, 0, 0, RT_W, RT_H, 0.0f, 1.0f, vp_scale, vp_offset);
	cellGcmSetScissor(c, 0, 0, RT_W, RT_H);
	cellGcmSetVertexProgram(c, vpo, vp_ucode);
	cellGcmSetFragmentProgram(c, fpo, fp_off);
	cellGcmSetClearColor(c, CLEAR_COLOR);
	cellGcmSetClearSurface(c, CELL_GCM_CLEAR_R | CELL_GCM_CLEAR_G | CELL_GCM_CLEAR_B | CELL_GCM_CLEAR_A);
	cellGcmSetInvalidateVertexCache(c);
	cellGcmSetVertexDataArray(c, (uint8_t)pos_idx, 0, sizeof(vertex_t), 4, CELL_GCM_VERTEX_F,
	                          CELL_GCM_LOCATION_LOCAL, base + offsetof(vertex_t, pos));
	cellGcmSetVertexDataArray(c, (uint8_t)col_idx, 0, sizeof(vertex_t), 4, CELL_GCM_VERTEX_F,
	                          CELL_GCM_LOCATION_LOCAL, base + offsetof(vertex_t, col));
	cellGcmSetDrawArrays(c, CELL_GCM_PRIMITIVE_QUADS, 0, 4u * cells_in(r));
	cellGcmSetWriteBackEndLabel(c, LABEL_SEG, seg_token);
	cellGcmSetReturnCommand(c);
}

static int seg_callbacks;
static int32_t seg_callback(CellGcmContextData *c, uint32_t n) { (void)c; (void)n; ++seg_callbacks; return -1; }

static int chan_ok(u32 got, u32 want, int shift)
{
	int d = (int)((got >> shift) & 0xff) - (int)((want >> shift) & 0xff);
	return d >= -TOLERANCE && d <= TOLERANCE;
}

static unsigned judge(unsigned r, unsigned *printed)
{
	unsigned bad = 0;
	for (unsigned py = 0; py < RT_H; py++)
		for (unsigned px = 0; px < RT_W; px++) {
			unsigned k = (py >= CELL ? 2u : 0u) + (px >= CELL ? 1u : 0u);
			u32 want = k < cells_in(r) ? cell_argb(r, k) : CLEAR_COLOR;
			u32 got = g_readback[py * RT_W + px];
			if (chan_ok(got, want, 24) && chan_ok(got, want, 16) && chan_ok(got, want, 8) && chan_ok(got, want, 0))
				continue;
			if (*printed < 6) {
				printf("  round %u cell %u pixel (%u,%u): got 0x%08x want 0x%08x\n", r, k, px, py, got, want);
				++*printed;
			}
			++bad;
		}
	return bad;
}

int main(void)
{
	printf("hello-ppu-gcm-measure: %u rounds\n", ROUNDS);
	sys_addr_t host_addr = 0;
	if (gcm_host_buffer_alloc(HOST_SIZE, &host_addr) != 0 || !init_screen((void *)(uintptr_t)host_addr, HOST_SIZE)) {
		printf("hello-ppu-gcm-measure: init failed\nMEASURE_SAMPLE_FAIL\n");
		return 1;
	}
	CellGcmContextData *ctx = (CellGcmContextData *)gCellGcmCurrentContext;
	uint8_t *host = (uint8_t *)(uintptr_t)host_addr;

	vpo = (CGprogram)vpshader_vpo;
	fpo = (CGprogram)fpshader_fpo;
	void *fp_blob;
	u32 vpsize = 0, fpsize = 0;
	cellGcmCgInitProgram(vpo);
	cellGcmCgGetUCode(vpo, &vp_ucode, &vpsize);
	CGparameter pp = cellGcmCgGetNamedParameter(vpo, "in_position");
	CGparameter cp = cellGcmCgGetNamedParameter(vpo, "in_color");
	if (!pp || !cp) { printf("hello-ppu-gcm-measure: vertex inputs not found\nMEASURE_SAMPLE_FAIL\n"); return 1; }
	pos_idx = (int)cellGcmCgGetParameterResource(vpo, pp) - CG_ATTR0;
	col_idx = (int)cellGcmCgGetParameterResource(vpo, cp) - CG_ATTR0;
	cellGcmCgInitProgram(fpo);
	cellGcmCgGetUCode(fpo, &fp_blob, &fpsize);
	void *fp_ucode = local_align(64, fpsize);
	memcpy(fp_ucode, fp_blob, fpsize);
	cellGcmAddressToOffset(fp_ucode, &fp_off);

	vbuf = (vertex_t *)local_align(128, ROUNDS * 16u * (u32)sizeof(vertex_t));
	cellGcmAddressToOffset(vbuf, &vbuf_off);
	void *rt = local_align(64, RT_W * 4 * RT_H), *rt_depth = local_align(64, RT_W * 4 * RT_H);
	u32 rt_off = 0, rt_depth_off = 0;
	g_readback = (volatile u32 *)(host + HOST_SIZE - (64 * 1024));
	if (cellGcmAddressToOffset(rt, &rt_off) != 0 || cellGcmAddressToOffset(rt_depth, &rt_depth_off) != 0 ||
	    cellGcmAddressToOffset((void *)(uintptr_t)g_readback, &g_readback_off) != 0) {
		printf("hello-ppu-gcm-measure: offsets failed\nMEASURE_SAMPLE_FAIL\n");
		return 1;
	}
	memset(&rt_surface, 0, sizeof rt_surface);
	rt_surface.colorFormat = CELL_GCM_SURFACE_A8R8G8B8;
	rt_surface.colorTarget = CELL_GCM_SURFACE_TARGET_0;
	for (int i = 0; i < 4; i++) { rt_surface.colorLocation[i] = CELL_GCM_LOCATION_LOCAL; rt_surface.colorPitch[i] = 64; }
	rt_surface.colorOffset[0] = rt_off;
	rt_surface.colorPitch[0] = RT_W * 4;
	rt_surface.depthFormat = CELL_GCM_SURFACE_Z24S8;
	rt_surface.depthLocation = CELL_GCM_LOCATION_LOCAL;
	rt_surface.depthOffset = rt_depth_off;
	rt_surface.depthPitch = RT_W * 4;
	rt_surface.type = CELL_GCM_SURFACE_PITCH;
	rt_surface.antiAlias = CELL_GCM_SURFACE_CENTER_1;
	rt_surface.width = RT_W;
	rt_surface.height = RT_H;
	cellGcmCgUploadInternalConsts(ctx, vpo);
	cellGcmSetDepthTestEnable(ctx, CELL_GCM_FALSE);
	cellGcmSetCullFaceEnable(ctx, CELL_GCM_FALSE);
	cellGcmSetBlendEnable(ctx, CELL_GCM_FALSE);
	cellGcmSetShadeModel(ctx, CELL_GCM_SMOOTH);

	vu32 *seg_label = (vu32 *)cellGcmGetLabelAddress(LABEL_SEG);
	unsigned bad_rounds = 0, size_failures = 0, printed = 0, min_words = ~0u, max_words = 0;
	for (unsigned r = 0; r < ROUNDS && !g_hang; r++) {
		fill_vbuf(r);
		const u32 token = *seg_label + 1u;
		const u32 words = measure_frame(r, token);
		if (words < min_words) min_words = words;
		if (words > max_words) max_words = words;
		uint32_t *seg = (uint32_t *)(host + SEG_OFFSET + r * SEG_STRIDE);
		if ((words + GUARD_WORDS) * 4u > SEG_STRIDE) {
			printf("hello-ppu-gcm-measure: round %u measured %u words, more than a segment holds\n", r, words);
			++size_failures;
			break;
		}
		for (u32 i = 0; i < words + GUARD_WORDS; i++) seg[i] = SENT;
		CellGcmContextData sc;
		sc.begin = sc.current = seg;
		sc.end = seg + words;
		sc.callback = seg_callback;
		seg_callbacks = 0;
		write_frame(&sc, r, token);
		int guard_ok = 1;
		for (u32 i = 0; i < GUARD_WORDS; i++) guard_ok &= seg[words + i] == SENT;
		const u32 used = (u32)(sc.current - seg);
		if (used != words || seg_callbacks || !guard_ok) {
			if (printed < 6) {
				printf("  round %u: measured %u words, wrote %u, %d callback(s), guard %s\n", r, words, used,
				       seg_callbacks, guard_ok ? "intact" : "overwritten");
				++printed;
			}
			++size_failures;
			continue;
		}
		__asm__ __volatile__("sync" ::: "memory");
		u32 seg_off = 0;
		cellGcmAddressToOffset(seg, &seg_off);
		for (u32 i = 0; i < RT_W * RT_H; i++) g_readback[i] = CLEAR_SENTINEL;
		cellGcmSetCallCommand(ctx, seg_off);
		cellGcmFlush(ctx);
		if (!wait_label(LABEL_SEG, token)) break;
		cellGcmSetTransferImage(ctx, CELL_GCM_TRANSFER_LOCAL_TO_MAIN, g_readback_off, RT_W * 4, 0, 0,
		                        rt_off, RT_W * 4, 0, 0, RT_W, RT_H, 4);
		if (!wait_rsx_idle(ctx)) break;
		if (judge(r, &printed)) ++bad_rounds;
	}

	if (g_hang) {
		printf("hello-ppu-gcm-measure: a GPU wait passed its deadline\nMEASURE_SAMPLE_FAIL\n");
		return 1;
	}
	printf("hello-ppu-gcm-measure: segments %u..%u words; %u size failures, %u bad rounds\n", min_words, max_words,
	       size_failures, bad_rounds);
	const int ok = !size_failures && !bad_rounds;
	printf("%s\n", ok ? "MEASURE_SAMPLE_OK" : "MEASURE_SAMPLE_FAIL");
	return ok ? 0 : 1;
}
