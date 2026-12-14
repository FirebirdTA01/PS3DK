/*
 * hello-ppu-fp-register-bench - what does one fragment register cost?
 *
 * A fragment program's register count limits how many fragments the RSX
 * keeps in flight, and fragments in flight are what hide texture latency.
 * The shader compiler sometimes has to choose between a program with fewer
 * registers and one with fewer instructions; this bench measures the
 * exchange rate on the console.
 *
 * Method: the register count a program declares is a byte in its header,
 * and cellGcmSetFragmentProgram writes it into the FP control word on every
 * call.  The bench keeps each program's instructions fixed and raises only
 * that byte (never below what the program uses), so any change in time is
 * the cost of the registers alone.  The ALU programs differ only in loop
 * body length, which gives the cost of an instruction at a fixed register
 * count.
 *
 * Each measurement draws DRAWS full-surface quads between two GPU
 * timestamps; the (shader, registers) grid is walked REPS times in
 * interleaved order and the median is reported.  Output, one line per row:
 *   FRB shader=<name> instr=<static> native_regs=<n> regs=<r> rep=<k> ns=<t>
 *   FRB-MED shader=<name> regs=<r> ns=<median> ps_per_px=<median per pixel>
 *
 * GCM setup is hello-ppu-cellgcm-state-tour's, which runs cleanly on the
 * console: its surface fields and formats (linear A8R8G8B8 colour +
 * Z24S8 depth in local memory, no display buffers, no flip), its bounded
 * label-idle wait on the application label block, its vertex format
 * (2-float NDC position + UV arrays) and output mask, its texture setup,
 * and its "everything off" state.  Deviations, each needed by the
 * measurement:
 *   1. surface 512x512 instead of 64x64, so a draw is long enough to time;
 *   2. a 512x512 hashed texture instead of 1x1, so fetches miss the cache
 *      and have latency to hide (wrap addressing, linear filter);
 *   3. the bench's own programs (vertex: position + UV; fragment: ALU
 *      loops and texture fetches), and the declared register count
 *      rewritten between draws, within what the shader compiler emits;
 *   4. two GPU timestamps per measurement, in the application report
 *      block (CELL_GCM_REPORT_APP_FIRST..), read after the idle wait;
 *   5. the fragment uniforms k and c set once at load.
 * Every wait is bounded; on a timeout the bench stops and prints
 * FRB EXIT error without further GPU work.
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stddef.h>
#include <malloc.h>
#include <unistd.h>

#include <ppu-types.h>
#include <sys/process.h>
#include <cell/gcm.h>
#include <cell/gcm/ps3tc_gcm_labels.h>
#include <cell/sysutil.h>
#include <Cg/cg.h>
#include <Cg/cgBinary.h>
#include "../../common/gcm_host_buffer.h"

#include "vp_quad_vpo.h"
#include "fp_alu_b1_fpo.h"
#include "fp_alu_b2_fpo.h"
#include "fp_alu_b4_fpo.h"
#include "fp_tex4_fpo.h"
#include "fp_texdep4_fpo.h"
#include "fp_texalu_fpo.h"

SYS_PROCESS_PARAM(1001, 0x100000);

/* ---- surface and texture (deviations 1 and 2) ---- */
#define SURF_W          512
#define SURF_H          512
#define SURF_PITCH      (SURF_W * 4u)     /* RGBA8 colour and Z24S8 depth share 4 B/px */
#define TEX_W           512
#define TEX_H           512
#define TEX_PITCH       (TEX_W * 4u)

#define CB_SIZE         0x40000
#define HOST_HEAP_SIZE  (8 * 1024 * 1024)

#define LABEL_INDEX     CELL_GCM_LABEL_APP_FIRST
#define REPORT_TS_START (CELL_GCM_REPORT_APP_FIRST + 0u)
#define REPORT_TS_END   (CELL_GCM_REPORT_APP_FIRST + 1u)
#define SENTINEL_U64    0xDEADBEEFDEADBEEFULL

#define DRAWS           16
#define REPS            5
/* Declared register counts swept.  The cap stays below what the shader
 * compiler itself emits (it refuses 48 encoded registers), so every value
 * is one a shipped program can declare. */
static const uint8_t k_regs[] = { 2, 3, 4, 5, 6, 8, 10, 12, 16, 20, 24, 32 };
#define NREGS ((int)(sizeof(k_regs) / sizeof(k_regs[0])))

typedef struct {
	const char              *name;
	const unsigned char     *blob;
	const unsigned int      *size;
	int                      uses_tex;
	CGprogram                prog;        /* writable copy of the embedded program */
	CgBinaryFragmentProgram *hdr;         /* its header, inside the copy */
	uint32_t                 offset;      /* ucode in local memory */
	uint8_t                  native_regs;
} shader_t;

static shader_t g_sh[] = {
	{ "alu_b1",  fp_alu_b1_fpo,  &fp_alu_b1_fpo_size,  0, 0, 0, 0, 0 },
	{ "alu_b2",  fp_alu_b2_fpo,  &fp_alu_b2_fpo_size,  0, 0, 0, 0, 0 },
	{ "alu_b4",  fp_alu_b4_fpo,  &fp_alu_b4_fpo_size,  0, 0, 0, 0, 0 },
	{ "tex4",    fp_tex4_fpo,    &fp_tex4_fpo_size,    1, 0, 0, 0, 0 },
	{ "texdep4", fp_texdep4_fpo, &fp_texdep4_fpo_size, 1, 0, 0, 0, 0 },
	{ "texalu",  fp_texalu_fpo,  &fp_texalu_fpo_size,  1, 0, 0, 0, 0 },
};
#define NSH ((int)(sizeof(g_sh) / sizeof(g_sh[0])))

static uint64_t g_ns[NSH][NREGS][REPS];

/* Local-memory bump allocator (as in the state tour). */
static uint32_t g_local_heap;
static void *local_align(uint32_t align, uint32_t size)
{
	uint32_t sz = (size + 0x3ffu) & ~0x3ffu;
	g_local_heap = (g_local_heap + align - 1u) & ~(align - 1u);
	void *p = (void *)(uintptr_t)g_local_heap;
	g_local_heap += sz;
	return p;
}

static volatile int g_quit;
static void on_sysutil(uint64_t status, uint64_t param, void *userdata)
{
	(void)param;
	(void)userdata;
	if (status == CELL_SYSUTIL_REQUEST_EXITGAME)
		g_quit = 1;
}

/* The state tour's bounded label-idle wait (application label block,
 * back-end write + wait, value compared for equality).  The longest
 * measurement is well under a second; 10 s of 10 us polls means a hang. */
static uint32_t g_label = 1;
static int g_aborted;
static int wait_idle(CellGcmContextData *ctx)
{
	if (g_aborted)
		return 0;
	uint32_t target = g_label++;
	cellGcmSetWriteBackEndLabel(ctx, (uint8_t)LABEL_INDEX, target);
	cellGcmSetWaitLabel(ctx, (uint8_t)LABEL_INDEX, target);
	cellGcmFlush(ctx);
	for (uint32_t i = 0; i < 1000000u; ++i) {
		/* Ordered read: the sync after the load keeps the report reads that
		 * follow a passed wait from being satisfied before it. */
		if (cellGcmReadLabelOrdered((const volatile uint32_t *)
		                            cellGcmGetLabelAddress((uint8_t)LABEL_INDEX)) == target)
			return 1;
		usleep(10);
	}
	printf("FRB ERROR: timeout waiting on label %u (target %u); stopping\n",
	       (unsigned)LABEL_INDEX, (unsigned)target);
	g_aborted = 1;
	return 0;
}

static uint32_t *g_color;
static uint32_t  g_color_offset;
static uint32_t *g_depth;
static uint32_t  g_depth_offset;
static uint32_t  g_tex_offset;

static CGprogram g_vp;
static void     *g_vp_ucode;
static int       g_position_attr;
static int       g_uv_attr;

/* The state tour's vertex layout, minus the colour it does not need here. */
typedef struct {
	float pos[2];
	float uv[2];
} vertex_t;
static vertex_t *g_vb;
static uint32_t  g_vb_offset;

static int init_rsx(void *host_addr)
{
	CellGcmConfig cfg;
	if (cellGcmInit(CB_SIZE, HOST_HEAP_SIZE, host_addr) != 0) {
		printf("FRB ERROR: cellGcmInit failed\n");
		return 0;
	}
	cellGcmGetConfiguration(&cfg);
	g_local_heap = (uint32_t)(uintptr_t)cfg.localAddress;

	g_color = (uint32_t *)local_align(64, SURF_PITCH * SURF_H);
	g_depth = (uint32_t *)local_align(64, SURF_PITCH * SURF_H);
	if (cellGcmAddressToOffset(g_color, &g_color_offset) != 0) return 0;
	if (cellGcmAddressToOffset(g_depth, &g_depth_offset) != 0) return 0;

	/* Texture: a hashed pattern, so neighbouring fetches are not one texel. */
	uint32_t *tex = (uint32_t *)local_align(64, TEX_PITCH * TEX_H);
	for (uint32_t y = 0; y < TEX_H; ++y)
		for (uint32_t x = 0; x < TEX_W; ++x) {
			uint32_t h = (x * 0x9E3779B1u) ^ (y * 0x85EBCA77u);
			tex[y * TEX_W + x] = h ^ (h >> 15);
		}
	if (cellGcmAddressToOffset(tex, &g_tex_offset) != 0) return 0;

	/* One full-surface quad, CCW as in the state tour; UV spans 0..1. */
	g_vb = (vertex_t *)local_align(64, 4 * sizeof(vertex_t));
	static const float q[4][2] = { { -1.0f, -1.0f }, { 1.0f, -1.0f }, { 1.0f, 1.0f }, { -1.0f, 1.0f } };
	for (int i = 0; i < 4; ++i) {
		g_vb[i].pos[0] = q[i][0];
		g_vb[i].pos[1] = q[i][1];
		g_vb[i].uv[0]  = q[i][0] * 0.5f + 0.5f;
		g_vb[i].uv[1]  = q[i][1] * 0.5f + 0.5f;
	}
	if (cellGcmAddressToOffset(g_vb, &g_vb_offset) != 0) return 0;
	return 1;
}

static int init_shaders(CellGcmContextData *ctx)
{
	uint32_t vpsize = 0;
	g_vp = (CGprogram)vp_quad_vpo;
	cellGcmCgInitProgram(g_vp);
	cellGcmCgGetUCode(g_vp, &g_vp_ucode, &vpsize);
	CGparameter pos = cellGcmCgGetNamedParameter(g_vp, "in_position");
	CGparameter uv  = cellGcmCgGetNamedParameter(g_vp, "in_uv");
	g_position_attr = pos ? (int)cellGcmCgGetParameterResource(g_vp, pos) - CG_ATTR0 : 0;
	g_uv_attr       = uv  ? (int)cellGcmCgGetParameterResource(g_vp, uv)  - CG_ATTR0 : 8;

	static const float k[4] = { 0.75f, 0.75f, 0.75f, 0.75f };
	static const float c[4] = { 0.10f, 0.05f, 0.15f, 0.10f };
	for (int s = 0; s < NSH; ++s) {
		shader_t *sh = &g_sh[s];
		/* The embedded program is const: work on a copy, whose header
		 * byte the sweep rewrites (deviation 3). */
		void *copy = memalign(128, *sh->size);
		if (!copy) {
			printf("FRB ERROR: no memory for %s\n", sh->name);
			return 0;
		}
		memcpy(copy, sh->blob, *sh->size);
		sh->prog = (CGprogram)copy;
		const CgBinaryProgram *p = (const CgBinaryProgram *)copy;
		sh->hdr = (CgBinaryFragmentProgram *)((uint8_t *)copy + p->program);
		sh->native_regs = sh->hdr->registerCount;

		void *ucode = NULL;
		uint32_t usize = 0;
		cellGcmCgInitProgram(sh->prog);
		cellGcmCgGetUCode(sh->prog, &ucode, &usize);
		void *dst = local_align(64, usize ? usize : 4);
		memcpy(dst, ucode, usize);
		if (cellGcmAddressToOffset(dst, &sh->offset) != 0)
			return 0;

		/* Deviation 5: the loop constants, patched into the ucode once. */
		CGparameter pk = cellGcmCgGetNamedParameter(sh->prog, "k");
		CGparameter pc = cellGcmCgGetNamedParameter(sh->prog, "c");
		if (pk)
			cellGcmSetFragmentProgramParameter(ctx, sh->prog, pk, k, sh->offset);
		if (pc)
			cellGcmSetFragmentProgramParameter(ctx, sh->prog, pc, c, sh->offset);
		printf("FRB shader=%s instr=%u native_regs=%u tex=%d\n", sh->name,
		       (unsigned)sh->hdr->instructionCount, (unsigned)sh->native_regs, sh->uses_tex);
	}
	return wait_idle(ctx);
}

/* The state tour's surface and "everything off" environment, at 512x512
 * and with the bench's texture and programs. */
static void env_setup(CellGcmContextData *ctx)
{
	CellGcmSurface sf;
	memset(&sf, 0, sizeof(sf));
	sf.colorFormat      = GCM_SURFACE_A8R8G8B8;
	sf.colorTarget      = GCM_SURFACE_TARGET_0;
	sf.colorLocation[0] = GCM_LOCATION_RSX;
	sf.colorOffset[0]   = g_color_offset;
	sf.colorPitch[0]    = SURF_PITCH;
	sf.colorLocation[1] = GCM_LOCATION_RSX;
	sf.colorLocation[2] = GCM_LOCATION_RSX;
	sf.colorLocation[3] = GCM_LOCATION_RSX;
	sf.colorPitch[1]    = 64; sf.colorPitch[2] = 64; sf.colorPitch[3] = 64;
	sf.depthFormat      = GCM_SURFACE_ZETA_Z24S8;
	sf.depthLocation    = GCM_LOCATION_RSX;
	sf.depthOffset      = g_depth_offset;
	sf.depthPitch       = SURF_PITCH;
	sf.type             = GCM_SURFACE_TYPE_LINEAR;
	sf.antiAlias        = GCM_SURFACE_CENTER_1;
	sf.width            = SURF_W;
	sf.height           = SURF_H;
	sf.x                = 0;
	sf.y                = 0;
	cellGcmSetSurface(ctx, &sf);

	float scale[4]  = { SURF_W * 0.5f, SURF_H * -0.5f, 0.5f, 0.0f };
	float offset[4] = { SURF_W * 0.5f, SURF_H *  0.5f, 0.5f, 0.0f };
	cellGcmSetViewport(ctx, 0, 0, SURF_W, SURF_H, 0.0f, 1.0f, scale, offset);
	cellGcmSetScissor(ctx, 0, 0, SURF_W, SURF_H);

	cellGcmSetColorMask(ctx, GCM_COLOR_MASK_R | GCM_COLOR_MASK_G | GCM_COLOR_MASK_B | GCM_COLOR_MASK_A);
	cellGcmSetColorMaskMrt(ctx, 0);
	cellGcmSetDepthTestEnable(ctx, GCM_FALSE);
	cellGcmSetDepthFunc(ctx, GCM_LESS);
	cellGcmSetDepthMask(ctx, GCM_FALSE);
	cellGcmSetStencilTestEnable(ctx, GCM_FALSE);
	cellGcmSetTwoSidedStencilTestEnable(ctx, GCM_FALSE);
	cellGcmSetBlendEnable(ctx, GCM_FALSE);
	cellGcmSetLogicOpEnable(ctx, GCM_FALSE);
	cellGcmSetCullFaceEnable(ctx, GCM_FALSE);
	cellGcmSetFrontFace(ctx, GCM_FRONTFACE_CCW);
	cellGcmSetShadeModel(ctx, GCM_SHADE_MODEL_SMOOTH);

	/* The tour's texture setup; size, filter and wrap per deviation 2. */
	CellGcmTexture t;
	memset(&t, 0, sizeof(t));
	t.format    = CELL_GCM_TEXTURE_A8R8G8B8 | CELL_GCM_TEXTURE_LN | CELL_GCM_TEXTURE_NR;
	t.mipmap    = 1;
	t.dimension = CELL_GCM_TEXTURE_DIMENSION_2;
	t.cubemap   = CELL_GCM_FALSE;
	t.remap     = (CELL_GCM_TEXTURE_REMAP_REMAP <<  8) | (CELL_GCM_TEXTURE_REMAP_REMAP << 10)
	            | (CELL_GCM_TEXTURE_REMAP_REMAP << 12) | (CELL_GCM_TEXTURE_REMAP_REMAP << 14)
	            | (CELL_GCM_TEXTURE_REMAP_FROM_A << 0) | (CELL_GCM_TEXTURE_REMAP_FROM_R << 2)
	            | (CELL_GCM_TEXTURE_REMAP_FROM_G << 4) | (CELL_GCM_TEXTURE_REMAP_FROM_B << 6);
	t.width     = TEX_W;
	t.height    = TEX_H;
	t.depth     = 1;
	t.location  = CELL_GCM_LOCATION_LOCAL;
	t.pitch     = TEX_PITCH;
	t.offset    = g_tex_offset;
	cellGcmSetTexture(ctx, 0, &t);
	cellGcmSetTextureControl(ctx, 0, CELL_GCM_TRUE, 0, 0, CELL_GCM_TEXTURE_MAX_ANISO_1);
	cellGcmSetTextureFilter(ctx, 0, 0, CELL_GCM_TEXTURE_LINEAR, CELL_GCM_TEXTURE_LINEAR,
	                        CELL_GCM_TEXTURE_CONVOLUTION_QUINCUNX);
	cellGcmSetTextureAddress(ctx, 0,
	                         CELL_GCM_TEXTURE_WRAP, CELL_GCM_TEXTURE_WRAP, CELL_GCM_TEXTURE_CLAMP_TO_EDGE,
	                         CELL_GCM_TEXTURE_UNSIGNED_REMAP_NORMAL, CELL_GCM_TEXTURE_ZFUNC_LESS, 0);

	cellGcmSetVertexProgram(ctx, g_vp, g_vp_ucode);
	cellGcmSetVertexDataArray(ctx, g_position_attr, 0, (uint8_t)sizeof(vertex_t), 2,
	                          CELL_GCM_VERTEX_F, CELL_GCM_LOCATION_LOCAL,
	                          g_vb_offset + (uint32_t)offsetof(vertex_t, pos));
	cellGcmSetVertexDataArray(ctx, g_uv_attr, 0, (uint8_t)sizeof(vertex_t), 2,
	                          CELL_GCM_VERTEX_F, CELL_GCM_LOCATION_LOCAL,
	                          g_vb_offset + (uint32_t)offsetof(vertex_t, uv));
	cellGcmSetVertexAttribInputMask(ctx, (uint16_t)((1u << g_position_attr) | (1u << g_uv_attr)));
	cellGcmSetVertexAttribOutputMask(ctx, GCM_ATTRIB_OUTPUT_MASK_TEX0);
	cellGcmSetInvalidateVertexCache(ctx);

	cellGcmSetClearColor(ctx, 0);
	cellGcmSetClearDepthStencil(ctx, 0xFFFFFFFFu);
	cellGcmSetClearSurface(ctx, GCM_CLEAR_R | GCM_CLEAR_G | GCM_CLEAR_B |
	                       GCM_CLEAR_A | GCM_CLEAR_Z | GCM_CLEAR_S);
	cellGcmSetReportLocation(ctx, CELL_GCM_LOCATION_LOCAL);
}

/* One measurement: DRAWS full-surface quads with `sh` declaring `regs`.
 * Returns the GPU time in ns, or 0 on failure. */
static uint64_t measure(CellGcmContextData *ctx, shader_t *sh, uint8_t regs)
{
	if (g_aborted)
		return 0;
	/* Report slots are device-written memory: every access is volatile. */
	volatile CellGcmReportData *a = cellGcmGetReportDataAddressLocation(REPORT_TS_START, CELL_GCM_LOCATION_LOCAL);
	volatile CellGcmReportData *b = cellGcmGetReportDataAddressLocation(REPORT_TS_END, CELL_GCM_LOCATION_LOCAL);
	if (!a || !b) {
		printf("FRB ERROR: no report slots\n");
		g_aborted = 1;
		return 0;
	}
	a->timer = SENTINEL_U64;
	b->timer = SENTINEL_U64;
	__asm__ volatile("sync" ::: "memory");

	sh->hdr->registerCount = regs;
	cellGcmSetFragmentProgram(ctx, sh->prog, sh->offset);
	sh->hdr->registerCount = sh->native_regs;   /* the command is built: restore the copy */

	cellGcmSetTimeStamp(ctx, REPORT_TS_START);
	for (int i = 0; i < DRAWS; ++i)
		cellGcmSetDrawArrays(ctx, GCM_TYPE_QUADS, 0, 4);
	cellGcmSetTimeStamp(ctx, REPORT_TS_END);
	if (!wait_idle(ctx))
		return 0;

	uint64_t t0 = a->timer, t1 = b->timer;
	if (t0 == SENTINEL_U64 || t1 == SENTINEL_U64 || t1 <= t0) {
		printf("FRB ERROR: bad timestamps %llu %llu\n",
		       (unsigned long long)t0, (unsigned long long)t1);
		g_aborted = 1;
		return 0;
	}
	return t1 - t0;
}

static int cmp_u64(const void *x, const void *y)
{
	uint64_t a = *(const uint64_t *)x, b = *(const uint64_t *)y;
	return a < b ? -1 : a > b;
}

int main(void)
{
	printf("FRB start: %dx%d surface, %d draws per row, %d reps\n", SURF_W, SURF_H, DRAWS, REPS);

	/* Host buffer from LV2 (1 MiB pages), not the sbrk heap: see
	 * gcm_host_buffer.h for why.  Never freed: the RSX maps it for IO
	 * and may fetch from it until the process exits. */
	sys_addr_t host_addr = 0;
	if (gcm_host_buffer_alloc((size_t)HOST_HEAP_SIZE, &host_addr) != 0) {
		printf("FRB EXIT error (gcm_host_buffer_alloc %d MiB)\n", HOST_HEAP_SIZE / (1024 * 1024));
		return 1;
	}
	if (!init_rsx((void *)(uintptr_t)host_addr)) {
		printf("FRB EXIT error (init)\n");
		return 1;
	}
	cellSysutilRegisterCallback(0, on_sysutil, NULL);
	CellGcmContextData *ctx = CELL_GCM_CURRENT;

	int ok = init_shaders(ctx);
	if (ok) {
		env_setup(ctx);
		ok = wait_idle(ctx);
	}
	/* Warm-up: each program once at its own count. */
	for (int s = 0; s < NSH && ok; ++s)
		ok = measure(ctx, &g_sh[s], g_sh[s].native_regs) != 0;

	for (int rep = 0; rep < REPS && ok && !g_quit; ++rep) {
		for (int s = 0; s < NSH && ok && !g_quit; ++s) {
			shader_t *sh = &g_sh[s];
			for (int r = 0; r < NREGS && ok; ++r) {
				if (k_regs[r] < sh->native_regs)
					continue;
				uint64_t ns = measure(ctx, sh, k_regs[r]);
				if (!ns) {
					ok = 0;
					break;
				}
				g_ns[s][r][rep] = ns;
				printf("FRB shader=%s instr=%u native_regs=%u regs=%u rep=%d ns=%llu\n",
				       sh->name, (unsigned)sh->hdr->instructionCount,
				       (unsigned)sh->native_regs, (unsigned)k_regs[r], rep,
				       (unsigned long long)ns);
			}
			cellSysutilCheckCallback();
		}
	}

	if (ok && !g_quit) {
		const double px = (double)SURF_W * SURF_H * DRAWS;
		for (int s = 0; s < NSH; ++s)
			for (int r = 0; r < NREGS; ++r) {
				if (k_regs[r] < g_sh[s].native_regs)
					continue;
				uint64_t v[REPS];
				memcpy(v, g_ns[s][r], sizeof(v));
				qsort(v, REPS, sizeof(v[0]), cmp_u64);
				printf("FRB-MED shader=%s regs=%u ns=%llu ps_per_px=%.1f\n",
				       g_sh[s].name, (unsigned)k_regs[r],
				       (unsigned long long)v[REPS / 2], (double)v[REPS / 2] * 1000.0 / px);
			}
	}

	cellSysutilUnregisterCallback(0);
	printf("FRB EXIT %s\n", ok ? (g_quit ? "quit" : "clean") : "error");
	return ok ? 0 : 1;
}
