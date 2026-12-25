/*
 * shader-differential — A/B pixel-differential rig (increment 1).
 *
 * Judges PAIRS of compiled fragment-program containers: renders both
 * sides of each pair into off-screen RSX render targets in the SAME
 * run, reads both back through the transfer engine, and raw-byte
 * compares the two images.  The gate is bit-identical (max_delta == 0)
 * by default; a documented exception class (MAD-fusion contraction)
 * is probed by a dedicated manifest row, not assumed.
 *
 * What this app knows NOTHING about: which compiler produced either
 * container.  Pairs arrive as FILES staged to /dev_hdd0 by the
 * host-side stager, so reference-compiled material is runtime input
 * only and never enters the tree, the build, or this binary.  The app
 * judges "do these two containers paint the same pixels", full stop.
 *
 * Row protocol (one line per judged pair, scraped from the TTY):
 *   SDIFF|tier=B|role=<role>|shader=<name>|compiler=ab|uniform_set=<s>
 *        |target=<t>|status=<status>|max_delta=<n>|diff_pixels=<n>
 *        |total_pixels=<n>|diagnostic=<d>|elapsed_ms=<n>|artifact=<a>
 * roles:  control-identical | control-mismatch | control-uniform |
 *         control-texture | control-auto | control-calibration (a ramp
 *         vs a twin biased by a tenth of an 8-bit step, both
 *         reference-compiled: must judge mismatch with max_delta 1 on
 *         5%..20% of pixels, ~10% expected - the comparator's
 *         sensitivity floor, measured every run) | control-discard
 *         (two reference-compiled programs that KILL different bands:
 *         must judge mismatch with painted a=3072 b=2048, 1024
 *         differing pixels, a KIL decoded on both sides) |
 *         control-discard-blind (one reference-compiled program whose
 *         KIL can never fire, byte-copied: must judge discard-blind,
 *         so the blindness instrument is seen to fire before any
 *         discard row is believed) | corpus | probe |
 *         reference (ours vs a reference-compiled container; gated
 *         like corpus) | path-pair (our DEFAULT-path container vs our
 *         GENERAL-path container of the same shader; gated like corpus,
 *         but judged ONLY when the row immediately before it is a
 *         reference row that judged identical - that row is the
 *         premise that makes the default container an measurement for the
 *         general one; otherwise status path-pair-unjudged, counted
 *         on its own line, neither pass nor fail) |
 *         VP ROWS (increment 4, gate 5): control-vp-identical |
 *         control-vp-mismatch | control-vp-auto | control-vp-unwritten
 *         (a reference-compiled vertex program declaring a TEXCOORD it
 *         never writes, byte-copied: must judge vp-output-unwritten-a,
 *         so the VP-side outw decoder is seen to fire) | vp-reference |
 *         vp-path-pair - both paths name VERTEX containers of one
 *         shader, drawn under the SAME not-under-test coverage FP per
 *         interpolated channel (see judge_vp_pair); gated like their
 *         fragment namesakes, with the three VP controls mandatory
 *         whenever a vp- row exists and judged before it
 * status: identical | mismatch | load-failed-a | load-failed-b |
 *         uniform-missing-a | uniform-missing-b | uniforms-invalid |
 *         textures-invalid | samplers-unvalidated |
 *         sampler-unsupported-a | sampler-unsupported-b |
 *         auto-invalid | uniform-unsupported-a | uniform-unsupported-b |
 *         input-varying-undecoded (input/output contract unreadable) |
 *         input-varying-unwritten (the selected VP does not write a
 *         varying required by either FP: neither side is rendered) |
 *         internal-error (a render_side code the judge does not map) |
 *         vacuous (neither side painted a pixel: no verdict, never
 *         counted as identical) | path-pair-unjudged (the premise row
 *         before a path-pair row did not judge identical) |
 *         unstable-a | unstable-b (that side painted but no two
 *         consecutive readbacks agreed: output varies between draws) |
 *         output-unwritten-a | output-unwritten-b (no instruction of
 *         that side's ucode writes register 0, the colour output: the
 *         image is a leftover, not a value; decoded from the words) |
 *         discard-blind (the pixels agree and both sides painted every
 *         pixel, yet a side's ucode holds a KIL: the discard never
 *         fired under the rig's inputs, so the row proves nothing
 *         about it - not identical, counted on its own line) |
 *         vp-controls-invalid | vp-auto-invalid (withheld: a VP control
 *         failed) | vp-channel-missing (the stager did not provide a
 *         coverage FP the row needs) | vp-path-pair-unjudged |
 *         uniforms-differ (the two vertex containers enumerate uniforms
 *         differently, so the same synthesis would feed them different
 *         values: a finding about the containers, no pixel verdict) |
 *         uniforms-unlisted (a side applies more uniforms than the rig's
 *         bounded list holds, so that check cannot run: no verdict) |
 *         vp-output-unwritten-a | vp-output-unwritten-b (a channel the
 *         side's container DECLARES through an out parameter is never
 *         written by its vertex ucode - decoded from the words, the
 *         vertex twin of output-unwritten; `outw` in the diagnostic) |
 *         load-failed-vp (the row's own vertex program, vp=<path>, did
 *         not load) |
 *         vp-outw-undecoded (the LAST bit did not sit on the final
 *         instruction alone, so the decoder does not trust its own
 *         read of the words: no outw verdict, the row is judged on
 *         pixels as before)
 *
 * Sensitivity, in every judged row's diagnostic: `levels a=R/G/B/A
 * b=R/G/B/A` = distinct 8-bit values per channel per side, and `sat`
 * = share of pixels with any channel at 0 or 255.  A green row with
 * three levels per channel agreed on nothing worth quoting; the numbers
 * make that visible where the verdict is read (the vita-cg room's
 * false-pass shapes).
 * Cost, in every judged row's diagnostic: `size a=N b=N insn a=N b=N
 * consts a=N b=N params a=N b=N` - container bytes, fragment
 * instructions, inline constant blocks (16-byte data entries in the
 * ucode, not instructions), container parameter count - so the price
 * of a green is on the row (general-lowering-default compares const promotion against
 * folding on exactly these).
 *
 * Poison canary: after every row past the standing controls the rig
 * draws the identity control's container once; if that paints nothing
 * the run ends SHADER_DIFF_INVALID naming the row that poisoned the
 * state (measured: one malformed general-path program blanked every
 * draw after it).
 *
 * Uniform synthesis (increment 3b): a row whose uniform_set is `auto`
 * has every float/half vector uniform its containers declare set to
 * values derived from the PARAMETER NAME (FNV-1a, see auto_value), the
 * same on both sides.  The control-auto row (uniform output vs a twin
 * the stager baked from the same hash) proves guest and host agree;
 * while it is red no auto row is judged.  Matrix, int and bool uniforms
 * are refused as uniform-unsupported-a/b rather than left at their
 * embedded defaults.
 *
 * Auto-binder (increment 3a): every sampler2D a container declares is
 * bound to the procedural 64x64 texture with its channels PERMUTED by
 * the sampler's NAME (see k_tex_perm; both sides alike), and the
 * shared VP drives every interpolated channel from the quad's (u,v).
 * The control-texture row (sampled vs arithmetic twin) proves the
 * binding lands; while it is red, or absent, no sampler-declaring pair
 * is judged -- the same shape as the uniform gate.
 * (`ours-refused` rows are emitted host-side by the stager for shaders
 * our compiler refused — no container exists, so the guest never sees
 * them; the scraper merges both sources.)
 *
 * Validity gate, enforced in-guest: the first two manifest rows MUST
 * be the standing controls, in order — control-identical (one
 * container byte-copied twice; must judge identical) then
 * control-mismatch (two different shaders; must judge mismatch).
 * BOTH controls are always judged — one run reports on both — and if
 * either judged wrong, no CORPUS or probe pair is judged and the run
 * ends SHADER_DIFF_INVALID: a comparator that cannot see a deliberate
 * difference, or sees one in a byte-copy, is judging nothing, and
 * "invalid" is not "failed" — different bugs, different sentinels.
 * (Verified by sabotage in co-lead review: a mis-pointed row 1 fired
 * the gate with the named diagnostic and left the probe unjudged.)
 *
 * Probe rows measure; they never gate.  A probe mismatch is the
 * ANSWER to a question (is the exception class populated as visible
 * to this rig?), not a failure.
 *
 * Increment-1 scope, stated: FP pairs only (both sides render with
 * one build-time-embedded pass-through VP that is not under test).
 * On mismatch both raw images are dumped to artifacts/ for host-side
 * inspection.
 *
 * Uniform application (increment 2b): uniform_set names a set in the
 * staged uniforms.txt (`set|name|x,y,z,w` per line); every entry of
 * the pair's set is applied to BOTH sides by parameter name before
 * the draw (cellGcmSetFragmentProgramParameter patches the embedded
 * constants of the COPIED ucode through the FIFO's inline-transfer
 * path).  A container missing a named parameter fails its side with
 * status uniform-missing-a/b.  uniform_set "0" means none.
 *
 * The uniform plumbing has its own CONTROL, because silent
 * non-application is invisible to an A/B rig (both sides would show
 * the same embedded defaults and still judge identical): the stager
 * pairs a shader whose output IS a uniform against a twin with the
 * same value BAKED as a literal, under a set carrying that value.
 * If application works the pair is identical; if it silently fails,
 * the uniform side shows the embedded default and the row judges
 * mismatch.  When that control fails, every later pair whose
 * uniform_set != 0 is SKIPPED with a named diagnostic (row status
 * uniforms-invalid) rather than judged against unapplied values —
 * plain pairs still run, so a uniform-plumbing bug cannot invalidate
 * the whole corpus.
 *
 * RSX plumbing is the shader-readback rig's proven path (RT switch,
 * label-seeded idle, NV3089 image transfer for readback — see that
 * rig's comments for why cellGcmSetTransferData is unusable and why
 * draws retry on a cold RPCS3 shader cache).
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <malloc.h>
#include <unistd.h>

#include "../../../../samples/gcm/common/gcm_host_buffer.h"
#include <sys/time.h>

#include <ppu-lv2.h>
#include <ppu-types.h>
#include <sys/process.h>
#include <sysutil/video.h>
#include <cell/gcm.h>
#include <rsx/rsx.h>

#include "sd_pos_allch_vpo.h"
#include "f32_gate.h"
#include "f32_io.h"
#include "input_coverage.h"

SYS_PROCESS_PARAM(1001, 0x100000);

#define CB_SIZE     0x100000
#define HOST_SIZE   (32 * 1024 * 1024)
#define MAX_BUFFERS 2

#define GCM_LABEL_INDEX 255

#define RT_W 64
#define RT_H 64

/* ---- every declared output (differential-manifest-judging) ----
 * A fragment program can write four colour targets and replace depth,
 * and until this increment the rig read back colour target 0 only: a
 * wrong depth export survived for as long as the compiler had existed,
 * and a four-target program would have been judged on one.  Outputs
 * are indexed 0..3 = COLOR0..3 and 4 = depth (SD_OUT_Z).  Measured
 * register mapping (reference-compiled fixtures, 2026-09-06):
 * COLOR0->R0, COLOR1->R2, COLOR2->R3, COLOR3->R4; R1 is result.depth
 * and is ALSO ordinary scratch whenever depth is not replaced, so an R1
 * write is never evidence of a depth export in either direction. */
#define SD_OUT_MAX 5
#define SD_OUT_Z   4
/* Whether depth is judged keys on the container's depthReplace flag -
 * the program header byte at +20, the program offset being the
 * big-endian word at file offset 20 - never on the parameter table
 * alone: declaring DEPTH and exporting it are two facts, and last
 * night's defect was exactly their disagreement. */
#define DEPTH_CLEAR_MARK 0xFFFFFF00u   /* zeta clear: far plane, stencil 0 */
/* Readback fill before every transfer.  Two values, alternating per
 * readback: a transfer that never lands leaves the fill behind, and
 * two consecutive fills DIFFER, so it can never satisfy the warm-up's
 * two-identical-frames rule and surfaces as `unstable`, which is what
 * an instrument that could not read is.  The fill is NOT excluded from
 * the paint count: the first fill was opaque black, and a shader whose
 * honest output is opaque black (sd_const_promotion under file-scope-const-initializer,
 * K dropped to zero) read as "painted 0" for eleven draws and would
 * have read as vacuous against a black reference.  Any 32-bit colour
 * is a colour some shader can paint; only the clear mark, which the
 * rig itself wrote, is evidence of no draw. */
#define CLEAR_SENTINEL_EVEN 0xFF000000u
#define CLEAR_SENTINEL_ODD  0xFF000001u
#define GPU_CLEAR_MARK 0xFF102030u  /* GPU-clear control color */

#define SD_ROOT "/dev_hdd0/shader-differential/"
#define MAX_PAIRS 512
#define PATH_MAX_SD 256

typedef struct {
	char tier[8];
	char role[48];   /* the parser refuses a longer role: at 24 a truncated
	                  * "control-sparse-identical" silently became an
	                  * ordinary row and its gate never opened (measured) */
	char name[64];
	char a_path[PATH_MAX_SD];
	char b_path[PATH_MAX_SD];
	char uniform_set[16];
	int  blind_ok;           /* optional field `blind-ok`: a sweep row, where
	                          * discard-blind is inventory, not a gate failure */
	char vp_path[PATH_MAX_SD]; /* optional field `vp=<path>`: a fragment row drawn
	                          * under THIS runtime-loaded vertex program instead of
	                          * the embedded shared one (instrument rows for
	                          * channels the shared VP does not write) */
	int  judge_mask_extra;   /* optional field `judge=<list>` (c1,c2,c3,z): outputs
	                          * judged ON TOP of what the containers declare.  For a
	                          * bind defect - the hardware writing a surface nobody
	                          * declared - the declaration is exactly the wrong
	                          * thing to key on, so an instrument row opts in and
	                          * expects IDENTICAL: nothing distinguishable was
	                          * written.  Only for control-* rows compiled by the
	                          * SAME compiler on both sides (convention: the guest
	                          * cannot tell compilers apart): between two compilers
	                          * an undeclared target holds two allocators' scratch
	                          * and comparing it is meaningless (half-colour-depth-control). */
	int  judge_depth_extra;
	int  has_ka, has_kb;     /* float mode only (`@rt f32`): optional fields ka=/kb=,
	                          * four 8-digit hex binary32 words each, the raw value
	                          * of uniform `k` on side A / B of a control-f32-k row */
	u32  ka[4], kb[4];
	int  has_expect, has_normal; /* float mode, matrix controls only: expect=/normal=, the
	                          * pinned words of the row (f32_matrix_fields_ok checks them) */
	u32  expect[4], normal[4];
} sd_pair;

typedef struct {
	float pos[2];
	float uv[2];
} vertex_t;

/* VP rows bind EVERY attribute index 0..15 with data, not just the ones
 * a container's input mask names: the mask is the field a compiler can
 * get wrong (vp-input-mask-binding), and a rig that bound by it would be blind to
 * exactly that.  Index 0 is the quad (vertex_t.pos); indices 1..15 read
 * this buffer, one float4 per vertex per attribute (stride 16, so the
 * u8 stride field holds), values from attr_lane(). */
#define ATTR_COUNT 15
typedef float attr_vertex_t[4];

/* ---- RSX local-memory bump allocator (see render-to-texture) ---- */

static u32 g_local_mem_heap;
static void *local_align(u32 alignment, u32 size)
{
	g_local_mem_heap = (g_local_mem_heap + alignment - 1u) & ~(alignment - 1u);
	void *p = (void *)(uintptr_t)g_local_mem_heap;
	g_local_mem_heap += (size + 1023u) & ~1023u;
	return p;
}

/* Check the result of cellGcmAddressToOffset; print the error and return -1 on failure. */
static int check_addr_to_offset(int ret, const char *what)
{
	if (ret != 0) {
		printf("  cellGcmAddressToOffset(%s) failed: %d\n", what, ret);
		return -1;
	}
	return 0;
}

static void wait_rsx_idle(CellGcmContextData *ctx)
{
	/* Seed each wait from the CURRENT label value: write current+1
	 * through the GPU pipeline and wait for it — a value the slot
	 * cannot already hold, so stale contents can't satisfy the wait. */
	vu32 *slot = (vu32 *)cellGcmGetLabelAddress(GCM_LABEL_INDEX);
	uint32_t target = *slot + 1u;
	cellGcmSetWriteBackEndLabel(ctx, GCM_LABEL_INDEX, target);
	cellGcmFlush(ctx);
	while (*slot != target)
		usleep(30);
}

/* ---- display init (proven path from render-to-texture) ---- */

typedef struct {
	uint32_t *ptr;
	uint32_t  offset;
} display_buffer;

static u32 display_pitch;
static u32 display_w, display_h;
static u32 disp_depth_offset;

static int init_screen(void *host_addr, uint32_t size)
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

	CellGcmConfig cfg;
	cellGcmGetConfiguration(&cfg);
	g_local_mem_heap = (u32)(uintptr_t)cfg.localAddress;

	display_w     = res.width;
	display_h     = res.height;
	display_pitch = res.width * sizeof(uint32_t);

	void *dd = local_align(64, display_h * display_pitch);
	if (check_addr_to_offset(cellGcmAddressToOffset(dd, &disp_depth_offset), "disp_depth") < 0) return 0;
	cellGcmResetFlipStatus();
	return 1;
}

static int make_buffer(display_buffer *b, int id)
{
	int pitch = (int)display_pitch;
	int size  = pitch * (int)display_h;
	b->ptr = (uint32_t *)local_align(64, (u32)size);
	if (!b->ptr) return 0;
	if (cellGcmAddressToOffset(b->ptr, &b->offset) != 0) return 0;
	if (cellGcmSetDisplayBuffer((uint8_t)id, b->offset, (u32)pitch,
	                            display_w, display_h) != 0) return 0;
	return 1;
}

/* ---- render-target + draw-env plumbing (readback rig's path) ---- */

/* Bind `ntargets` colour targets (1..4, offsets in color_offs) and the
 * depth surface.  The target enum names the HIGHEST bound target, so a
 * program that writes COLOR2 needs three targets bound whatever it does
 * with COLOR1; unbound slots keep the placeholder pitch the readback
 * rig always carried. */
static void set_rt_surface_n(CellGcmContextData *ctx,
                             const u32 *color_offs, int ntargets,
                             u32 depth_off, u32 pitch, u16 w, u16 h)
{
	static const u32 k_targets[4] = {
		GCM_SURFACE_TARGET_0, GCM_SURFACE_TARGET_MRT1,
		GCM_SURFACE_TARGET_MRT2, GCM_SURFACE_TARGET_MRT3
	};
	if (ntargets < 1) ntargets = 1;
	if (ntargets > 4) ntargets = 4;
	CellGcmSurface sf;
	memset(&sf, 0, sizeof(sf));
	sf.colorFormat      = GCM_SURFACE_A8R8G8B8;
	sf.colorTarget      = k_targets[ntargets - 1];
	for (int i = 0; i < 4; i++) {
		sf.colorLocation[i] = GCM_LOCATION_RSX;
		sf.colorOffset[i]   = i < ntargets ? color_offs[i] : 0;
		sf.colorPitch[i]    = i < ntargets ? pitch : 64;
	}
	sf.depthFormat      = GCM_SURFACE_ZETA_Z24S8;
	sf.depthLocation    = GCM_LOCATION_RSX;
	sf.depthOffset      = depth_off;
	sf.depthPitch       = pitch;
	sf.type             = GCM_SURFACE_TYPE_LINEAR;
	sf.antiAlias        = GCM_SURFACE_CENTER_1;
	sf.width            = w;
	sf.height           = h;
	sf.x                = 0;
	sf.y                = 0;
	cellGcmSetSurface(ctx, &sf);
}

static void set_rt_surface(CellGcmContextData *ctx,
                           u32 color_off, u32 depth_off, u32 pitch,
                           u16 w, u16 h)
{
	set_rt_surface_n(ctx, &color_off, 1, depth_off, pitch, w, h);
}

/* Draw environment.  `mrt_targets` is the count of colour targets whose
 * writes are enabled (1 = colour 0 only, as every row before this
 * increment); `judge_depth` enables the depth test ALWAYS with depth
 * writes ON, so a program that replaces depth lands its value and one
 * that does not leaves the vertex program's interpolated Z - both sides
 * of a pair draw under the same VP, so the zeta image is comparable
 * either way.  Depth stays off when not judged: the rows that never
 * asked for it keep exactly the environment their verdicts were made
 * under. */
static void set_draw_env_n(CellGcmContextData *ctx, u16 w, u16 h,
                           int mrt_targets, int judge_depth)
{
	cellGcmSetColorMask(ctx,
		GCM_COLOR_MASK_R | GCM_COLOR_MASK_G | GCM_COLOR_MASK_B | GCM_COLOR_MASK_A);
	u32 mrt = 0;
	if (mrt_targets >= 2)
		mrt |= GCM_COLOR_MASK_MRT1_R | GCM_COLOR_MASK_MRT1_G |
		       GCM_COLOR_MASK_MRT1_B | GCM_COLOR_MASK_MRT1_A;
	if (mrt_targets >= 3)
		mrt |= GCM_COLOR_MASK_MRT2_R | GCM_COLOR_MASK_MRT2_G |
		       GCM_COLOR_MASK_MRT2_B | GCM_COLOR_MASK_MRT2_A;
	if (mrt_targets >= 4)
		mrt |= GCM_COLOR_MASK_MRT3_R | GCM_COLOR_MASK_MRT3_G |
		       GCM_COLOR_MASK_MRT3_B | GCM_COLOR_MASK_MRT3_A;
	cellGcmSetColorMaskMrt(ctx, mrt);

	float min = 0.0f, max = 1.0f;
	float scale[4]  = { w * 0.5f, h * -0.5f, (max - min) * 0.5f, 0.0f };
	float offset[4] = { w * 0.5f, h *  0.5f, (max + min) * 0.5f, 0.0f };
	cellGcmSetViewport(ctx, 0, 0, w, h, min, max, scale, offset);
	rsxSetScissor(ctx, 0, 0, w, h);

	if (judge_depth) {
		cellGcmSetDepthTestEnable(ctx, GCM_TRUE);
		cellGcmSetDepthFunc(ctx, GCM_ALWAYS);
		cellGcmSetDepthMask(ctx, GCM_TRUE);
	} else {
		cellGcmSetDepthMask(ctx, GCM_FALSE);
		cellGcmSetDepthTestEnable(ctx, GCM_FALSE);
	}
	cellGcmSetShadeModel(ctx, GCM_SHADE_MODEL_SMOOTH);
	cellGcmSetCullFaceEnable(ctx, GCM_FALSE);
	cellGcmSetBlendEnable(ctx, GCM_FALSE);
}

static void set_draw_env(CellGcmContextData *ctx, u16 w, u16 h)
{
	set_draw_env_n(ctx, w, h, 1, 0);
}

/* ---- shared state ---- */

static CGprogram vpo;
static void     *vp_ucode;
static void     *g_row_vp;        /* a row's own vertex program, or NULL for the shared one */
static void     *g_row_vp_ucode;
static int       position_index;
static int       texcoord_index;
static vertex_t *vertex_buffer;
static u32       vertex_buffer_offset;
static attr_vertex_t *attr_buffer;        /* [ATTR_COUNT][4 vertices] */
static u32            attr_buffer_offset;

/* Lane recipe for attribute i (1..15) at quad corner (u, v): LINEAR in
 * (u, v), so the interpolated value at a pixel centre is the formula
 * itself.  Built for DISCRIMINATING POWER after the coverage FP's
 * *0.5+0.5 map and 8-bit quantisation (design review): the
 * index is the dominant term and every lane shares one (u, v) term, so
 * the separation between two attributes, or two lanes of one, does not
 * depend on where in the image you look.  Measured at the 64x64 pixel
 * centres, in post-map levels: every lane varies by >= 12.6 across the
 * image; same lane / different index >= 5.7 everywhere; same index /
 * different lane >= 4.7 everywhere; raw range 0.128..0.992, nothing
 * saturates.  Different index AND different lane is NOT separated (60
 * values cannot all sit 4 levels apart in 7 bits); a wrong index is
 * still seen through the other three lanes.  Re-measure those numbers
 * whenever this changes (docs/local/shader-vp-pairs-design.md). */
static void attr_lane(int i, float u, float v, float out[4])
{
	float base = 0.20f + 0.045f * (float)i;
	float g = 0.05f * (u + v) - 0.05f;
	out[0] = base - 0.0675f + g;
	out[1] = base - 0.0225f + g + 0.004f * (u - v);
	out[2] = base + 0.0225f + g - 0.004f * (u - v);
	out[3] = base + 0.0675f + g;
}

static u32 *g_readback;
static u32  g_readback_off;

/* ---- auto-binder: a per-name permuted procedural texture for every sampler ---- */

#define TEX_W 64
#define TEX_H 64
static u32 g_tex_offset;

/* The texture control's identity (texel (px, py) == pixel (px, py))
 * depends on one texel per pixel AND on single-sample fragment centres:
 * the half-texel margin in floor(uv * 64) is exactly half a pixel, which
 * is exactly the displacement multisampling would introduce.  If the rig
 * ever multisamples its RTs, the control mismatches and would read as a
 * compiler regression (review note on the 3a commit). */
typedef char sd_tex_matches_rt_w[(TEX_W == RT_W) ? 1 : -1];
typedef char sd_tex_matches_rt_h[(TEX_H == RT_H) ? 1 : -1];

/* Base texel (x, y) = (R, G, B, A) = (4x, 4(63-y), 4(63-x), 4y) in 8-bit
 * units: four DISTINCT linear ramps, so that every channel permutation
 * below is a different image (the first version had G == A == 4y, under
 * which permutations exchanging G and A were invisible).  The texture
 * control's arithmetic twin recomputes the permuted texel from the
 * interpolated texcoord; alpha ramps 0..~1 down the image so a
 * discard-on-alpha shader exercises both branches.  64x64 against the
 * 64x64 RT with nearest sampling: pixel (px, py) reads texel (px, py),
 * no filtering in the loop. */
static u32 base_texel(u32 x, u32 y, unsigned c)
{
	switch (c) {
	case 0:  return 4u * x;
	case 1:  return 4u * (63u - y);
	case 2:  return 4u * (63u - x);
	default: return 4u * y;
	}
}

/* Per-NAME texture variants.  Every sampler parameter is bound to the
 * base texture with its channels PERMUTED by a permutation chosen from
 * the parameter's name (FNV-1a, same hash as auto_value, mod 24; the
 * stager mirrors it and prints the permutation per sampler).  Two
 * samplers in one program therefore see two different images, and a
 * container that reports the wrong texture unit for a name - the
 * declaration-order vs first-use sampler numbering the review found on
 * 5d44ba6 - shows as the wrong image, where one shared texture could
 * not show it.  Table order is lexicographic over "RGBA": entry p,
 * position i, names the BASE channel that output channel i reads. */
static const char *const k_tex_perm[24] = {
	"RGBA", "RGAB", "RBGA", "RBAG", "RAGB", "RABG",
	"GRBA", "GRAB", "GBRA", "GBAR", "GARB", "GABR",
	"BRGA", "BRAG", "BGRA", "BGAR", "BARG", "BAGR",
	"ARGB", "ARBG", "AGRB", "AGBR", "ABRG", "ABGR",
};
static u32 g_tex_perm_offset[24];
static u32 *g_tex_perm_base[24];
static int g_tex_perm_ready[24];

static u32 fnv1a(const char *name)
{
	u32 h = 2166136261u;
	for (const unsigned char *c = (const unsigned char *)name; *c; c++) {
		h ^= (u32)*c;
		h *= 16777619u;
	}
	return h;
}

static unsigned auto_tex_perm(const char *name)
{
	return fnv1a(name) % 24u;
}

static unsigned perm_channel(unsigned p, unsigned i)
{
	switch (k_tex_perm[p][i]) {
	case 'R': return 0;
	case 'G': return 1;
	case 'B': return 2;
	default:  return 3;
	}
}

/* Texel packing is A8R8G8B8 as a big-endian u32: A<<24 | R<<16 | G<<8 | B. */
static u32 pack_texel(u32 r, u32 g, u32 b, u32 a)
{
	return (a << 24) | (r << 16) | (g << 8) | b;
}

static int ensure_perm_texture(unsigned p)
{
	if (g_tex_perm_ready[p])
		return 1;
	u32 *px = (u32 *)local_align(128, TEX_W * TEX_H * sizeof(u32));
	for (u32 y = 0; y < TEX_H; y++)
		for (u32 x = 0; x < TEX_W; x++)
			px[y * TEX_W + x] = pack_texel(
				base_texel(x, y, perm_channel(p, 0)),
				base_texel(x, y, perm_channel(p, 1)),
				base_texel(x, y, perm_channel(p, 2)),
				base_texel(x, y, perm_channel(p, 3)));
	if (cellGcmAddressToOffset(px, &g_tex_perm_offset[p]) != 0)
		return 0;
	g_tex_perm_base[p] = px;
	g_tex_perm_ready[p] = 1;
	return 1;
}

/* Cube faces (+X,-X,+Y,-Y,+Z,-Z) and volume slices have distinct
 * blue values as well as XY/alpha ramps. Each image starts on a 128-byte
 * boundary; a 64x64 face/slice is exactly 16 KiB with no mip levels. */
static u32 *g_layer_base[2][24];
static u32 g_layer_offset[2][24];
static u32 layered_texel(u32 x, u32 y, unsigned layer, unsigned perm)
{
	u32 v[4] = {4u*x, 4u*(63u-y), 16u+28u*layer, 4u*y};
	return pack_texel(v[perm_channel(perm,0)], v[perm_channel(perm,1)],
	                  v[perm_channel(perm,2)], v[perm_channel(perm,3)]);
}
static int init_layered_textures(void)
{
	for (unsigned kind=0; kind<2; kind++) {
		unsigned layers=kind ? 8u : 6u;
		for (unsigned p=0; p<24; p++) {
			u32 *pixels=(u32 *)local_align(128, layers*TEX_W*TEX_H*sizeof(u32));
			for (unsigned z=0; z<layers; z++)
				for (unsigned y=0; y<TEX_H; y++)
					for (unsigned x=0; x<TEX_W; x++)
						pixels[(z*TEX_H+y)*TEX_W+x]=layered_texel(x,y,z,p);
			g_layer_base[kind][p]=pixels;
			if (cellGcmAddressToOffset(pixels,&g_layer_offset[kind][p]) != 0) return 0;
		}
	}
	return 1;
}

static int init_procedural_texture(void)
{
	/* ALL 24 permuted images are created HERE, at init, below every
	 * per-row watermark.  The first version created them lazily inside
	 * bind_container_samplers, i.e. inside a row, from the same bump
	 * heap that judge_pair resets to its watermark after the row - so
	 * the next row's fragment ucode was copied over the image, and its
	 * texels at rows 4..6 became instruction words.  Measured: the
	 * "2-3 scanline band where the established compiler alternates pixel to pixel"
	 * (per-sampler-pixel-discrimination) and every 2..13-pixel mismatch of the gate-1 sweep
	 * under per-name images were the ucode of the following row, read
	 * back through the sampler.  24 x 16 KB of local memory is the
	 * price of never having that class again. */
	for (unsigned p = 0; p < 24; p++)
		if (!ensure_perm_texture(p))
			return 0;
	g_tex_offset = g_tex_perm_offset[0];
	return init_layered_textures();
}

/* Texture-integrity canary.  Re-reads the first TEX_CHECK_ROWS rows of
 * every permuted image from local memory and compares them with the
 * values init wrote.  Returns -1 if all intact, else the permutation
 * index whose image no longer holds its texels.  Rows 0..7 cover the
 * band the lifetime bug corrupted (rows 4..6: the next row's ucode,
 * copied from the bump heap's watermark); 24 x 2 KB of uncached reads
 * per judged row is the price.  An instrument that changes what it
 * feeds the shader must re-prove that input intact when it is sampled;
 * "the texture control was green" only proved the control's image at
 * the control's moment (2026-09-01, per-sampler-pixel-discrimination retraction). */
#define TEX_CHECK_ROWS 8
static int textures_intact(void)
{
	for (unsigned p = 0; p < 24; p++) {
		if (!g_tex_perm_ready[p])
			continue;
		const volatile u32 *px = (const volatile u32 *)g_tex_perm_base[p];
		for (u32 y = 0; y < TEX_CHECK_ROWS; y++)
			for (u32 x = 0; x < TEX_W; x++) {
				u32 want = pack_texel(
					base_texel(x, y, perm_channel(p, 0)),
					base_texel(x, y, perm_channel(p, 1)),
					base_texel(x, y, perm_channel(p, 2)),
					base_texel(x, y, perm_channel(p, 3)));
				if (px[y * TEX_W + x] != want)
					return (int)p;
			}
	}
	for (unsigned kind=0; kind<2; kind++)
		for (unsigned p=0; p<24; p++)
			for (unsigned z=0; z<(kind ? 8u : 6u); z++)
				for (unsigned y=0; y<TEX_CHECK_ROWS; y++)
					for (unsigned x=0; x<TEX_W; x++)
						if (g_layer_base[kind][p][(z*TEX_H+y)*TEX_W+x] != layered_texel(x,y,z,p))
							return (int)(24u+24u*kind+p);
	return -1;
}

/* Bind recipe from the cellgcm discard-blend sample (proven on the
 * emulator), with NEAREST filtering so the control's texel arithmetic
 * holds exactly. */
static void bind_procedural_texture(CellGcmContextData *ctx, u32 unit, unsigned perm, u32 kind)
{
	CellGcmTexture t = {0};
	t.format    = CELL_GCM_TEXTURE_A8R8G8B8
	            | CELL_GCM_TEXTURE_LN
	            | (kind == CG_SAMPLERRECT ? CELL_GCM_TEXTURE_UN : CELL_GCM_TEXTURE_NR);
	t.mipmap    = 1;
	t.dimension = kind == CG_SAMPLER3D ? CELL_GCM_TEXTURE_DIMENSION_3 : CELL_GCM_TEXTURE_DIMENSION_2;
	t.cubemap   = kind == CG_SAMPLERCUBE ? CELL_GCM_TRUE : CELL_GCM_FALSE;
	t.remap     = (CELL_GCM_TEXTURE_REMAP_REMAP <<  8)
	            | (CELL_GCM_TEXTURE_REMAP_REMAP << 10)
	            | (CELL_GCM_TEXTURE_REMAP_REMAP << 12)
	            | (CELL_GCM_TEXTURE_REMAP_REMAP << 14)
	            | (CELL_GCM_TEXTURE_REMAP_FROM_A <<  0)
	            | (CELL_GCM_TEXTURE_REMAP_FROM_R <<  2)
	            | (CELL_GCM_TEXTURE_REMAP_FROM_G <<  4)
	            | (CELL_GCM_TEXTURE_REMAP_FROM_B <<  6);
	t.width     = (u16)TEX_W;
	t.height    = (u16)TEX_H;
	t.depth     = kind == CG_SAMPLER3D ? 8 : 1;
	t.location  = CELL_GCM_LOCATION_LOCAL;
	t.pitch     = (u32)(TEX_W * sizeof(u32));
	t.offset    = kind == CG_SAMPLERCUBE ? g_layer_offset[0][perm] :
	              kind == CG_SAMPLER3D ? g_layer_offset[1][perm] : g_tex_perm_offset[perm];
	cellGcmSetTexture(ctx, (uint8_t)unit, &t);
	cellGcmSetTextureControl(ctx, (uint8_t)unit, CELL_GCM_TRUE,
	                         0, 0, CELL_GCM_TEXTURE_MAX_ANISO_1);
	cellGcmSetTextureFilter(ctx, (uint8_t)unit, 0,
	                        CELL_GCM_TEXTURE_NEAREST,
	                        CELL_GCM_TEXTURE_NEAREST,
	                        CELL_GCM_TEXTURE_CONVOLUTION_QUINCUNX);
	/* WRAP, not CLAMP_TO_EDGE (2026-09-02).  A shader that samples a
	 * window half outside 0..1 - th06's `uv : TEXCOORD1` = (u-0.5, v-0.5)
	 * - read texels 0..31 only under clamp, and the permuted alpha ramp
	 * tex0 lands on never dropped below 0.5 there, so four corpus
	 * discard witnesses (`t.a < 4/255`) read discard-blind on the
	 * ESTABLISHED side.  Under wrap any 1.0-wide window traverses every
	 * ramp wherever it sits.  The second control-texture row
	 * (sd_tex_wrap_ctrl vs its frac-based twin) proves wrapped sampling
	 * lands where the arithmetic says; it goes red on a clamp guest. */
	cellGcmSetTextureAddress(ctx, (uint8_t)unit,
	                         CELL_GCM_TEXTURE_WRAP,
	                         CELL_GCM_TEXTURE_WRAP,
	                         CELL_GCM_TEXTURE_WRAP,
	                         CELL_GCM_TEXTURE_UNSIGNED_REMAP_NORMAL,
	                         CELL_GCM_TEXTURE_ZFUNC_LESS,
	                         0);
}

/* Every CG sampler kind, by exact value: the flat family 1065..1069
 * (1D, 2D, 3D, RECT, CUBE), the three array kinds 1138..1140 and the
 * generic CG_SAMPLER 1143.  NOT a range over 1138..1143: 1141 and 1142
 * are CG_VERTEXSHADER_TYPE / CG_PIXELSHADER_TYPE (review finding).
 * Sampler kinds other than 2D, RECT, CUBE and 3D are refused,
 * so "unserved" is always loud (unsupported-sampler-kind-refusal). */
static int is_sampler_type(u32 type)
{
	return (type >= CG_SAMPLER1D && type <= CG_SAMPLERCUBE) ||
	       type == CG_SAMPLER1DARRAY || type == CG_SAMPLER2DARRAY ||
	       type == CG_SAMPLERCUBEARRAY || type == CG_SAMPLER;
}

/* Walks the container's parameter table (a flat array; "leaf" is the
 * Cg API's word, there is no tree) and binds the procedural texture to
 * every supported sampler unit it declares.  Returns the count bound, or -1
 * when a REFERENCED sampler of a kind this binder does not serve, or
 * an out-of-range unit, is declared: such a pair cannot be judged, and
 * says so rather than sampling nothing.  A declared-but-unreferenced
 * sampler is skipped: refusal is use-based, not declaration-based. */
static char g_binding_error[192];
static int bind_container_samplers(CellGcmContextData *ctx, CGprogram fpo)
{
	int n = 0;
	for (CGparameter prm = cellGcmCgGetFirstLeafParameter(fpo); prm;
	     prm = cellGcmCgGetNextLeafParameter(fpo, prm)) {
		u32 type = cellGcmCgGetParameterType(fpo, prm);
		if (!is_sampler_type(type))
			continue;
		if (!cellGcmCgGetParameterReferenced(fpo, prm))
			continue;
		u32 res = cellGcmCgGetParameterResource(fpo, prm);
		if ((type != CG_SAMPLER2D && type != CG_SAMPLERRECT &&
		     type != CG_SAMPLERCUBE && type != CG_SAMPLER3D) ||
		    res < CG_TEXUNIT0 || res > CG_TEXUNIT15) {
			snprintf(g_binding_error,sizeof(g_binding_error),"unsupported sampler %s type=%u resource=%u",
			         cellGcmCgGetParameterName(fpo,prm),type,res);
			return -1;
		}
		/* Bound BY NAME to the unit the container reports for that
		 * name, exactly as an application does: a container whose
		 * ucode samples a different unit than it reports for the
		 * name reads the wrong image. */
		const char *name = cellGcmCgGetParameterName(fpo, prm);
		unsigned perm = auto_tex_perm(name ? name : "");
		if (!ensure_perm_texture(perm))
			return -1;
		bind_procedural_texture(ctx, res - CG_TEXUNIT0, perm, type);
		n++;
	}
	return n;
}

/* ---- auto-binder: uniform values from parameter names ---- */

/* auto_value(name, k) is the k-th component of the value the binder
 * gives a uniform called `name`.  FNV-1a over the name, one integer
 * mix per component, then 0.125 + m / 2^24 with m < 2^23 - a dyadic
 * rational every float32 holds EXACTLY, so the stager can bake the
 * identical number into the control-auto twin from its own copy of
 * this arithmetic (stage-differential.ps1, Auto-Value).  Range
 * [0.125, 0.625): finite, non-zero, inside a colour channel.  The
 * contract hashes the name's BYTES as unsigned (the host hashes
 * UTF-8); Cg identifiers are ASCII in practice, so the two agree
 * without either side asserting the container's encoding. */
static float auto_value(const char *name, unsigned k)
{
	u32 h = fnv1a(name);
	u32 x = h ^ ((u32)k * 0x9E3779B1u);
	x *= 0x85EBCA6Bu;
	x ^= x >> 13;
	return 0.125f + (float)(x >> 9) / 16777216.0f;
}

/* Applies auto values to float/half vectors and matrix row records.
 * Returns the count applied, or -1 on malformed matrix records or a
 * kind the binder does not synthesise (int, bool, fixed): the pair
 * is refused rather than judged against embedded defaults. */
static unsigned matrix_rows(u32 type);
static float auto_matrix_element(const char *name, unsigned r, unsigned c);
static unsigned matrix_cols(u32 type)
{
	if (type>=CG_FLOAT1x1 && type<=CG_FLOAT4x4) return (type-CG_FLOAT1x1)%4u+1u;
	if (type>=CG_HALF1x1 && type<=CG_HALF4x4) return (type-CG_HALF1x1)%4u+1u;
	return 0;
}
/* Last bracket permits a matrix-array element M[1] to own M[1][r]. */
static int fp_matrix_leaf(CGprogram fp,const char *name)
{
	const char *br=strrchr(name,'[');
	if (!br || br==name) return 0;
	char base[128],tail; unsigned row;
	size_t len=(size_t)(br-name);
	if (len>=sizeof(base) || sscanf(br,"[%u]%c",&row,&tail)!=1) return 0;
	memcpy(base,name,len);base[len]=0;
	CGparameter parent=cellGcmCgGetNamedParameter(fp,base);
	return parent && row<matrix_rows(cellGcmCgGetParameterType(fp,parent));
}
/* Float-mode matrix negatives only (f32_gate.h recipes): an upload fault armed by
 * run_f32 around ONE draw of a control-binder-matrix-neg row's side A, and disarmed
 * right after it on every path.  Zero (no fault) everywhere else, so the default
 * path, init draws and the canary never see it.  kind 1 transpose (square shapes
 * only, so (c, r) is always in range), 2 skip row r, 3 element (r, c) +1 ULP. */
static struct { int kind, r, c; } g_mfault;

static int apply_fp_matrix(CellGcmContextData *ctx,CGprogram fp,CGparameter parent,u32 offset)
{
	const char *name=cellGcmCgGetParameterName(fp,parent);
	u32 type=cellGcmCgGetParameterType(fp,parent);
	unsigned rows=matrix_rows(type),cols=matrix_cols(type);
	if (g_mfault.kind == 1 && rows != cols) return -1;   /* transpose is defined for square shapes only */
	for (unsigned r=0;r<rows;r++) {
		char rowname[128];
		int len=snprintf(rowname,sizeof(rowname),"%s[%u]",name,r);
		if (len<0 || (size_t)len>=sizeof(rowname)) return -1;
		CGparameter leaf=cellGcmCgGetNamedParameter(fp,rowname);
		if (!leaf || cellGcmCgGetParameterVariability(fp,leaf)!=CG_UNIFORM) return -1;
		u32 lt=cellGcmCgGetParameterType(fp,leaf);
		if (lt!=CG_FLOAT+cols-1 && lt!=CG_HALF+cols-1) return -1;
		if (g_mfault.kind == 2 && (int)r == g_mfault.r) continue;   /* the row is not uploaded */
		float v[4]={0,0,0,0};
		for (unsigned c=0;c<cols;c++)
			v[c] = g_mfault.kind == 1 ? auto_matrix_element(name,c,r) : auto_matrix_element(name,r,c);
		if (g_mfault.kind == 3 && (int)r == g_mfault.r && g_mfault.c >= 0 && (unsigned)g_mfault.c < cols) {
			u32 w;
			memcpy(&w, &v[g_mfault.c], 4);
			w += 1u;
			memcpy(&v[g_mfault.c], &w, 4);
		}
		cellGcmSetFragmentProgramParameter(ctx,fp,leaf,v,offset);
	}
	return 0;
}
static int apply_auto_uniforms(CellGcmContextData *ctx, CGprogram fpo,
                               u32 fp_offset)
{
	int n = 0;
	for (CGparameter prm = cellGcmCgGetFirstLeafParameter(fpo); prm;
	     prm = cellGcmCgGetNextLeafParameter(fpo, prm)) {
		if (cellGcmCgGetParameterVariability(fpo, prm) != CG_UNIFORM)
			continue;
		u32 type = cellGcmCgGetParameterType(fpo, prm);
		if (is_sampler_type(type))
			continue;   /* the sampler half's business */
		const char *name = cellGcmCgGetParameterName(fpo, prm);
		if (!name) { snprintf(g_binding_error,sizeof(g_binding_error),"uniform has no name, type=%u",type);return -1; }
		if (fp_matrix_leaf(fpo,name)) continue;
		if (matrix_rows(type)) {
			if (apply_fp_matrix(ctx,fpo,prm,fp_offset)!=0) {
				snprintf(g_binding_error,sizeof(g_binding_error),"invalid matrix row records for %s type=%u",name,type);return -1;
			}
			n++;continue;
		}
		unsigned words;
		if (type >= CG_FLOAT && type <= CG_FLOAT4)
			words = type - CG_FLOAT + 1u;
		else if (type >= CG_HALF && type <= CG_HALF4)
			words = type - CG_HALF + 1u;
		else {
			snprintf(g_binding_error,sizeof(g_binding_error),"unsupported uniform %s type=%u",name,type);return -1;
		}
		float v[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
		for (unsigned k = 0; k < words; k++)
			v[k] = auto_value(name, k);
		cellGcmSetFragmentProgramParameter(ctx, fpo, prm, v, fp_offset);
		n++;
	}
	return n;
}

static char g_target[16] = "emulator";  /* @target manifest directive */
static int  g_rt_f32;                   /* `@rt f32`: float render-target mode (run_f32) */
static int  g_f32_cpu_readback;         /* `@readback cpu` (float mode): see f32_readback */

static void transfer_rt_to_main(CellGcmContextData *ctx, u32 rt_off, u32 rt_pitch)
{
	/* NV3089 image blit — see the readback rig for why the
	 * TransferData emitter cannot be used. */
	cellGcmSetTransferImage(ctx, CELL_GCM_TRANSFER_LOCAL_TO_MAIN,
	                        g_readback_off, rt_pitch, 0, 0,
	                        rt_off, rt_pitch, 0, 0,
	                        RT_W, RT_H, 4);
	wait_rsx_idle(ctx);
}

/* ---- container loading ---- */

/* Reads SD_ROOT-relative `rel` into a 128-aligned buffer.  Returns
 * NULL on any failure; *out_size untouched then. */
static void *load_container(const char *rel, u32 *out_size)
{
	char full[PATH_MAX_SD + sizeof(SD_ROOT)];
	snprintf(full, sizeof(full), SD_ROOT "%s", rel);

	FILE *f = fopen(full, "rb");
	if (!f)
		return NULL;
	fseek(f, 0, SEEK_END);
	long sz = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (sz <= 0) {
		fclose(f);
		return NULL;
	}
	void *buf = memalign(128, (size_t)sz);
	if (!buf) {
		fclose(f);
		return NULL;
	}
	if (fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
		free(buf);
		fclose(f);
		return NULL;
	}
	fclose(f);
	*out_size = (u32)sz;
	return buf;
}

/* ---- staged uniform sets (uniforms.txt: `set|name|x,y,z,w`) ---- */

#define MAX_UNIFORMS 64

typedef struct {
	char  set[16];
	char  name[48];
	float values[4];
} sd_uniform;

static sd_uniform g_uniforms[MAX_UNIFORMS];
static int        g_nuniforms;

/* Absent file is fine (no sets defined); a malformed LINE is not —
 * a silently dropped uniform is a pair judged against the wrong
 * values.  Returns 0 only on malformed content. */
static int load_uniforms(void)
{
	FILE *f = fopen(SD_ROOT "uniforms.txt", "r");
	if (!f)
		return 1;
	char line[256];
	int lineno = 0;
	while (fgets(line, sizeof(line), f)) {
		lineno++;
		size_t len = strlen(line);
		while (len && (line[len-1] == '\n' || line[len-1] == '\r'))
			line[--len] = 0;
		if (!len || line[0] == '#')
			continue;
		if (g_nuniforms >= MAX_UNIFORMS) {
			printf("shader-differential: uniforms.txt exceeds %d entries\n",
			       MAX_UNIFORMS);
			fclose(f);
			return 0;
		}
		sd_uniform *u = &g_uniforms[g_nuniforms];
		float v0, v1, v2, v3;
		char setbuf[16], namebuf[48];
		if (sscanf(line, "%15[^|]|%47[^|]|%f,%f,%f,%f",
		           setbuf, namebuf, &v0, &v1, &v2, &v3) != 6) {
			printf("shader-differential: uniforms.txt line %d malformed: '%s'\n",
			       lineno, line);
			fclose(f);
			return 0;
		}
		snprintf(u->set,  sizeof(u->set),  "%s", setbuf);
		snprintf(u->name, sizeof(u->name), "%s", namebuf);
		u->values[0] = v0; u->values[1] = v1;
		u->values[2] = v2; u->values[3] = v3;
		g_nuniforms++;
	}
	fclose(f);
	return 1;
}

static int uniformSetIsNone(const char *set)
{
	return !set[0] || strcmp(set, "0") == 0 || strcmp(set, "-") == 0;
}

/* Sensitivity of one image, per channel: how many distinct 8-bit levels
 * it uses and what share of its pixels sit at 0 or 255.  An image with
 * three levels per channel, or nine-tenths of it saturated, can agree
 * with a completely wrong transcription of the same shader at
 * max_delta 0 - the comparator has nothing to disagree about.  Not a
 * verdict on its own: reported in every row so a green can be read for
 * what it is worth (the vita-cg room's five false-pass shapes, all
 * "not blank, no sensitivity"). */
typedef struct {
	int levels[4];    /* distinct values per channel, R G B A */
	int saturated;    /* pixels with any channel at 0 or 255, of RT_W*RT_H */
} sd_sensitivity;

static void measure_sensitivity(const u32 *img, u32 rt_pitch, sd_sensitivity *out)
{
	static unsigned char seen[4][256];
	memset(seen, 0, sizeof(seen));
	out->saturated = 0;
	for (u32 y = 0; y < RT_H; y++)
		for (u32 x = 0; x < RT_W; x++) {
			u32 p = img[y * (rt_pitch / 4u) + x];
			int sat = 0;
			unsigned ch[4] = { (p >> 16) & 0xffu, (p >> 8) & 0xffu, p & 0xffu, (p >> 24) & 0xffu };
			for (int c = 0; c < 4; c++) {
				seen[c][ch[c]] = 1;
				if (ch[c] == 0u || ch[c] == 255u)
					sat = 1;
			}
			out->saturated += sat;
		}
	for (int c = 0; c < 4; c++) {
		int n = 0;
		for (int v = 0; v < 256; v++)
			n += seen[c][v];
		out->levels[c] = n;
	}
}

/* Fill the readback buffer before a transfer; parity alternates the
 * fill so a transfer that never lands cannot repeat a frame. */
static void fill_readback(u32 rt_pitch, int parity)
{
	u32 fill = (parity & 1) ? CLEAR_SENTINEL_ODD : CLEAR_SENTINEL_EVEN;
	for (u32 i = 0; i < (rt_pitch / 4u) * RT_H; i++)
		g_readback[i] = fill;
}

/* Pixels a draw actually painted: anything but the GPU clear mark.  The
 * readback fill is deliberately not excluded (see CLEAR_SENTINEL_EVEN). */
static int painted_pixels(const u32 *img, u32 rt_pitch)
{
	int n = 0;
	for (u32 y = 0; y < RT_H; y++)
		for (u32 x = 0; x < RT_W; x++) {
			u32 p = img[y * (rt_pitch / 4u) + x];
			if (p != GPU_CLEAR_MARK)
				n++;
		}
	return n;
}

/* The same for the zeta surface: anything but the depth clear mark.  With
 * the depth test ALWAYS and writes on, every pixel a draw covers writes
 * its Z whether or not the program exports one, so this counts drawn
 * pixels for a program that paints no colour at all. */
static int painted_depth(const u32 *img, u32 rt_pitch)
{
	int n = 0;
	for (u32 y = 0; y < RT_H; y++)
		for (u32 x = 0; x < RT_W; x++) {
			u32 p = img[y * (rt_pitch / 4u) + x];
			if (p != DEPTH_CLEAR_MARK)
				n++;
		}
	return n;
}

/* Painted over the JUDGED outputs: the most pixels any judged colour
 * target or the judged zeta surface shows drawn.  A depth-only or
 * COLOR1-only program paints nothing on colour 0, and keying painted on
 * colour 0 alone made such a program vacuous by construction (review,
 * 2026-09-06). */
static int painted_over(u32 *const *saves, int judge_mask, int judge_depth, u32 rt_pitch)
{
	int best = 0;
	for (int o = 0; o < 4; o++) {
		if (!(judge_mask & (1 << o)))
			continue;
		int n = painted_pixels(saves[o], rt_pitch);
		if (n > best) best = n;
	}
	if (judge_depth) {
		int n = painted_depth(saves[SD_OUT_Z], rt_pitch);
		if (n > best) best = n;
	}
	return best;
}

/* Poison detector.  A malformed fragment program can leave the RSX (or
 * the emulator's model of it) in a state where every later draw paints
 * nothing - measured: one general-path corpus container blanked the 61
 * rows after it, byte-copied constant pairs included, and they all read
 * "vacuous" (or, before the vacuity guard, "identical").  After every
 * gated row the rig draws the identity control's own container once;
 * if that paints nothing the state is poisoned, the run stops and
 * names the row that poisoned it, because no verdict after that point
 * would mean anything.  Cost: one small draw per row. */
static int render_side(CellGcmContextData *ctx, void *container,
                       const char *uniform_set,
                       int textures_ok, int have_tex_control,
                       u32 rt_off, u32 rt_depth_off, u32 rt_pitch,
                       u32 *save, int *warmup_draws);

static int canary_paints(CellGcmContextData *ctx, void *canary_container,
                         u32 rt_off, u32 rt_depth_off, u32 rt_pitch, u32 *save)
{
	u32 watermark = g_local_mem_heap;
	int warm = 0;
	int rc = render_side(ctx, canary_container, "0", 1, 1,
	                     rt_off, rt_depth_off, rt_pitch, save, &warm);
	g_local_mem_heap = watermark;
	if (rc != 0)
		return 0;
	return painted_pixels(save, rt_pitch) > 0;
}

/* Cost of one container, so a green can be priced (general-lowering-default compares
 * const promotion against folding on exactly these): container bytes,
 * container parameters, and the ucode split into INSTRUCTIONS and inline
 * CONST BLOCKS.  The NV40 fragment ucode is 16-byte entries, but not all
 * of them are instructions: an instruction whose source has type 2
 * (constant, low two bits of the source word) is followed by one 16-byte
 * block of immediate data.  ucode/16 counted those as instructions
 * (review finding), which for the promotion comparison would
 * report const-slot growth as instruction growth.  The words are read
 * as the guest sees them: the container stores each 32-bit word with
 * its halfwords swapped, so the type bits sit at bit 16 of the word as
 * loaded; swapping back puts them at bit 0.  Call only after
 * cellGcmCgInitProgram (render_side does that). */
typedef struct {
	u32 bytes;    /* container size */
	u32 insn;     /* fragment instructions */
	u32 consts;   /* inline 16-byte constant blocks */
	u32 params;   /* container parameter count */
	int r0_written; /* any instruction writes register 0 (the colour output) */
	u32 kil;      /* KIL instructions (opcode 0x12): the discards that reached the ucode */
	u32 written_regs; /* bit r set: some instruction writes register r (r < 32)
	                   * with a non-empty mask.  R2/R3/R4 are COLOR1..3's
	                   * registers; a declared target its ucode never writes
	                   * is named, not judged on leftovers. */
} sd_cost;

static void measure_cost(void *container, u32 bytes, sd_cost *out)
{
	CGprogram prog = (CGprogram)container;
	void *uc = NULL; u32 usz = 0;
	cellGcmCgGetUCode(prog, &uc, &usz);
	out->bytes  = bytes;
	out->params = cellGcmCgGetCountParameter(prog);
	out->insn = out->consts = 0;
	out->r0_written = 0;
	out->kil = 0;
	out->written_regs = 0;
	const u32 *w = (const u32 *)uc;
	u32 n = usz / 16, i = 0;
	while (i < n) {
		int has_const = 0;
		/* Word 0, as loaded, halfwords swapped back: destination register
		 * at bits 1..6, the write mask at bits 9..12.  Register 0 is the
		 * colour output (R0, or H0 in half precision), so a program in
		 * which no instruction writes index 0 with a non-empty mask never
		 * writes its output at all - it paints whatever the register
		 * held, the 'constant where the established compiler varies' signature the
		 * sensitivity fields reported for two days before the decode
		 * named it (implicit-colour-output, review).  Decoded per instruction, not
		 * read from any mask the container declares. */
		{
			u32 w0 = w[i * 4 + 0];
			w0 = (w0 << 16) | (w0 >> 16);
			if (((w0 >> 1) & 63u) == 0u && ((w0 >> 9) & 0xFu) != 0u)
				out->r0_written = 1;
			/* Every register with a non-empty mask, for the per-target
			 * declared-but-never-written check.  An fp16 destination (bit
			 * 7) names H registers, two per R slot; H2/H3 alias R1 and so
			 * on, and the colour targets are full-precision R2/R3/R4, so an
			 * H write to the pair is recorded under its R slot. */
			if (((w0 >> 9) & 0xFu) != 0u && !(w0 & (1u << 30))) {
				u32 reg = (w0 >> 1) & 63u;
				if (w0 & (1u << 7)) reg >>= 1;
				if (reg < 32u) out->written_regs |= 1u << reg;
			}
			/* Opcode at bits 24..29 of the swapped word; 0x12 is KIL.  A
			 * discard the compiler dropped is a KIL that is not here; a
			 * KIL that never fires is one the pixels cannot show - the
			 * judge combines this count with the painted count to name
			 * the second case (discard-blind). */
			if (((w0 >> 24) & 63u) == 0x12u)
				out->kil++;
		}
		for (int src = 1; src <= 3; src++) {
			u32 v = w[i * 4 + src];
			v = (v << 16) | (v >> 16);
			if ((v & 3u) == 2u)
				has_const = 1;
		}
		out->insn++;
		i++;
		if (has_const && i < n) {
			out->consts++;
			i++;
		}
	}
}

/* Draw the bound programs into the current RT until two consecutive
 * painted readbacks agree, then leave the frame in `save`.  Returns 0,
 * or -6 when the side painted but never repeated a frame (unstable).
 * Shared by the fragment path (render_side) and the vertex path
 * (render_vp_side) so both face the identical warm-up policy. */
/* The outputs one side of a fragment pair draws and reads back:
 * `targets` colour targets (1..4, offsets in color_offs, judged in
 * order COLOR0..), and depth when `depth` is set (zeta offset).  The
 * saves are indexed like SD_OUT_*: 0..3 colour, 4 depth; a slot not
 * selected is left untouched. */
typedef struct {
	int targets;      /* colour targets BOUND: one past the highest declared index */
	int judge_mask;   /* colour targets JUDGED (read back, compared): bit i = COLORi */
	int depth;        /* the zeta surface is judged */
	u32 color_offs[4];
	u32 depth_off;
} sd_outsel;

static int draw_readback_n(CellGcmContextData *ctx, const sd_outsel *sel,
                           u32 rt_pitch, u32 *const *saves, int *warmup_draws);

static int draw_readback(CellGcmContextData *ctx, u32 rt_off, u32 rt_pitch,
                         u32 *save, int *warmup_draws)
{
	sd_outsel sel;
	memset(&sel, 0, sizeof(sel));
	sel.targets = 1;
	sel.judge_mask = 1;
	sel.color_offs[0] = rt_off;
	u32 *saves[SD_OUT_MAX] = { save, NULL, NULL, NULL, NULL };
	return draw_readback_n(ctx, &sel, rt_pitch, saves, warmup_draws);
}

/* Multi-output form of the warm-up loop below.  One draw per try, then
 * every selected output is read back; the frame is "landed" only when
 * ALL of them repeat the previous try byte for byte - a target that
 * kept changing while colour 0 held still would otherwise be judged
 * from whichever try happened to be last.  Painted-ness is the largest
 * painted count over EVERY selected output, colour or depth, so a
 * depth-only or COLOR1-only side that paints nothing on colour 0 still
 * lands; a colour-0-only selection reduces to the old policy exactly. */
static int draw_readback_n(CellGcmContextData *ctx, const sd_outsel *sel,
                           u32 rt_pitch, u32 *const *saves, int *warmup_draws)
{
	int tries;
	int have_prev = 0;
	int stable = 0;
	int ever_painted = 0;
	const size_t bytes = (size_t)rt_pitch * RT_H;
	for (tries = 1; tries <= 10; tries++) {
		rsxDrawVertexArray(ctx, GCM_TYPE_TRIANGLE_STRIP, 0, 4);
		wait_rsx_idle(ctx);
		int painted = 0;
		int all_same = have_prev;
		for (int o = 0; o < SD_OUT_MAX; o++) {
			u32 off;
			if (o < 4) {
				if (!(sel->judge_mask & (1 << o))) continue;
				off = sel->color_offs[o];
			} else {
				if (!sel->depth) continue;
				off = sel->depth_off;
			}
			fill_readback(rt_pitch, tries);
			transfer_rt_to_main(ctx, off, rt_pitch);
			/* Painted = drawn on ANY judged output, so a depth-only or
			 * COLOR1-only program is not vacuous by construction. */
			int pp = (o == SD_OUT_Z) ? painted_depth(g_readback, rt_pitch)
			                         : painted_pixels(g_readback, rt_pitch);
			if (pp > painted) painted = pp;
			if (all_same && memcmp(saves[o], g_readback, bytes) != 0)
				all_same = 0;
			memcpy(saves[o], g_readback, bytes);
		}
		ever_painted |= painted > 0;
		if (painted > 0 && all_same) {
			stable = 1;
			break;
		}
		have_prev = painted > 0;
		if (!have_prev)
			usleep(200000);
	}
	*warmup_draws = tries;
	if (!stable && ever_painted)
		return -6;
	return 0;
}

/* Warm-up policy, stated once for draw_readback_n above: retries
 * against RPCS3's async shader compiler (see the readback rig).  A draw
 * counts as landed only when two CONSECUTIVE readbacks are byte-identical
 * AND painted: the interim program the emulator hands a never-seen shader
 * on its first draw can paint nothing (the common case) or ALMOST
 * everything (measured: 4042 and 3968 of 4096 on two general-path
 * containers, accepted by the previous any-pixel rule and reported as a
 * compiler defect for an hour).  A blank interim never qualifies; a real
 * frame costs one confirming draw.  A shader that legitimately paints
 * nothing burns the budget and is judged from the final image anyway -
 * slow, never wrong, and both sides of a pair face the identical policy.
 * The readback fill is refreshed per output per try, parity from the try
 * count, so a transfer that never lands cannot repeat a frame.  Painted
 * frames that never agreed twice in a row are reported as unstable-a/b,
 * never folded into vacuous or a plain verdict: it is the most specific
 * thing the rig can say about a shader.  Keyed on whether the side EVER
 * painted, not on its last frame (review finding). */

/* ---- one side of a pair: bind, draw (with warm-up), read back ---- */

/* Returns 0 on success; -1 if a uniform in the pair's set has no
 * matching named parameter in this side's container; -2 if the
 * container declares a sampler the auto-binder cannot serve; -3 if it
 * declares samplers while the texture control is red (textures_ok ==
 * 0); -4 if it declares samplers and the manifest carries no texture
 * control at all (have_tex_control == 0); -5 if the set is `auto` and
 * the container declares a uniform kind the binder does not
 * synthesise; -6 if the side painted but no two consecutive readbacks
 * agreed within the warm-up budget (unstable).  The caller reports which side.  Sampler checks come
 * BEFORE any draw so a withheld verdict costs nothing. */
static int render_side_n(CellGcmContextData *ctx, void *container,
                         const char *uniform_set,
                         int textures_ok, int have_tex_control,
                         const sd_outsel *sel, u32 rt_pitch,
                         u32 *const *saves, int *warmup_draws);

static int render_side(CellGcmContextData *ctx, void *container,
                       const char *uniform_set,
                       int textures_ok, int have_tex_control,
                       u32 rt_off, u32 rt_depth_off, u32 rt_pitch,
                       u32 *save, int *warmup_draws)
{
	sd_outsel sel;
	memset(&sel, 0, sizeof(sel));
	sel.targets = 1;
	sel.judge_mask = 1;
	sel.color_offs[0] = rt_off;
	sel.depth_off = rt_depth_off;
	u32 *saves[SD_OUT_MAX] = { save, NULL, NULL, NULL, NULL };
	return render_side_n(ctx, container, uniform_set, textures_ok,
	                     have_tex_control, &sel, rt_pitch, saves, warmup_draws);
}

static int render_side_n(CellGcmContextData *ctx, void *container,
                         const char *uniform_set,
                         int textures_ok, int have_tex_control,
                         const sd_outsel *sel, u32 rt_pitch,
                         u32 *const *saves, int *warmup_draws)
{
	CGprogram fpo = (CGprogram)container;
	cellGcmCgInitProgram(fpo);

	int nsamplers = bind_container_samplers(ctx, fpo);
	if (nsamplers < 0)
		return -2;
	if (nsamplers > 0 && !have_tex_control)
		return -4;
	if (nsamplers > 0 && !textures_ok)
		return -3;

	void *fp_blob_ucode; u32 fpsize = 0;
	cellGcmCgGetUCode(fpo, &fp_blob_ucode, &fpsize);
	void *fp_ucode = local_align(64, fpsize);
	memcpy(fp_ucode, fp_blob_ucode, fpsize);
	u32 fp_offset = 0;
	if (check_addr_to_offset(cellGcmAddressToOffset(fp_ucode, &fp_offset), "fp_ucode") < 0) return -9;

	/* Apply the pair's uniform set BEFORE the draw: the patch rides
	 * the FIFO's inline-transfer path against the copied ucode, so
	 * ordering relative to the draw commands is preserved. */
	if (strcmp(uniform_set, "auto") == 0) {
		if (apply_auto_uniforms(ctx, fpo, fp_offset) < 0)
			return -5;
	} else if (!uniformSetIsNone(uniform_set)) {
		for (int i = 0; i < g_nuniforms; i++) {
			if (strcmp(g_uniforms[i].set, uniform_set) != 0)
				continue;
			CGparameter prm =
				cellGcmCgGetNamedParameter(fpo, g_uniforms[i].name);
			if (!prm)
				return -1;
			cellGcmSetFragmentProgramParameter(ctx, fpo, prm,
			                                   g_uniforms[i].values,
			                                   fp_offset);
		}
	}

	/* Sentinel-fill the readback buffer so a transfer that never lands
	 * is attributable, then GPU-clear the RT to the mark the warm-up
	 * loop keys on. */
	fill_readback(rt_pitch, 0);

	/* Every selected colour target is cleared to the mark ON ITS OWN
	 * (bound as the single target 0), so a target the program never
	 * writes reads as unpainted rather than as whatever the previous
	 * row left there; then the full surface is bound and the zeta
	 * surface cleared to its mark for the same reason. */
	for (int t = 0; t < sel->targets; t++) {
		set_rt_surface(ctx, sel->color_offs[t], sel->depth_off, rt_pitch, RT_W, RT_H);
		set_draw_env(ctx, RT_W, RT_H);
		cellGcmSetClearColor(ctx, GPU_CLEAR_MARK);
		cellGcmSetClearSurface(ctx,
			GCM_CLEAR_R | GCM_CLEAR_G | GCM_CLEAR_B | GCM_CLEAR_A);
		wait_rsx_idle(ctx);
	}
	set_rt_surface_n(ctx, sel->color_offs, sel->targets, sel->depth_off,
	                 rt_pitch, RT_W, RT_H);
	set_draw_env_n(ctx, RT_W, RT_H, sel->targets, sel->depth);
	if (sel->depth) {
		cellGcmSetClearDepthStencil(ctx, DEPTH_CLEAR_MARK);
		cellGcmSetClearSurface(ctx, GCM_CLEAR_Z | GCM_CLEAR_S);
		wait_rsx_idle(ctx);
	}

	/* The shared VP's literal constants are re-uploaded on every draw:
	 * a VP row before this one uploaded ITS uniforms into the same
	 * constant bank, and a fragment row judged against clobbered VP
	 * literals would be a verdict about the wrong input.  A row that
	 * names its own vertex program (manifest vp=<path>, set by
	 * judge_pair for its duration) draws under that one instead: the
	 * instrument rows for FOG, COLOR1 and TEXCOORD4..9, which the
	 * shared VP does not write. */
	if (g_row_vp) {
		cellGcmSetVertexProgram(ctx, (CGprogram)g_row_vp, g_row_vp_ucode);
		cellGcmCgUploadInternalConsts(ctx, (CGprogram)g_row_vp);
	} else {
		cellGcmSetVertexProgram(ctx, vpo, vp_ucode);
		cellGcmCgUploadInternalConsts(ctx, vpo);
	}
	cellGcmSetVertexDataArray(ctx, position_index, 0, sizeof(vertex_t), 2,
	                          CELL_GCM_VERTEX_F, CELL_GCM_LOCATION_LOCAL,
	                          vertex_buffer_offset + offsetof(vertex_t, pos));
	cellGcmSetVertexDataArray(ctx, texcoord_index, 0, sizeof(vertex_t), 2,
	                          CELL_GCM_VERTEX_F, CELL_GCM_LOCATION_LOCAL,
	                          vertex_buffer_offset + offsetof(vertex_t, uv));
	cellGcmSetFragmentProgram(ctx, fpo, fp_offset);

	return draw_readback_n(ctx, sel, rt_pitch, saves, warmup_draws);
}


/* ---- VP rows (increment 4, gate 5): vertex containers judged on pixels ---- */

/* Rows of a matrix uniform type, 0 for a non-matrix.  The bridge's
 * cellGcmSetVertexProgramParameter uploads rows * 4 floats from the
 * value array, so the guest hands it a full row-major 4x4 whatever the
 * declared column count. */
static unsigned matrix_rows(u32 type)
{
	switch (type) {
	case CG_FLOAT1x1: case CG_FLOAT1x2: case CG_FLOAT1x3: case CG_FLOAT1x4:
	case CG_HALF1x1:  case CG_HALF1x2:  case CG_HALF1x3:  case CG_HALF1x4:
		return 1;
	case CG_FLOAT2x1: case CG_FLOAT2x2: case CG_FLOAT2x3: case CG_FLOAT2x4:
	case CG_HALF2x1:  case CG_HALF2x2:  case CG_HALF2x3:  case CG_HALF2x4:
		return 2;
	case CG_FLOAT3x1: case CG_FLOAT3x2: case CG_FLOAT3x3: case CG_FLOAT3x4:
	case CG_HALF3x1:  case CG_HALF3x2:  case CG_HALF3x3:  case CG_HALF3x4:
		return 3;
	case CG_FLOAT4x1: case CG_FLOAT4x2: case CG_FLOAT4x3: case CG_FLOAT4x4:
	case CG_HALF4x1:  case CG_HALF4x2:  case CG_HALF4x3:  case CG_HALF4x4:
		return 4;
	default:
		return 0;
	}
}

/* Matrix element (r, c) the auto-binder gives a matrix uniform `name`:
 * diagonal = auto_value(name, 4r + c) + 0.375 (in [0.5, 1)), off-diagonal
 * = (auto_value(name, 4r + c) - 0.375) / 4 (in [-1/16, 1/16)).  Both are
 * exact in float32 (auto_value is 0.125 + m / 2^24 with m < 2^23, and
 * these add or scale it by powers of two within the mantissa), so the
 * stager's twin bakes the very same numbers (Auto-Matrix).  Near
 * enough to a scaled identity that mul(mvp, position) keeps the quad
 * on screen with w > 0.375 everywhere, while every element varies with
 * the name and the position. */
static float auto_matrix_element(const char *name, unsigned r, unsigned c)
{
	float a = auto_value(name, 4u * r + c);
	return r == c ? a + 0.375f : (a - 0.375f) * 0.25f;
}

/* True when `name` is `base[k]` and `base` is a matrix parameter of the
 * container: such a leaf is one row of a matrix the walk uploads whole.
 * A float4 ARRAY element (no matrix named `base`) is not one, and keeps
 * its own synthesised value. */
static int is_matrix_row_leaf(CGprogram vp, const char *name)
{
	const char *br = strchr(name, '[');
	if (!br || br == name)
		return 0;
	char base[96];
	size_t n = (size_t)(br - name);
	if (n >= sizeof(base))
		return 0;
	memcpy(base, name, n);
	base[n] = 0;
	CGparameter parent = cellGcmCgGetNamedParameter(vp, base);
	if (!parent)
		return 0;
	return matrix_rows(cellGcmCgGetParameterType(vp, parent)) > 0;
}

/* Applies the row's uniform set to a VERTEX container: the staged set
 * by name, or `auto` synthesised from the parameter names (vectors as
 * for fragment programs, matrices via auto_matrix_element).  Returns 0;
 * -1 when a staged uniform names a parameter the container lacks; -2
 * when the container declares a sampler (vertex textures are out of
 * scope); -5 when `auto` meets a kind the binder does not synthesise
 * (int, bool, fixed). */
/* The uniform names one side actually applied, as a bounded SET: a
 * list that silently dropped a name that did not fit could make two
 * different enumerations compare equal (review finding), so an
 * overflow is recorded and withholds the verdict instead; and the two
 * sides need not enumerate in the same order - values are keyed by name
 * - so the comparison sorts first. */
#define APPLIED_MAX  32
#define APPLIED_NAME 48
typedef struct {
	char name[APPLIED_MAX][APPLIED_NAME];
	int  n;
	int  overflow;
} applied_t;

static void note_applied(applied_t *a, const char *name)
{
	if (a->n >= APPLIED_MAX || strlen(name) >= APPLIED_NAME) {
		a->overflow = 1;
		return;
	}
	strcpy(a->name[a->n++], name);
}

static int applied_cmp(const void *x, const void *y)
{
	return strcmp((const char *)x, (const char *)y);
}

static void applied_sort(applied_t *a)
{
	qsort(a->name, (size_t)a->n, APPLIED_NAME, applied_cmp);
}

static int applied_equal(applied_t *a, applied_t *b)
{
	if (a->n != b->n)
		return 0;
	applied_sort(a);
	applied_sort(b);
	for (int i = 0; i < a->n; i++)
		if (strcmp(a->name[i], b->name[i]) != 0)
			return 0;
	return 1;
}

static void applied_join(applied_t *a, char *out, size_t cap)
{
	applied_sort(a);
	out[0] = 0;
	for (int i = 0; i < a->n; i++) {
		size_t len = strlen(out);
		if (len + strlen(a->name[i]) + 2 >= cap) {
			snprintf(out + len, cap - len, "%s", len ? ",.." : "..");
			return;
		}
		snprintf(out + len, cap - len, "%s%s", len ? "," : "", a->name[i]);
	}
}

static int apply_vp_uniforms(CellGcmContextData *ctx, CGprogram vp,
                             const char *uniform_set, applied_t *applied)
{
	if (strcmp(uniform_set, "auto") == 0) {
		for (CGparameter prm = cellGcmCgGetFirstLeafParameter(vp); prm;
		     prm = cellGcmCgGetNextLeafParameter(vp, prm)) {
			if (cellGcmCgGetParameterVariability(vp, prm) != CG_UNIFORM)
				continue;
			u32 type = cellGcmCgGetParameterType(vp, prm);
			if (is_sampler_type(type))
				return -2;
			const char *name = cellGcmCgGetParameterName(vp, prm);
			if (!name)
				return -5;
			/* A matrix parameter is listed TWICE by the established compiler
			 * compiler: once as the float4x4 and once per row as a
			 * float4 leaf named m[r] at the row's own register.
			 * Synthesising the row leaves by their own names would
			 * overwrite the matrix just uploaded (measured: the first
			 * control-vp-auto boot painted auto_value("m_auto[r]") where
			 * the columns should have been).  A row leaf whose base
			 * name is a matrix parameter is the matrix's business. */
			if (is_matrix_row_leaf(vp, name))
				continue;
			float v[16];
			unsigned rows = matrix_rows(type);
			if (rows) {
				for (unsigned r = 0; r < 4; r++)
					for (unsigned c = 0; c < 4; c++)
						v[4 * r + c] = auto_matrix_element(name, r, c);
			} else {
				unsigned words;
				if (type >= CG_FLOAT && type <= CG_FLOAT4)
					words = type - CG_FLOAT + 1u;
				else if (type >= CG_HALF && type <= CG_HALF4)
					words = type - CG_HALF + 1u;
				else
					return -5;
				for (unsigned k = 0; k < 4; k++)
					v[k] = k < words ? auto_value(name, k) : 0.0f;
			}
			cellGcmSetVertexProgramParameter(ctx, prm, v);
			note_applied(applied, name);
		}
		return 0;
	}
	if (uniformSetIsNone(uniform_set))
		return 0;
	for (int i = 0; i < g_nuniforms; i++) {
		if (strcmp(g_uniforms[i].set, uniform_set) != 0)
			continue;
		CGparameter prm = cellGcmCgGetNamedParameter(vp, g_uniforms[i].name);
		if (!prm)
			return -1;
		cellGcmSetVertexProgramParameter(ctx, prm, g_uniforms[i].values);
		note_applied(applied, g_uniforms[i].name);
	}
	return 0;
}

/* Every attribute index bound with data (see attr_buffer). */
static void bind_all_attributes(CellGcmContextData *ctx)
{
	cellGcmSetVertexDataArray(ctx, 0, 0, sizeof(vertex_t), 2,
	                          CELL_GCM_VERTEX_F, CELL_GCM_LOCATION_LOCAL,
	                          vertex_buffer_offset + offsetof(vertex_t, pos));
	for (int i = 1; i <= ATTR_COUNT; i++)
		cellGcmSetVertexDataArray(ctx, (u8)i, 0, sizeof(attr_vertex_t), 4,
		                          CELL_GCM_VERTEX_F, CELL_GCM_LOCATION_LOCAL,
		                          attr_buffer_offset +
		                          (u32)(i - 1) * 4u * (u32)sizeof(attr_vertex_t));
}

/* After a VP row: disable every array the fragment path does not bind,
 * so a fragment row never draws with a stray attribute enabled. */
static void unbind_extra_attributes(CellGcmContextData *ctx)
{
	for (int i = 0; i <= ATTR_COUNT; i++)
		if (i != position_index && i != texcoord_index)
			cellGcmSetVertexDataArray(ctx, (u8)i, 0, 0, 0,
			                          CELL_GCM_VERTEX_F,
			                          CELL_GCM_LOCATION_LOCAL, 0);
}

/* The interpolated channels a VP row can judge, each through a coverage
 * FP the stager compiled (controls/vpcov_<key>.fpo) that paints that
 * channel as lane * 0.5 + 0.5 - so a lane in [-1, 1] survives RGBA8 -
 * and `cov`, which paints 1 and judges WHICH pixels the VP's position
 * covers.  The key is what the row's diagnostic names. */
typedef struct {
	const char *key;
	const char *semantic[3];   /* semantics that select it (any case) */
} vp_channel_t;

static const vp_channel_t k_vp_channels[] = {
	{ "cov",  { NULL, NULL, NULL } },
	{ "tc0",  { "TEXCOORD0", "TEXCOORD", "TEX0" } },
	{ "tc1",  { "TEXCOORD1", "TEX1", NULL } },
	{ "tc2",  { "TEXCOORD2", "TEX2", NULL } },
	{ "tc3",  { "TEXCOORD3", "TEX3", NULL } },
	{ "tc4",  { "TEXCOORD4", "TEX4", NULL } },
	{ "tc5",  { "TEXCOORD5", "TEX5", NULL } },
	{ "tc6",  { "TEXCOORD6", "TEX6", NULL } },
	{ "tc7",  { "TEXCOORD7", "TEX7", NULL } },
	{ "tc8",  { "TEXCOORD8", "TEX8", NULL } },
	{ "tc9",  { "TEXCOORD9", "TEX9", NULL } },
	{ "col0", { "COLOR0", "COLOR", "COL0" } },
	{ "col1", { "COLOR1", "COL1", NULL } },
	{ "fog",  { "FOG", "FOGC", NULL } },
};
#define N_VP_CHANNELS ((int)(sizeof(k_vp_channels) / sizeof(k_vp_channels[0])))

static void *g_vp_cov[16];
static u32   g_vp_cov_sz[16];
static int   g_vp_cov_loaded;

static void load_vp_channels(void)
{
	if (g_vp_cov_loaded)
		return;
	g_vp_cov_loaded = 1;
	for (int i = 0; i < N_VP_CHANNELS; i++) {
		char rel[64];
		snprintf(rel, sizeof(rel), "controls/vpcov_%s.fpo", k_vp_channels[i].key);
		g_vp_cov[i] = load_container(rel, &g_vp_cov_sz[i]);
	}
}

static int channel_of_semantic(const char *sem)
{
	if (!sem || !sem[0])
		return -1;
	for (int i = 1; i < N_VP_CHANNELS; i++)
		for (int k = 0; k < 3; k++)
			if (k_vp_channels[i].semantic[k] &&
			    strcasecmp(k_vp_channels[i].semantic[k], sem) == 0)
				return i;
	return -1;
}

/* VP-side outw: the channels the vertex UCODE actually writes, decoded
 * from the words rather than read from any mask the container declares
 * (the FP side's outw rule).  NV40 vertex instructions are four 32-bit
 * words, stored as the assembler laid them out (no halfword swap on the
 * vertex side): an output write sets VEC_RESULT (word 0 bit 30) or
 * SCA_RESULT (word 3 bit 12) and names the output register at word 3
 * bits 2..6 - HPOS 0, COL0 1, COL1 2, BFC0/1 3/4, FOGC 5, TC0..8
 * at 7..15. Register 6 supplies TEX9 when output-mask bit 13 is set;
 * otherwise it serves PSIZE/clip outputs. The mask disambiguates the
 * register's role; it does not establish that an instruction wrote it.
 * Mapped onto the rig's channel bits (cov = HPOS).  The
 * decoder checks itself: the LAST bit (word 3 bit 0) must sit on the
 * final instruction and on no other; otherwise it reports undecoded
 * rather than a mask read from the wrong words. */
static u32 vp_written_channels(void *container, int *decoded)
{
	void *uc = NULL; u32 usz = 0;
	cellGcmCgGetUCode((CGprogram)container, &uc, &usz);
	const u32 *w = (const u32 *)uc;
	const CgBinaryProgram *p = (const CgBinaryProgram *)container;
	const CgBinaryVertexProgram *vp = (const CgBinaryVertexProgram *)
		((const u8 *)container + p->program);
	u32 n = usz / 16, mask = 0;
	int last_ok = (n > 0 && usz % 16 == 0);
	for (u32 i = 0; i < n; i++) {
		u32 w0 = w[i * 4 + 0], w3 = w[i * 4 + 3];
		int is_last = (w3 & 1u) != 0;
		if (is_last != (i == n - 1))
			last_ok = 0;
		if (!(w0 & (1u << 30)) && !(w3 & (1u << 12)))
			continue;
		u32 dest = (w3 >> 2) & 31u;
		/* The shared no-output destination is 31. It supplies no channel,
		 * as do unsupported destination numbers; neither is TEX9. */
		mask |= sd_vp_output_channel(dest, vp->attributeOutputMask);
	}
	*decoded = last_ok;
	return mask;
}

/* Bit i set for every channel an OUT parameter of the container selects;
 * semantics no channel serves are appended to `unjudged` (POSITION and
 * PSIZE are silently accepted: the first is judged by cov, the second is
 * not interpolated). */
static u32 channel_mask_of(CGprogram vp, char *unjudged, size_t cap)
{
	u32 mask = 1u;   /* cov, always */
	for (CGparameter prm = cellGcmCgGetFirstLeafParameter(vp); prm;
	     prm = cellGcmCgGetNextLeafParameter(vp, prm)) {
		u32 dir = cellGcmCgGetParameterDirection(vp, prm);
		if (dir != CG_OUT && dir != CG_INOUT)
			continue;
		const char *sem = cellGcmCgGetParameterSemantic(vp, prm);
		int ch = channel_of_semantic(sem);
		if (ch >= 0) {
			mask |= 1u << ch;
			continue;
		}
		if (!sem || !sem[0] ||
		    strcasecmp(sem, "POSITION") == 0 || strcasecmp(sem, "HPOS") == 0 ||
		    strcasecmp(sem, "PSIZE") == 0 || strcasecmp(sem, "PSIZ") == 0)
			continue;
		size_t len = strlen(unjudged);
		if (len + strlen(sem) + 2 < cap)
			snprintf(unjudged + len, cap - len, "%s%s", len ? "," : "", sem);
	}
	return mask;
}

/* One side of a VP row: the side's VERTEX container under the channel's
 * coverage FP, every attribute bound, uniforms applied by name.  Codes
 * as render_side (-1 uniform missing, -2 sampler, -5 unsupported kind,
 * -6 unstable), plus -7 when the coverage FP is not staged. */
static int render_vp_side(CellGcmContextData *ctx, void *vp_container,
                          int channel, const char *uniform_set,
                          u32 rt_off, u32 rt_depth_off, u32 rt_pitch,
                          u32 *save, int *warmup_draws,
                          applied_t *applied)
{
	applied->n = 0;
	applied->overflow = 0;
	if (!g_vp_cov[channel])
		return -7;
	CGprogram vp = (CGprogram)vp_container;
	cellGcmCgInitProgram(vp);
	void *vp_uc = NULL; u32 vp_sz = 0;
	cellGcmCgGetUCode(vp, &vp_uc, &vp_sz);

	CGprogram fpo = (CGprogram)g_vp_cov[channel];
	cellGcmCgInitProgram(fpo);
	void *fp_blob_ucode; u32 fpsize = 0;
	cellGcmCgGetUCode(fpo, &fp_blob_ucode, &fpsize);
	void *fp_ucode = local_align(64, fpsize);
	memcpy(fp_ucode, fp_blob_ucode, fpsize);
	u32 fp_offset = 0;
	if (check_addr_to_offset(cellGcmAddressToOffset(fp_ucode, &fp_offset), "fp_ucode") < 0) return -9;

	fill_readback(rt_pitch, 0);
	set_rt_surface(ctx, rt_off, rt_depth_off, rt_pitch, RT_W, RT_H);
	set_draw_env(ctx, RT_W, RT_H);
	cellGcmSetClearColor(ctx, GPU_CLEAR_MARK);
	cellGcmSetClearSurface(ctx,
		GCM_CLEAR_R | GCM_CLEAR_G | GCM_CLEAR_B | GCM_CLEAR_A);
	wait_rsx_idle(ctx);

	cellGcmSetVertexProgram(ctx, vp, vp_uc);
	cellGcmCgUploadInternalConsts(ctx, vp);
	int rc = apply_vp_uniforms(ctx, vp, uniform_set, applied);
	if (rc != 0)
		return rc;
	bind_all_attributes(ctx);
	cellGcmSetFragmentProgram(ctx, fpo, fp_offset);
	return draw_readback(ctx, rt_off, rt_pitch, save, warmup_draws);
}

/* ---- artifacts ---- */

static void dump_artifact(const char *name, const char side, const u32 *img,
                          u32 bytes)
{
	char path[sizeof(SD_ROOT) + 96];
	snprintf(path, sizeof(path), SD_ROOT "artifacts/%s_%c.raw", name, side);
	FILE *f = fopen(path, "wb");
	if (!f)
		return;  /* artifact loss is reported via the row's artifact col */
	fwrite(img, 1, bytes, f);
	fclose(f);
}

/* ---- manifest ---- */

static sd_pair g_pairs[MAX_PAIRS];
static int     g_npairs;

/* `tier|role|name|a_path|b_path|uniform_set[|blind-ok][|vp=<path>]`,
 * '#' comments, and an optional `@target <word>` directive.  Refuses
 * malformed lines by line number: a silently skipped row is a shader
 * silently unjudged.  The optional fields may come in either order;
 * `vp=<path>` draws a fragment row under that runtime-loaded vertex
 * program (see sd_pair.vp_path).
 * The optional seventh field marks a SWEEP row (reference corpus,
 * path-pair corpus): there a discard-blind verdict is measurement
 * inventory.  A curated row carries no flag, and its contract is
 * identical AND discriminating - discard-blind fails the run (review,
 * review of 5a9630b: without this the curated list can regress from
 * discriminating to blind and still read SHADER_DIFF_OK). */
static int load_manifest(void)
{
	FILE *f = fopen(SD_ROOT "manifest.txt", "r");
	if (!f) {
		printf("shader-differential: cannot open " SD_ROOT "manifest.txt\n");
		return 0;
	}
	char line[640];
	int lineno = 0;
	while (fgets(line, sizeof(line), f)) {
		lineno++;
		size_t len = strlen(line);
		while (len && (line[len-1] == '\n' || line[len-1] == '\r'))
			line[--len] = 0;
		if (!len || line[0] == '#')
			continue;
		if (line[0] == '@') {
			if (sscanf(line, "@target %15s", g_target) == 1)
				continue;
			/* `@rt f32` selects the float render-target mode for the whole
			 * run.  It must come before any row (the parser reads the ka=/kb=
			 * fields only in that mode), and no other `@rt` value exists: an
			 * unknown one is refused like any unknown directive. */
			/* `@readback cpu`: float mode only (see g_f32_cpu_readback). */
			if (strcmp(line, "@readback cpu") == 0) {
				if (!g_rt_f32) {
					printf("shader-differential: manifest line %d: @readback cpu needs @rt f32 before it\n",
					       lineno);
					fclose(f);
					return 0;
				}
				g_f32_cpu_readback = 1;
				continue;
			}
			if (strcmp(line, "@rt f32") == 0) {
				if (g_npairs) {
					printf("shader-differential: manifest line %d: @rt f32 must precede every row\n",
					       lineno);
					fclose(f);
					return 0;
				}
				g_rt_f32 = 1;
				continue;
			}
			printf("shader-differential: manifest line %d: unknown directive '%s'\n",
			       lineno, line);
			fclose(f);
			return 0;
		}
		if (g_npairs >= MAX_PAIRS) {
			printf("shader-differential: manifest exceeds %d pairs\n", MAX_PAIRS);
			fclose(f);
			return 0;
		}
		sd_pair *p = &g_pairs[g_npairs];
		char *fields[9];
		int nf = 0;
		char *cur = line;
		fields[nf++] = cur;
		for (char *c = line; *c && nf < 9; c++) {
			if (*c == '|') {
				*c = 0;
				fields[nf++] = c + 1;
			}
		}
		/* The splitter stops at the ninth field and leaves anything after
		 * it INSIDE the ninth ('vp=x|bogus' would read as a vp= path), so a
		 * separator still present in the last field is a line with too many
		 * fields (review of 67a3f48). */
		if (nf < 6 || nf > 9 || strchr(fields[nf - 1], '|')) {
			printf("shader-differential: manifest line %d: expected 6 |-fields (up to 9 with blind-ok / vp=<path> / judge=<list>), got %d\n",
			       lineno, nf);
			fclose(f);
			return 0;
		}
		p->blind_ok = 0;
		p->vp_path[0] = 0;
		p->judge_mask_extra = 0;
		p->judge_depth_extra = 0;
		p->has_ka = p->has_kb = 0;
		p->has_expect = p->has_normal = 0;
		for (int k = 6; k < nf; k++) {
			/* expect=/normal= (the pinned words of a matrix control row) exist only in
			 * float mode and only on the two matrix control roles; anywhere else the
			 * line is refused, so no other row can carry or redirect them. */
			const int is_ew = strncmp(fields[k], "expect=", 7) == 0, is_nw = strncmp(fields[k], "normal=", 7) == 0;
			if ((is_ew || is_nw) && !(g_rt_f32 && (strcmp(fields[1], "control-binder-matrix-probe") == 0 ||
			                                       strcmp(fields[1], "control-binder-matrix-neg") == 0))) {
				printf("shader-differential: manifest line %d: '%.7s' belongs only to a float-mode matrix control row\n",
				       lineno, fields[k]);
				fclose(f);
				return 0;
			}
			if (g_rt_f32 && (strncmp(fields[k], "ka=", 3) == 0 || strncmp(fields[k], "kb=", 3) == 0 || is_ew || is_nw)) {
				/* Exactly four 8-digit hex words, comma-separated: a raw
				 * binary32 value for uniform k, never a decimal that a
				 * float parser could round.  Anything else is refused. */
				u32 *dst = is_ew ? p->expect : is_nw ? p->normal : fields[k][1] == 'a' ? p->ka : p->kb;
				const char *s = fields[k] + ((is_ew || is_nw) ? 7 : 3);
				int ok = strlen(s) == 35;
				for (int w = 0; ok && w < 4; w++) {
					u32 v = 0;
					for (int d = 0; d < 8; d++) {
						char c = s[w * 9 + d];
						int h = (c >= '0' && c <= '9') ? c - '0' :
						        (c >= 'a' && c <= 'f') ? c - 'a' + 10 : -1;
						if (h < 0) { ok = 0; break; }
						v = (v << 4) | (u32)h;
					}
					if (ok && w < 3 && s[w * 9 + 8] != ',') ok = 0;
					dst[w] = v;
				}
				if (!ok) {
					printf("shader-differential: manifest line %d: '%s' is not ka=/kb=/expect=/normal= with four 8-digit lowercase hex words\n",
					       lineno, fields[k]);
					fclose(f);
					return 0;
				}
				if (is_ew) p->has_expect = 1;
				else if (is_nw) p->has_normal = 1;
				else if (fields[k][1] == 'a') p->has_ka = 1;
				else p->has_kb = 1;
			} else if (strcmp(fields[k], "blind-ok") == 0) {
				p->blind_ok = 1;
			} else if (strncmp(fields[k], "vp=", 3) == 0 && fields[k][3]) {
				snprintf(p->vp_path, sizeof(p->vp_path), "%s", fields[k] + 3);
			} else if (g_rt_f32 && strncmp(fields[k], "judge=", 6) == 0) {
				/* float mode judges colour 0 only; an extra output it would
				 * silently ignore is refused (review of f37d5f41) */
				printf("shader-differential: manifest line %d: judge= is not supported in float mode (@rt f32 judges colour 0 only)\n",
				       lineno);
				fclose(f);
				return 0;
			} else if (strncmp(fields[k], "judge=", 6) == 0 && fields[k][6]) {
				/* Opt-in judgement of undeclared outputs: instrument rows
				 * only (see sd_pair.judge_mask_extra for why), and every
				 * member must be a known output or the line is refused -
				 * a misspelt member that parsed as nothing would leave the
				 * row judged on declarations alone, printing a clean
				 * verdict about a surface it never read. */
				if (strncmp(fields[1], "control-", 8) != 0) {
					printf("shader-differential: manifest line %d: judge= is for control-* instrument rows compiled by the same compiler on both sides, not for role '%s'\n",
					       lineno, fields[1]);
					fclose(f);
					return 0;
				}
				char *list = fields[k] + 6;
				while (*list) {
					char *comma = strchr(list, ',');
					if (comma) *comma = 0;
					if (strcmp(list, "c1") == 0)      p->judge_mask_extra |= 2;
					else if (strcmp(list, "c2") == 0) p->judge_mask_extra |= 4;
					else if (strcmp(list, "c3") == 0) p->judge_mask_extra |= 8;
					else if (strcmp(list, "z") == 0)  p->judge_depth_extra = 1;
					else {
						printf("shader-differential: manifest line %d: judge= member '%s' is not one of c1,c2,c3,z\n",
						       lineno, list);
						fclose(f);
						return 0;
					}
					if (!comma) break;
					list = comma + 1;
					if (!*list) {
						/* A trailing comma is not "one member fewer": it
						 * is a member the writer meant and did not type. */
						printf("shader-differential: manifest line %d: judge= ends in a comma with no member after it\n",
						       lineno);
						fclose(f);
						return 0;
					}
				}
			} else {
				printf("shader-differential: manifest line %d: unknown optional field '%s' (blind-ok, vp=<path> and judge=<list> are defined)\n",
				       lineno, fields[k]);
				fclose(f);
				return 0;
			}
		}
		if (strlen(fields[1]) >= sizeof(p->role)) {
			/* A role that does not fit is refused, never truncated: a
			 * control whose name lost its tail matches no validator and
			 * is judged as a corpus row, so the proving set is never
			 * complete and nothing says why (measured 2026-09-06 with a
			 * 24-byte field and three 24..27-character control roles). */
			printf("shader-differential: manifest line %d: role '%s' is longer than %u characters and would be truncated into a different role\n",
			       lineno, fields[1], (unsigned)sizeof(p->role) - 1u);
			fclose(f);
			return 0;
		}
		snprintf(p->tier,        sizeof(p->tier),        "%s", fields[0]);
		snprintf(p->role,        sizeof(p->role),        "%s", fields[1]);
		snprintf(p->name,        sizeof(p->name),        "%s", fields[2]);
		snprintf(p->a_path,      sizeof(p->a_path),      "%s", fields[3]);
		snprintf(p->b_path,      sizeof(p->b_path),      "%s", fields[4]);
		snprintf(p->uniform_set, sizeof(p->uniform_set), "%s", fields[5]);
		g_npairs++;
	}
	fclose(f);
	/* Float mode has its own standing controls and gates (run_f32): its
	 * row 0 must be control-f32-k, and a uniform-set or auto row is judged
	 * only after control-uniform / control-auto passed there.  The checks
	 * below are the default path's and stay exactly as they were. */
	if (g_rt_f32) {
		if (g_npairs < 1) {
			printf("shader-differential: f32 manifest has no rows\n");
			return 0;
		}
		return 1;
	}
	if (g_npairs < 2) {
		printf("shader-differential: manifest has %d rows; the two standing controls are mandatory\n",
		       g_npairs);
		return 0;
	}
	if (strcmp(g_pairs[0].role, "control-identical") != 0 ||
	    strcmp(g_pairs[1].role, "control-mismatch") != 0) {
		printf("shader-differential: manifest rows 1..2 must be control-identical then control-mismatch (got '%s', '%s')\n",
		       g_pairs[0].role, g_pairs[1].role);
		return 0;
	}
	/* The uniform gate is MANDATORY whenever uniforms are in play,
	 * same move as the rows-1..2 check above: a manifest that uses
	 * uniform sets without the control-uniform row would judge every
	 * uniform-dependent pair against unapplied embedded defaults and
	 * report plausible verdicts — the exact silent-non-application
	 * failure the control exists to catch, with nothing to catch it
	 * (review finding on the increment-2b commit).  This also covers
	 * the absent-uniforms.txt case: rows referencing sets are what
	 * make the file load-bearing, not the file's own presence. */
	{
		int first_uniform_row = -1, control_index = -1;
		for (int i = 0; i < g_npairs; i++) {
			if (strcmp(g_pairs[i].role, "control-uniform") == 0) {
				if (control_index < 0)
					control_index = i;
			} else if (!uniformSetIsNone(g_pairs[i].uniform_set) &&
			           first_uniform_row < 0) {
				first_uniform_row = i;
			}
		}
		if (first_uniform_row >= 0 && control_index < 0) {
			printf("shader-differential: manifest declares uniform sets but no control-uniform row — uniform-dependent verdicts would be unvalidated; refusing\n");
			return 0;
		}
		/* Existence is not enough: the judging loop clears uniforms_ok
		 * only when the control row is REACHED, so a dependent row at
		 * a lower index would be judged against unapplied defaults
		 * with the gate still open.  The standing controls are immune
		 * to this by their POSITIONAL pin on rows 1..2; this is the
		 * same conversion of convention into property, one row later
		 * (review follow-on to the existence check). */
		if (first_uniform_row >= 0 && control_index > first_uniform_row) {
			/* Note the implication for rows 1..2: the standing
			 * controls are pinned before any possible control-uniform
			 * position, so a standing control carrying a uniform set
			 * always trips this check.  That is a RULE, not an
			 * ordering accident — the comparator's own validation
			 * cannot depend on uniform application — and the message
			 * says so, so nobody tries to reorder their way out of it. */
			printf("shader-differential: manifest line order puts a uniform-dependent row (index %d) before the control-uniform row (index %d) — it would be judged before the gate can close; refusing (note: the standing controls on rows 1..2 may never carry a uniform set — the comparator's own validation cannot depend on uniform application)\n",
			       first_uniform_row, control_index);
			return 0;
		}
	}
	/* Auto gate: same two properties as the uniform gate, keyed on the
	 * literal set name `auto`.  Existence CAN be required here (the
	 * set is manifest data), and the control must precede the first
	 * auto row.  An auto row is also a uniform-dependent row, so the
	 * uniform gate above already covers its relation to control-uniform. */
	{
		int first_auto_row = -1, auto_index = -1;
		for (int i = 0; i < g_npairs; i++) {
			if (strcmp(g_pairs[i].role, "control-auto") == 0) {
				if (auto_index < 0)
					auto_index = i;
			} else if (strcmp(g_pairs[i].uniform_set, "auto") == 0 &&
			           first_auto_row < 0) {
				first_auto_row = i;
			}
		}
		if (first_auto_row >= 0 && auto_index < 0) {
			printf("shader-differential: manifest uses uniform_set=auto but has no control-auto row - synthesised values would be unvalidated against the host's; refusing\n");
			return 0;
		}
		if (first_auto_row >= 0 && auto_index > first_auto_row) {
			printf("shader-differential: manifest line order puts an auto row (index %d) before the control-auto row (index %d) - it would be judged before the gate can close; refusing\n",
			       first_auto_row, auto_index);
			return 0;
		}
	}
	/* Texture gate ordering.  Sampler use is a property of the
	 * CONTAINERS, not the manifest, so existence cannot be required at
	 * load (a sampler-declaring pair with no control is refused at
	 * judge time, status samplers-unvalidated).  Ordering CAN be: if a
	 * control-texture row exists it must precede every row that is not
	 * a control, or a sampler-declaring row would be judged before the
	 * gate can close -- the same property the uniform gate enforces. */
	{
		int tex_index = -1, first_open_row = -1;
		for (int i = 0; i < g_npairs; i++) {
			if (strcmp(g_pairs[i].role, "control-texture") == 0) {
				if (tex_index < 0)
					tex_index = i;
			} else if (strncmp(g_pairs[i].role, "control-", 8) != 0 &&
			           first_open_row < 0) {
				first_open_row = i;
			}
		}
		if (tex_index >= 0 && first_open_row >= 0 && tex_index > first_open_row) {
			printf("shader-differential: manifest line order puts a non-control row (index %d) before the control-texture row (index %d) - a sampler-declaring pair there would be judged before the gate can close; refusing\n",
			       first_open_row, tex_index);
			return 0;
		}
	}
	/* VP gate: whenever a vp- row exists, control-vp-identical and
	 * control-vp-mismatch must exist and precede it (the VP comparator
	 * is validated by them the way rows 1..2 validate the fragment
	 * one), and an auto vp row needs control-vp-auto before it. */
	{
		int first_vp = -1, first_vp_auto = -1;
		int ident = -1, mism = -1, vauto = -1;
		for (int i = 0; i < g_npairs; i++) {
			const char *role = g_pairs[i].role;
			if (strcmp(role, "control-vp-identical") == 0) { if (ident < 0) ident = i; }
			else if (strcmp(role, "control-vp-mismatch") == 0) { if (mism < 0) mism = i; }
			else if (strcmp(role, "control-vp-auto") == 0) { if (vauto < 0) vauto = i; }
			else if (strncmp(role, "vp-", 3) == 0) {
				if (first_vp < 0) first_vp = i;
				if (first_vp_auto < 0 && strcmp(g_pairs[i].uniform_set, "auto") == 0)
					first_vp_auto = i;
			}
		}
		if (first_vp >= 0 && (ident < 0 || mism < 0)) {
			printf("shader-differential: manifest has vp rows but no control-vp-identical/control-vp-mismatch pair - the VP comparator would be unvalidated; refusing\n");
			return 0;
		}
		if (first_vp >= 0 && (ident > first_vp || mism > first_vp)) {
			printf("shader-differential: manifest line order puts a vp row (index %d) before its comparator controls (indices %d, %d); refusing\n",
			       first_vp, ident, mism);
			return 0;
		}
		if (first_vp_auto >= 0 && (vauto < 0 || vauto > first_vp_auto)) {
			printf("shader-differential: manifest has an auto vp row (index %d) without a control-vp-auto row before it (index %d); refusing\n",
			       first_vp_auto, vauto);
			return 0;
		}
	}
	return 1;
}

/* ---- pair judgment ---- */

/* Path-pair premise coupling: the row before <shader>@paths must be an
 * identical reference row whose side A is THE SAME CONTAINER as the
 * path-pair row's side A (compared by a_path, not by name: the default
 * container is the actual measurement premise, and a name stem can collide).
 * The stager always emits them that way, but that is a property of the
 * stager, and the gate lives here: a hand-edited manifest that put
 * shader X's measurement before shader Y's pair would otherwise judge Y on
 * X's premise with a confident verdict (review findings on the
 * path-pair role, differential-pair-isolation family). */

typedef struct {
	const char *status;      /* identical | mismatch | load-failed-a/b */
	int  max_delta;
	int  diff_pixels;
	int  total_pixels;
	long elapsed_ms;
	int  painted_a;          /* pixels a side painted (not the GPU clear mark) */
	int  painted_b;
	u32  kil_a;              /* KIL instructions decoded per side */
	u32  kil_b;
	int  diff_channels;      /* VP rows: channels that judged mismatch */
	char diff_channel[8];    /* VP rows: the channel key when exactly one differs */
	/* Every declared output (differential-manifest-judging): which outputs the row judged
	 * and what each said.  Indexed like SD_OUT_*; out_maxd for depth is
	 * in Z24 units (the zeta word's high 24 bits), colour in 8-bit
	 * levels.  The row's max_delta stays the worst COLOUR delta and its
	 * diff_pixels the worst over every output, so a depth delta cannot
	 * masquerade as a colour level. */
	int  out_targets;        /* colour targets BOUND, 1..4 (one past the highest declared) */
	int  out_mask;           /* colour targets JUDGED, bit i = COLORi; 0 for a depth-only pair */
	int  out_depth;          /* the zeta surface was judged */
	int  out_diff[SD_OUT_MAX];
	int  out_maxd[SD_OUT_MAX];
	int  depth_flag_a;       /* the container's depthReplace, per side */
	int  depth_flag_b;
	int  color_mask_a;       /* COLORn declared, per side */
	int  color_mask_b;
	char diagnostic[640];  /* a fully opted-in row (judge=c1,c2,c3,z) needs ~520 */
	char artifact[96];
} sd_result;

/* ---- declared outputs (differential-manifest-judging) ----
 * Read from the container BYTES, the same way the bridge header's own
 * parameter walk does: header words are big-endian u32 at file offsets
 * 12 (parameterCount), 16 (parameterArray) and 20 (program); parameter
 * records are 48 bytes - type, res, var, resIndex, name, defaultValue,
 * embeddedConstants, semantic (+28), direction (+32), paramno, isReferenced,
 * isShared - with CG_OUT 0x1002 and CG_INOUT 0x1003 in the direction word.
 * depthReplace is the byte at program+20.  Every offset here was read
 * out of reference containers on 2026-09-06 (the first draft put the
 * direction at +44 and found no outputs at all - measured on the four-
 * target control, which is what the control is for). */
typedef struct {
	int color_mask;      /* bit i: COLORi declared as an output (COLOR = COLOR0) */
	int depth_declared;  /* a DEPTH output parameter exists */
	int depth_replace;   /* the program header flag: depth is exported */
} sd_outdecl;

static u32 be32_at(const u8 *b, u32 off)
{
	return ((u32)b[off] << 24) | ((u32)b[off + 1] << 16) |
	       ((u32)b[off + 2] << 8) | (u32)b[off + 3];
}

/* Derive a container's declared outputs from its parameter table and its
 * program header; nothing is assumed.  An `out` record (direction 0x1002 or
 * 0x1003) whose semantic is "DEPTH" declares depth; "COLOR1".."COLOR3"
 * declare that target; every other out semantic - "COLOR", "COLOR0", and
 * the EMPTY string the established compiler records for an unsemanticked `out float4
 * c` (which it binds to COLOR0; a bare unsemanticked return value it
 * refuses, C5029) - declares colour 0.  Measured 2026-09-06 on reference
 * containers.  A container declaring nothing is named by the judge, never
 * seeded with colour 0: the first draft seeded bit 0 and so could not tell
 * a depth-only or COLOR1-only program from one writing colour 0 (review). */
static void fp_declared_outputs(const void *container, u32 size, sd_outdecl *o)
{
	const u8 *b = (const u8 *)container;
	memset(o, 0, sizeof(*o));
	if (size < 32)
		return;
	u32 count = be32_at(b, 12);
	u32 parr  = be32_at(b, 16);
	u32 prog  = be32_at(b, 20);
	if (prog + 21u <= size)
		o->depth_replace = b[prog + 20] ? 1 : 0;
	for (u32 i = 0; i < count; i++) {
		u32 rec = parr + i * 48u;
		if (rec + 48u > size)
			break;
		u32 dir = be32_at(b, rec + 32);
		if (dir != 0x1002u && dir != 0x1003u)
			continue;
		u32 semoff = be32_at(b, rec + 28);
		const char *sem = (semoff != 0 && semoff < size) ? (const char *)b + semoff : "";
		if (strncmp(sem, "DEPTH", 5) == 0)
			o->depth_declared = 1;
		else if (strncmp(sem, "COLOR", 5) == 0 && sem[5] >= '1' && sem[5] <= '3')
			o->color_mask |= 1 << (sem[5] - '0');
		else
			o->color_mask |= 1;
	}
}

/* The register a colour target lives in: COLOR0 R0, COLOR1 R2, COLOR2 R3,
 * COLOR3 R4 (measured; R1 is result.depth and is skipped).  Never
 * "the Nth register". */
static const int k_color_target_reg[4] = { 0, 2, 3, 4 };

/* The proving sets.  Every member must run and pass before its gate
 * opens; the stager writes them ahead of the first corpus row. */
enum {
	SD_MRT_C_IDENT       = 1,   /* control-mrt-identical      */
	SD_MRT_C_MIS         = 2,   /* control-mrt-mismatch       */
	SD_MRT_C_SPARSE_ID   = 4,   /* control-sparse-identical   */
	SD_MRT_C_SPARSE_MIS  = 8,   /* control-sparse-mismatch    */
	SD_MRT_C_SPARSE_SKIP = 16,  /* control-sparse-skip        */
	SD_MRT_C_ALL         = 31
};
enum {
	SD_DEP_C_IDENT     = 1,     /* control-depth-identical     */
	SD_DEP_C_MIS       = 2,     /* control-depth-mismatch      */
	SD_DEP_C_BLIND     = 4,     /* control-depth-blind         */
	SD_DEP_C_ONLY_ID   = 8,     /* control-depthonly-identical */
	SD_DEP_C_ONLY_MIS  = 16,    /* control-depthonly-mismatch  */
	SD_DEP_C_ALL       = 31
};
/* The proving roles by EXACT name - the same set the validators below
 * recognise.  Membership, never a prefix, decides which rows are exempt
 * from the gate they open: a misspelt "control-depth-unknown" matches
 * no validator, so it is an ordinary row and an ordinary row that
 * exports depth is withheld until the set has passed, never let
 * through on the strength of its name (review finding). */
static const char *const k_mrt_control_roles[] = {
	"control-mrt-identical", "control-mrt-mismatch", "control-sparse-identical",
	"control-sparse-mismatch", "control-sparse-skip"
};
static const char *const k_depth_control_roles[] = {
	"control-depth-identical", "control-depth-mismatch", "control-depth-blind",
	"control-depthonly-identical", "control-depthonly-mismatch"
};
static int role_in_set(const char *role, const char *const *set, int n)
{
	for (int i = 0; i < n; i++)
		if (strcmp(role, set[i]) == 0)
			return 1;
	return 0;
}
/* 0: the set has not fully run; 1: it ran and a member failed; 2: open. */
static int gate_state(unsigned seen, unsigned pass, unsigned all)
{
	if (seen != all) return 0;
	return pass == all ? 2 : 1;
}

static long now_ms(void)
{
	struct timeval tv;
	gettimeofday(&tv, NULL);
	return (long)(tv.tv_sec * 1000L + tv.tv_usec / 1000L);
}

/* A control for one texture kind says nothing about another. Every bit
 * is a distinct, named proving row; duplicates cannot fill missing rows. */
static const char *const k_binder_roles[4]={"control-binder-rect","control-binder-cube","control-binder-volume","control-binder-matrix"};
static const char *const k_binder_prefix[4]={"binder_rect_","binder_cube_","binder_volume_","binder_matrix_"};
static const unsigned k_binder_expected[4]={3u,63u,1023u,15u};
static unsigned g_binder_pass[4],g_binder_failed;
static int binder_group(const char *role)
{
	for (int i=0;i<4;i++) if (strcmp(role,k_binder_roles[i])==0) return i;
	return -1;
}
static unsigned binder_ready(void)
{
	unsigned ready=0;
	for (unsigned i=0;i<4;i++)
		if (g_binder_pass[i]==k_binder_expected[i] && !(g_binder_failed&(1u<<i))) ready|=1u<<i;
	return ready;
}
static unsigned binder_needed(CGprogram fp,int automatic)
{
	unsigned mask=0;
	for (CGparameter p=cellGcmCgGetFirstLeafParameter(fp);p;p=cellGcmCgGetNextLeafParameter(fp,p)) {
		u32 type=cellGcmCgGetParameterType(fp,p);
		if (cellGcmCgGetParameterReferenced(fp,p)) {
			if (type==CG_SAMPLERRECT) mask|=1u;
			if (type==CG_SAMPLERCUBE) mask|=2u;
			if (type==CG_SAMPLER3D) mask|=4u;
		}
		if (automatic && cellGcmCgGetParameterVariability(fp,p)==CG_UNIFORM && matrix_rows(type)) mask|=8u;
	}
	return mask;
}
static int binder_control_result(const sd_pair *p,const sd_result *result)
{
	int group=binder_group(p->role);
	if (group<0) return 0;
	unsigned row=32;char tail;
	size_t len=strlen(k_binder_prefix[group]);
	if (strncmp(p->name,k_binder_prefix[group],len)!=0 ||
	    sscanf(p->name+len,"%u%c",&row,&tail)!=1 || row>=32 ||
	    !(k_binder_expected[group]&(1u<<row))) {
		g_binder_failed|=1u<<group;return -1;
	}
	/* The wrong-slice witness must see the known depth difference,
	 * not merely any error or mismatch. All other rows are exact twins. */
	int valid = group==2 && row==9
		? strcmp(result->status,"mismatch")==0 && result->max_delta==28 &&
		  result->diff_pixels==RT_W*RT_H && result->total_pixels==RT_W*RT_H
		: strcmp(result->status,"identical")==0;
	if (!valid) { g_binder_failed|=1u<<group;return -1; }
	g_binder_pass[group]|=1u<<row;
	return 1;
}

static void judge_pair(CellGcmContextData *ctx, const sd_pair *p,
                       int textures_ok, int have_tex_control,
                       int mrt_gate, int depth_gate,
                       const u32 *rt_a_offs, const u32 *rt_b_offs, u32 rt_depth_off,
                       u32 rt_pitch, u32 *const *save_a, u32 *const *save_b,
                       sd_result *r)
{
	long t0 = now_ms();
	r->status = "identical";
	/* Zeroed here, not only on the full path: a control row that exits
	 * early (load failed, unstable) still has its painted/kil fields
	 * printed by its validator, and an uninitialised sd_result would
	 * print stack (review of 5a9630b). */
	r->painted_a = r->painted_b = 0;
	r->kil_a = r->kil_b = 0;
	r->max_delta = 0;
	r->diff_pixels = 0;
	r->total_pixels = RT_W * RT_H;
	r->out_targets = 1;
	r->out_mask = 0;
	r->out_depth = 0;
	memset(r->out_diff, 0, sizeof(r->out_diff));
	memset(r->out_maxd, 0, sizeof(r->out_maxd));
	r->depth_flag_a = r->depth_flag_b = 0;
	r->color_mask_a = r->color_mask_b = 0;
	r->diagnostic[0] = 0;
	snprintf(r->diagnostic, sizeof(r->diagnostic), "-");
	snprintf(r->artifact, sizeof(r->artifact), "-");

	u32 sz_a = 0, sz_b = 0;
	void *cont_a = load_container(p->a_path, &sz_a);
	if (!cont_a) {
		r->status = "load-failed-a";
		snprintf(r->diagnostic, sizeof(r->diagnostic), "cannot read %s", p->a_path);
		r->elapsed_ms = now_ms() - t0;
		return;
	}
	void *cont_b = load_container(p->b_path, &sz_b);
	if (!cont_b) {
		free(cont_a);
		r->status = "load-failed-b";
		snprintf(r->diagnostic, sizeof(r->diagnostic), "cannot read %s", p->b_path);
		r->elapsed_ms = now_ms() - t0;
		return;
	}

	/* Local-memory watermark: each side bump-allocates ucode; restore
	 * after judging so a long corpus run cannot exhaust local memory.
	 * Safe because both draws are idle-waited before we return. */
	u32 watermark = g_local_mem_heap;

	/* The uniform control is asymmetric BY DESIGN: side A outputs the
	 * uniform, side B has the value baked and declares no parameter,
	 * so its set applies to side A only.  Every other role applies
	 * the set to both sides. */
	const char *set_b = (strcmp(p->role, "control-uniform") == 0 ||
	                     strcmp(p->role, "control-auto") == 0)
		? "0" : p->uniform_set;

	/* The texture control is the one row that may declare samplers
	 * while the gate is closed: it is the row that opens it. */
	int tex_ok_here = textures_ok ||
	                  strcmp(p->role, "control-texture") == 0;

	/* A row that names its vertex program draws BOTH sides under it.
	 * Loaded here and released after the renders, so no later row can
	 * inherit it; a load failure is the row's own status. */
	void *row_vp = NULL;
	if (p->vp_path[0]) {
		u32 vsz = 0;
		row_vp = load_container(p->vp_path, &vsz);
		if (!row_vp) {
			r->status = "load-failed-vp";
			snprintf(r->diagnostic, sizeof(r->diagnostic),
			         "row vertex program %s did not load", p->vp_path);
			g_local_mem_heap = watermark;
			free(cont_a);
			free(cont_b);
			r->elapsed_ms = now_ms() - t0;
			return;
		}
		cellGcmCgInitProgram((CGprogram)row_vp);
		u32 vusz = 0;
		cellGcmCgGetUCode((CGprogram)row_vp, &g_row_vp_ucode, &vusz);
		g_row_vp = row_vp;
	}
	/* Which outputs this pair judges: every colour target EITHER side
	 * declares (the highest declared index sets the bound count, so a
	 * one-sided declaration is judged and shows as a mismatch on that
	 * target rather than vanishing), and depth when EITHER side's
	 * container carries depthReplace - the flag, never the declaration
	 * alone (see fp_declared_outputs). */
	sd_outdecl decl_a, decl_b;
	fp_declared_outputs(cont_a, sz_a, &decl_a);
	fp_declared_outputs(cont_b, sz_b, &decl_b);
	/* A fragment comparison cannot use an interpolator its bound VP
	 * never writes. The shared VP supplies TEX0..3 only; corpus shaders
	 * reading TEX4..6 previously produced false mismatches on leftovers.
	 * Check both sides before any draw. The explicit row VP is the same
	 * one render_side_n binds, and its writes come from the existing ucode
	 * decoder rather than its declared output mask. */
	{
		int decoded = 0;
		u32 supplied = vp_written_channels(row_vp ? row_vp : vpo, &decoded);
		u32 missing[2] = { 0, 0 };
		const void *inputs[2] = { cont_a, cont_b };
		u32 sizes[2] = { sz_a, sz_b };
		for (int side = 0; side < 2; ++side) {
			const u8 *bytes = (const u8 *)inputs[side];
			if (sizes[side] < 32) { decoded = 0; break; }
			u32 prog = be32_at(bytes, 20);
			if (prog < 32 || prog > sizes[side] || sizes[side] - prog < 22) {
				decoded = 0; break;
			}
			missing[side] = sd_missing_input_channels(be32_at(bytes, prog + 4), supplied);
			if (missing[side] & 0x80000000u) decoded = 0;
		}
		if (!decoded) {
			r->status = "input-varying-undecoded";
			snprintf(r->diagnostic, sizeof(r->diagnostic), "cannot establish FP input / VP output channel coverage; neither side drawn");
		} else if (missing[0] || missing[1]) {
			r->status = "input-varying-unwritten";
			snprintf(r->diagnostic, sizeof(r->diagnostic),
			         "VP supplies channels 0x%x; missing FP channels a=0x%x b=0x%x (TEX0..9 bits 1..10, COL0/1 11/12, FOG 13); neither side drawn",
			         supplied, missing[0], missing[1]);
		}
	}
	r->color_mask_a = decl_a.color_mask;
	r->color_mask_b = decl_b.color_mask;
	r->depth_flag_a = decl_a.depth_replace;
	r->depth_flag_b = decl_b.depth_replace;
	/* Two different numbers that coincide only in the dense case: the
	 * JUDGED colour set is the union of what the two sides declare; the
	 * BOUND target count is one past the highest declared index, because
	 * targets are positional.  A bound-but-undeclared target (COLOR1
	 * under a COLOR0+COLOR2 program) receives whatever its register R2
	 * held, and R2 is ordinary scratch for that program: comparing it
	 * would compare two allocators' scratch choices - a false mismatch
	 * when they differ and a false identical when they agree (review,
	 * review 2026-09-06).  Only judged outputs are read back or compared. */
	int judge_mask = decl_a.color_mask | decl_b.color_mask;
	/* ... except for an instrument row that opts in (judge=): a bind
	 * defect writes a surface the container never declared, and an
	 * instrument that only looks where the declaration points cannot
	 * see it (review, half-colour-depth-control).  The opted-in outputs are judged
	 * with the ordinary comparison - identical means nothing
	 * distinguishable was written - and the row still waits behind the
	 * proving gates below like any other. */
	judge_mask |= p->judge_mask_extra;
	int targets = 1;
	for (int t = 1; t < 4; t++)
		if (judge_mask & (1 << t))
			targets = t + 1;
	int judge_depth = decl_a.depth_replace || decl_b.depth_replace || p->judge_depth_extra;
	r->out_targets = targets;
	r->out_mask = judge_mask;
	r->out_depth = judge_depth;
	if (judge_mask == 0 && !judge_depth) {
		r->status = "no-declared-outputs";
		snprintf(r->diagnostic, sizeof(r->diagnostic),
		         "neither container declares a colour target or exports depth (DEPTH declared a=%d b=%d)",
		         decl_a.depth_declared, decl_b.depth_declared);
	}

	/* GATE EXISTENCE IS NOT GATE SUCCESS.  A row that needs the MRT or
	 * depth instrument is withheld, never judged blind, unless the
	 * instrument's COMPLETE proving set has already run and passed ahead
	 * of it in this manifest (gate 0: incomplete or not yet run; 1: a
	 * control failed; 2: open).  The proving rows themselves are exempt,
	 * by exact role name: they are what open the gate. */
	int is_mrt_control = role_in_set(p->role, k_mrt_control_roles,
	                                 (int)(sizeof(k_mrt_control_roles) / sizeof(k_mrt_control_roles[0])));
	int is_depth_control = role_in_set(p->role, k_depth_control_roles,
	                                   (int)(sizeof(k_depth_control_roles) / sizeof(k_depth_control_roles[0])));
	if (strcmp(r->status, "identical") == 0 && (judge_mask & ~1) && !is_mrt_control) {
		if (mrt_gate == 0) {
			r->status = "mrt-unvalidated";
			snprintf(r->diagnostic, sizeof(r->diagnostic),
			         "container declares colour targets beyond c0 (judged mask 0x%x, %d bound) but the MRT proving set has not run and passed ahead of this row",
			         judge_mask, targets);
		} else if (mrt_gate == 1) {
			r->status = "mrt-invalid";
			snprintf(r->diagnostic, sizeof(r->diagnostic), "skipped: an MRT proving control failed");
		}
	}
	if (strcmp(r->status, "identical") == 0 && judge_depth && !is_depth_control) {
		if (depth_gate == 0) {
			r->status = "depth-unvalidated";
			snprintf(r->diagnostic, sizeof(r->diagnostic),
			         "container exports depth (depthReplace a=%d b=%d) but the depth proving set has not run and passed ahead of this row",
			         decl_a.depth_replace, decl_b.depth_replace);
		} else if (depth_gate == 1) {
			r->status = "depth-invalid";
			snprintf(r->diagnostic, sizeof(r->diagnostic), "skipped: a depth proving control failed");
		}
	}
	/* New binder kinds may draw only after their own proving set. A
	 * proving row bypasses its own bit, never another kind's gate. */
	unsigned needed=binder_needed(cont_a,strcmp(p->uniform_set,"auto")==0) |
	                binder_needed(cont_b,strcmp(set_b,"auto")==0);
	int proving=binder_group(p->role);
	unsigned available=binder_ready() | (proving>=0 ? (1u<<(unsigned)proving) : 0u);
	if (strcmp(r->status,"identical")==0 && (needed & ~available)) {
		r->status="binder-unvalidated";
		snprintf(r->diagnostic,sizeof(r->diagnostic),
		         "missing/red proving set: required=0x%x ready=0x%x failed=0x%x (RECT=1 CUBE=2 3D=4 matrix=8)",
		         needed,binder_ready(),g_binder_failed);
	}
	/* Both sides declare DEPTH but only one exports it: the same source
	 * compiled to two different contracts.  A red before any draw. */
	if (strcmp(r->status, "identical") == 0 &&
	    decl_a.depth_declared && decl_b.depth_declared &&
	    decl_a.depth_replace != decl_b.depth_replace) {
		r->status = "depth-export-flag-differs";
		snprintf(r->diagnostic, sizeof(r->diagnostic),
		         "both containers declare DEPTH but depthReplace a=%d b=%d",
		         decl_a.depth_replace, decl_b.depth_replace);
	}
	if (strcmp(r->status, "identical") != 0) {
		g_row_vp = NULL;
		g_row_vp_ucode = NULL;
		g_local_mem_heap = watermark;
		free(cont_a);
		free(cont_b);
		free(row_vp);
		r->elapsed_ms = now_ms() - t0;
		return;
	}

	sd_outsel sel_a, sel_b;
	memset(&sel_a, 0, sizeof(sel_a));
	memset(&sel_b, 0, sizeof(sel_b));
	sel_a.targets = sel_b.targets = targets;
	sel_a.judge_mask = sel_b.judge_mask = judge_mask;
	sel_a.depth = sel_b.depth = judge_depth;
	for (int t = 0; t < 4; t++) {
		sel_a.color_offs[t] = rt_a_offs[t];
		sel_b.color_offs[t] = rt_b_offs[t];
	}
	sel_a.depth_off = sel_b.depth_off = rt_depth_off;

	int warm_a = 0, warm_b = 0;
	int ua = render_side_n(ctx, cont_a, p->uniform_set, tex_ok_here,
	                       have_tex_control, &sel_a, rt_pitch, save_a, &warm_a);
	int ub = ua == 0
		? render_side_n(ctx, cont_b, set_b, tex_ok_here,
		                have_tex_control, &sel_b, rt_pitch, save_b, &warm_b)
		: 0;

	/* Cost metrics are taken HERE, while both containers are live: the
	 * first version of the cost column read them after the frees below
	 * (review finding: use-after-free that only looked stable
	 * because the heap had not been reused yet). */
	sd_cost cost_a, cost_b;
	measure_cost(cont_a, sz_a, &cost_a);
	measure_cost(cont_b, sz_b, &cost_b);

	g_row_vp = NULL;
	g_row_vp_ucode = NULL;
	g_local_mem_heap = watermark;
	free(cont_a);
	free(cont_b);
	free(row_vp);

	if (ua != 0 || ub != 0) {
		int rc = ua != 0 ? ua : ub;
		char side = ua != 0 ? 'a' : 'b';
		switch (rc) {
		case -1:
			r->status = side == 'a' ? "uniform-missing-a" : "uniform-missing-b";
			snprintf(r->diagnostic, sizeof(r->diagnostic),
			         "set '%s' names a parameter the container lacks",
			         p->uniform_set);
			break;
		case -9:
			r->status = side == 'a' ? "offset-failed-a" : "offset-failed-b";
			snprintf(r->diagnostic, sizeof(r->diagnostic),
			         "cellGcmAddressToOffset failed for fp_ucode");
			break;
		case -2:
			r->status = side == 'a' ? "sampler-unsupported-a" : "sampler-unsupported-b";
			snprintf(r->diagnostic, sizeof(r->diagnostic),
			         "%s", g_binding_error);
			break;
		case -3:
			r->status = "textures-invalid";
			snprintf(r->diagnostic, sizeof(r->diagnostic),
			         "skipped: control-texture failed");
			break;
		case -4:
			r->status = "samplers-unvalidated";
			snprintf(r->diagnostic, sizeof(r->diagnostic),
			         "container declares samplers but the manifest has no control-texture row");
			break;
		case -6:
			r->status = side == 'a' ? "unstable-a" : "unstable-b";
			snprintf(r->diagnostic, sizeof(r->diagnostic),
			         "10 draws, no two consecutive readbacks agreed: output varies between draws");
			break;
		case -5:
			r->status = side == 'a' ? "uniform-unsupported-a" : "uniform-unsupported-b";
			snprintf(r->diagnostic, sizeof(r->diagnostic),
			         "%s", g_binding_error);
			break;
		default:
			/* A code this switch does not know must not borrow a
			 * confident status it does not deserve (review finding on
			 * the 3a commit, the differential-pair-isolation family). */
			r->status = "internal-error";
			snprintf(r->diagnostic, sizeof(r->diagnostic),
			         "render_side returned unmapped code %d on side %c", rc, side);
			break;
		}
		r->elapsed_ms = now_ms() - t0;
		return;
	}

	/* Vacuity guard, the differential harness's dumbest failure at row
	 * level: two sides that both painted NOTHING agree byte-for-byte
	 * and would read identical.  Such a pair carries no information
	 * about the compiler and is reported as vacuous, never identical.
	 * (First real corpus sweep: 62 of 63 pairs would have passed this
	 * way while RPCS3 was rejecting programs for invalid registers.) */
	int painted_a = painted_over(save_a, judge_mask, judge_depth, rt_pitch);
	int painted_b = painted_over(save_b, judge_mask, judge_depth, rt_pitch);
	r->painted_a = painted_a;
	r->painted_b = painted_b;
	r->kil_a = cost_a.kil;
	r->kil_b = cost_b.kil;
	if (painted_a == 0 && painted_b == 0) {
		r->status = "vacuous";
		snprintf(r->diagnostic, sizeof(r->diagnostic),
		         "no pixel painted on either side over the judged outputs (mask 0x%x depth %d)", judge_mask, judge_depth);
		r->elapsed_ms = now_ms() - t0;
		return;
	}

	/* Raw-byte compare, once per judged output.  Colour: A8R8G8B8 both
	 * sides, per-u32 walk with per-channel deltas, max_delta in 8-bit
	 * steps.  Depth: the zeta word's high 24 bits, delta in Z24 units
	 * (the control-depth-mismatch row pins that layout by expecting the
	 * arithmetic delta of its known offset).  The row's max_delta is the
	 * worst COLOUR delta, its diff_pixels the worst count over every
	 * output, and every output's own numbers go into the diagnostic. */
	/* The row's own artifact name (artifacts/<name>_{a,b}.raw) belongs to
	 * ONE primary output, chosen once: colour 0 when judged, else the
	 * lowest judged colour target, else depth.  Every other differing
	 * output is dumped under a suffixed name (_c1/_c2/_c3/_z), so a
	 * c1+c2 or c1+depth row keeps every image rather than the last one
	 * written over the others (review finding).  The SDIFF artifact
	 * field names the first image actually dumped. */
	int primary = judge_depth ? SD_OUT_Z : -1;
	for (int o = 3; o >= 0; o--)
		if (judge_mask & (1 << o))
			primary = o;
	int any_diff = 0;
	for (int o = 0; o < SD_OUT_MAX; o++) {
		if (o < 4 ? !(judge_mask & (1 << o)) : !judge_depth)
			continue;
		int diff = 0, maxd = 0;
		for (int i = 0; i < RT_W * RT_H; i++) {
			u32 a = save_a[o][i], b = save_b[o][i];
			if (a == b)
				continue;
			diff++;
			if (o == SD_OUT_Z) {
				long dz = (long)(a >> 8) - (long)(b >> 8);
				if (dz < 0) dz = -dz;
				if (dz > maxd) maxd = (int)dz;
			} else {
				for (int sh = 0; sh < 32; sh += 8) {
					int da = (int)((a >> sh) & 0xff) - (int)((b >> sh) & 0xff);
					if (da < 0) da = -da;
					if (da > maxd) maxd = da;
				}
			}
		}
		r->out_diff[o] = diff;
		r->out_maxd[o] = maxd;
		if (diff > 0) {
			any_diff = 1;
			if (diff > r->diff_pixels) r->diff_pixels = diff;
			if (o != SD_OUT_Z && maxd > r->max_delta) r->max_delta = maxd;
			char nm[80];
			if (o == primary)
				snprintf(nm, sizeof(nm), "%s", p->name);
			else
				snprintf(nm, sizeof(nm), "%s_%s", p->name,
				         o == SD_OUT_Z ? "z" : (o == 0 ? "c0" : o == 1 ? "c1" : o == 2 ? "c2" : "c3"));
			dump_artifact(nm, 'a', save_a[o], rt_pitch * RT_H);
			dump_artifact(nm, 'b', save_b[o], rt_pitch * RT_H);
			if (strcmp(r->artifact, "-") == 0)
				snprintf(r->artifact, sizeof(r->artifact), "artifacts/%s_{a,b}.raw", nm);
		}
	}
	if (any_diff)
		r->status = "mismatch";
	/* A side whose ucode never writes the output register gets its own
	 * status, whatever the pixels said: identical pixels would only mean
	 * both registers held the same leftover, and a mismatch would be
	 * read as a wrong value when it is a missing one. */
	if ((judge_mask & 1) && (!cost_a.r0_written || !cost_b.r0_written))
		r->status = !cost_a.r0_written ? "output-unwritten-a" : "output-unwritten-b";
	/* The same rule per declared colour target (registers R2/R3/R4), and
	 * for depth: a side that declares DEPTH in its parameter table but
	 * does not set depthReplace declares an output it never exports -
	 * last night's defect, exactly - and is named rather than judged on
	 * leftovers.  The blind control pairs an exporter with a container
	 * that declares nothing, which is not this case. */
	for (int t = 1; t < 4; t++) {
		if (!(judge_mask & (1 << t)))
			continue;
		int reg = k_color_target_reg[t];
		if ((decl_a.color_mask & (1 << t)) && !(cost_a.written_regs & (1u << reg)))
			r->status = "mrt-declared-not-written-a";
		else if ((decl_b.color_mask & (1 << t)) && !(cost_b.written_regs & (1u << reg)))
			r->status = "mrt-declared-not-written-b";
	}
	if (decl_a.depth_declared && !decl_a.depth_replace)
		r->status = "depth-declared-not-exported-a";
	else if (decl_b.depth_declared && !decl_b.depth_replace)
		r->status = "depth-declared-not-exported-b";
	/* Discard blindness.  A KIL in either side's ucode with every pixel
	 * painted on both sides means the discard never fired under the
	 * rig's inputs: the two images agree, and would agree whether the
	 * kill were right, inverted or missing on the other side.  Measured
	 * on th06_notex (2026-09-02): identical, 4096/4096 painted, while
	 * TEXCOORD0.w never dropped below its 4/255 threshold.  Such a row
	 * is not identical; it is a witness that did not testify, and the
	 * summary counts it on its own line so a CF-2 acceptance run cannot
	 * pass on kills that were never exercised. */
	if (strcmp(r->status, "identical") == 0 &&
	    (cost_a.kil > 0 || cost_b.kil > 0) &&
	    painted_a == RT_W * RT_H && painted_b == RT_W * RT_H)
		r->status = "discard-blind";
	if (painted_a < RT_W * RT_H || painted_b < RT_W * RT_H) {
		size_t len = strlen(r->diagnostic);
		if (strcmp(r->diagnostic, "-") == 0) len = 0;
		snprintf(r->diagnostic + len, sizeof(r->diagnostic) - len,
		         "%spainted a=%d b=%d", len ? " " : "", painted_a, painted_b);
	}
	/* Sensitivity is measured on the lowest judged colour target; a
	 * depth-only pair has none and reports none. */
	int sens_o = -1;
	for (int o = 0; o < 4 && sens_o < 0; o++)
		if (judge_mask & (1 << o))
			sens_o = o;
	if (sens_o >= 0) {
		sd_sensitivity sa, sb;
		measure_sensitivity(save_a[sens_o], rt_pitch, &sa);
		measure_sensitivity(save_b[sens_o], rt_pitch, &sb);
		size_t len = strlen(r->diagnostic);
		if (strcmp(r->diagnostic, "-") == 0) len = 0;
		snprintf(r->diagnostic + len, sizeof(r->diagnostic) - len,
		         "%slevels a=%d/%d/%d/%d b=%d/%d/%d/%d sat a=%d%% b=%d%%",
		         len ? " " : "",
		         sa.levels[0], sa.levels[1], sa.levels[2], sa.levels[3],
		         sb.levels[0], sb.levels[1], sb.levels[2], sb.levels[3],
		         (sa.saturated * 100) / (RT_W * RT_H),
		         (sb.saturated * 100) / (RT_W * RT_H));
	}
	/* Every judged output beyond colour 0, and the declarations both
	 * sides made, so a log says what was compared and why. */
	if (judge_mask != 1 || judge_depth) {
		size_t len = strlen(r->diagnostic);
		if (strcmp(r->diagnostic, "-") == 0) len = 0;
		snprintf(r->diagnostic + len, sizeof(r->diagnostic) - len, "%sbound=%d judged=0x%x out=", len ? " " : "", targets, judge_mask);
		int first = 1;
		for (int o = 0; o < SD_OUT_MAX; o++) {
			if (o < 4 ? !(judge_mask & (1 << o)) : !judge_depth)
				continue;
			len = strlen(r->diagnostic);
			snprintf(r->diagnostic + len, sizeof(r->diagnostic) - len, "%s%s:%d/%d",
			         first ? "" : ",",
			         o == SD_OUT_Z ? "z" : (o == 0 ? "c0" : o == 1 ? "c1" : o == 2 ? "c2" : "c3"),
			         r->out_diff[o], r->out_maxd[o]);
			first = 0;
		}
		len = strlen(r->diagnostic);
		snprintf(r->diagnostic + len, sizeof(r->diagnostic) - len,
		         " outdecl a=0x%x b=0x%x dr a=%d b=%d",
		         decl_a.color_mask, decl_b.color_mask,
		         decl_a.depth_replace, decl_b.depth_replace);
		if (judge_depth) {
			/* How much of each zeta image the draw actually wrote (not
			 * the clear mark), and the first differing/first pixel's raw
			 * words: the difference between "depth never landed" and
			 * "landed and agreed" is invisible from a diff count alone,
			 * and that is the false-identical this instrument must not
			 * produce. */
			int za = 0, zb = 0;
			for (int i = 0; i < RT_W * RT_H; i++) {
				if (save_a[SD_OUT_Z][i] != DEPTH_CLEAR_MARK) za++;
				if (save_b[SD_OUT_Z][i] != DEPTH_CLEAR_MARK) zb++;
			}
			/* Each side's Z24 range over the pixels it painted, and the
			 * per-row step between the first two rows: a "moved" zeta is
			 * then numbers against a prediction (the review's shape B expects
			 * Z24(row) = 7163085 + 65536 * row), not a word. */
			u32 zmin_a = 0xffffffu, zmax_a = 0, zmin_b = 0xffffffu, zmax_b = 0;
			for (int i = 0; i < RT_W * RT_H; i++) {
				u32 a = save_a[SD_OUT_Z][i], b = save_b[SD_OUT_Z][i];
				if (a != DEPTH_CLEAR_MARK) { a >>= 8; if (a < zmin_a) zmin_a = a; if (a > zmax_a) zmax_a = a; }
				if (b != DEPTH_CLEAR_MARK) { b >>= 8; if (b < zmin_b) zmin_b = b; if (b > zmax_b) zmax_b = b; }
			}
			/* A side that painted nothing has no range: print '-' rather
			 * than the sentinel pair 16777215..0, which reads as a number. */
			char zr_a[24], zr_b[24];
			if (za) snprintf(zr_a, sizeof(zr_a), "%u..%u", zmin_a, zmax_a); else snprintf(zr_a, sizeof(zr_a), "-");
			if (zb) snprintf(zr_b, sizeof(zr_b), "%u..%u", zmin_b, zmax_b); else snprintf(zr_b, sizeof(zr_b), "-");
			len = strlen(r->diagnostic);
			snprintf(r->diagnostic + len, sizeof(r->diagnostic) - len,
			         " zpaint a=%d b=%d z0 a=%08x b=%08x zmid a=%08x b=%08x zrange a=%s b=%s zrow1 a=%u b=%u",
			         za, zb, save_a[SD_OUT_Z][0], save_b[SD_OUT_Z][0],
			         save_a[SD_OUT_Z][RT_W * (RT_H / 2) + RT_W / 2],
			         save_b[SD_OUT_Z][RT_W * (RT_H / 2) + RT_W / 2],
			         zr_a, zr_b,
			         save_a[SD_OUT_Z][RT_W] >> 8, save_b[SD_OUT_Z][RT_W] >> 8);
		}
		if (p->judge_mask_extra || p->judge_depth_extra) {
			len = strlen(r->diagnostic);
			snprintf(r->diagnostic + len, sizeof(r->diagnostic) - len,
			         " judge=opt-in:0x%x/z%d",
			         p->judge_mask_extra, p->judge_depth_extra);
		}
	}
	if (warm_a > 1 || warm_b > 1) {
		size_t len = strlen(r->diagnostic);
		if (strcmp(r->diagnostic, "-") == 0) len = 0;
		snprintf(r->diagnostic + len, sizeof(r->diagnostic) - len,
		         "%swarmup a=%d b=%d", len ? " " : "", warm_a, warm_b);
	}
	{
		size_t len = strlen(r->diagnostic);
		if (strcmp(r->diagnostic, "-") == 0) len = 0;
		snprintf(r->diagnostic + len, sizeof(r->diagnostic) - len,
		         "%ssize a=%u b=%u insn a=%u b=%u consts a=%u b=%u params a=%u b=%u outw a=%s b=%s kil a=%u b=%u",
		         len ? " " : "", cost_a.bytes, cost_b.bytes,
		         cost_a.insn, cost_b.insn, cost_a.consts, cost_b.consts,
		         cost_a.params, cost_b.params,
		         cost_a.r0_written ? "yes" : "NO", cost_b.r0_written ? "yes" : "NO",
		         cost_a.kil, cost_b.kil);
	}
	r->elapsed_ms = now_ms() - t0;
}


/* VP row: both VERTEX containers of one shader, judged channel by channel
 * under the same coverage FP (cov + every channel an OUT parameter of
 * EITHER side selects; a one-sided declaration is a finding the
 * diagnostic prints as OUTS-DIFFER with both masks).  One row: status =
 * the worst channel, counts = the worst channel, `ch=key:diff,...`
 * names every judged channel, artifacts per mismatching channel. */
static void judge_vp_pair(CellGcmContextData *ctx, const sd_pair *p,
                          u32 rt_a_off, u32 rt_b_off, u32 rt_depth_off,
                          u32 rt_pitch, u32 *save_a, u32 *save_b,
                          sd_result *r)
{
	long t0 = now_ms();
	r->status = "identical";
	/* Zeroed here, not only on the full path: a control row that exits
	 * early (load failed, unstable) still has its painted/kil fields
	 * printed by its validator, and an uninitialised sd_result would
	 * print stack (review of 5a9630b). */
	r->painted_a = r->painted_b = 0;
	r->kil_a = r->kil_b = 0;
	r->max_delta = 0;
	r->diff_pixels = 0;
	r->total_pixels = RT_W * RT_H;
	r->diff_channels = 0;
	snprintf(r->diff_channel, sizeof(r->diff_channel), "-");
	snprintf(r->diagnostic, sizeof(r->diagnostic), "-");
	snprintf(r->artifact, sizeof(r->artifact), "-");
	load_vp_channels();

	u32 sz_a = 0, sz_b = 0;
	void *cont_a = load_container(p->a_path, &sz_a);
	if (!cont_a) {
		r->status = "load-failed-a";
		snprintf(r->diagnostic, sizeof(r->diagnostic), "cannot read %s", p->a_path);
		r->elapsed_ms = now_ms() - t0;
		return;
	}
	void *cont_b = load_container(p->b_path, &sz_b);
	if (!cont_b) {
		free(cont_a);
		r->status = "load-failed-b";
		snprintf(r->diagnostic, sizeof(r->diagnostic), "cannot read %s", p->b_path);
		r->elapsed_ms = now_ms() - t0;
		return;
	}
	cellGcmCgInitProgram((CGprogram)cont_a);
	cellGcmCgInitProgram((CGprogram)cont_b);
	char unj_a[64] = "", unj_b[64] = "";
	u32 mask_a = channel_mask_of((CGprogram)cont_a, unj_a, sizeof(unj_a));
	u32 mask_b = channel_mask_of((CGprogram)cont_b, unj_b, sizeof(unj_b));
	u32 mask = mask_a | mask_b;

	/* Cost, from the vertex header: instruction and register counts
	 * are what the container declares, not a ucode walk. */
	const CgBinaryProgram *pa = (const CgBinaryProgram *)cont_a;
	const CgBinaryProgram *pb = (const CgBinaryProgram *)cont_b;
	const CgBinaryVertexProgram *va =
		(const CgBinaryVertexProgram *)((const u8 *)pa + pa->program);
	const CgBinaryVertexProgram *vb =
		(const CgBinaryVertexProgram *)((const u8 *)pb + pb->program);
	u32 insn_a = va->instructionCount, insn_b = vb->instructionCount;
	u32 regs_a = va->registerCount, regs_b = vb->registerCount;
	u32 inmask_a = va->attributeInputMask, inmask_b = vb->attributeInputMask;
	u32 params_a = cellGcmCgGetCountParameter((CGprogram)cont_a);
	u32 params_b = cellGcmCgGetCountParameter((CGprogram)cont_b);
	int outw_ok_a = 0, outw_ok_b = 0;
	u32 outw_a = vp_written_channels(cont_a, &outw_ok_a);
	u32 outw_b = vp_written_channels(cont_b, &outw_ok_b);

	u32 watermark = g_local_mem_heap;
	char chlist[160] = "";
	int worst_pixels = 0, worst_delta = 0, worst_ch = -1;
	int painted_any = 0;
	int warm_max_a = 0, warm_max_b = 0;
	sd_sensitivity sens_a = {{0,0,0,0},0}, sens_b = {{0,0,0,0},0};
	int failed = 0;
	static applied_t applied_a, applied_b;   /* 3 KB each; not stack */
	/* The auto control is asymmetric BY DESIGN, as the fragment one is:
	 * side A declares the uniforms and side B is the twin with the same
	 * numbers baked, so the set applies to side A only and the two sides
	 * are expected to enumerate differently. */
	int asymmetric = strcmp(p->role, "control-vp-auto") == 0;
	const char *set_b = asymmetric ? "0" : p->uniform_set;
	for (int ch = 0; ch < N_VP_CHANNELS && !failed; ch++) {
		if (!(mask & (1u << ch)))
			continue;
		int warm_a = 0, warm_b = 0;
		int ua = render_vp_side(ctx, cont_a, ch, p->uniform_set,
		                        rt_a_off, rt_depth_off, rt_pitch, save_a, &warm_a,
		                        &applied_a);
		int ub = ua == 0
			? render_vp_side(ctx, cont_b, ch, set_b,
			                 rt_b_off, rt_depth_off, rt_pitch, save_b, &warm_b,
			                 &applied_b)
			: 0;
		g_local_mem_heap = watermark;
		/* Each side walks its OWN parameter table, so two containers
		 * of one shader can enumerate uniforms differently (one lists
		 * a matrix and its row leaves, the other only the leaves) and
		 * then receive DIFFERENT values from the same synthesis - a
		 * mismatch that would be the rig's, not the compiler's (review
		 * finding, review).  Lists that differ are a finding about the
		 * containers and end the row without a pixel verdict. */
		if (!asymmetric && ua == 0 && ub == 0 &&
		    (applied_a.overflow || applied_b.overflow)) {
			r->status = "uniforms-unlisted";
			snprintf(r->diagnostic, sizeof(r->diagnostic),
			         "a container applies more uniforms than the rig lists (%d names of up to %d chars); the enumeration check cannot run, no verdict",
			         APPLIED_MAX, APPLIED_NAME - 1);
			failed = 1;
			break;
		}
		if (!asymmetric && ua == 0 && ub == 0 && !applied_equal(&applied_a, &applied_b)) {
			char la[160], lb[160];
			applied_join(&applied_a, la, sizeof(la));
			applied_join(&applied_b, lb, sizeof(lb));
			r->status = "uniforms-differ";
			snprintf(r->diagnostic, sizeof(r->diagnostic),
			         "the two containers enumerate uniforms differently: a applied [%s] b applied [%s]",
			         la, lb);
			failed = 1;
			break;
		}
		if (ua != 0 || ub != 0) {
			int rc = ua != 0 ? ua : ub;
			char side = ua != 0 ? 'a' : 'b';
			switch (rc) {
			case -1:
				r->status = side == 'a' ? "uniform-missing-a" : "uniform-missing-b";
				snprintf(r->diagnostic, sizeof(r->diagnostic),
				         "set '%s' names a parameter the vertex container lacks", p->uniform_set);
				break;
			case -9:
				r->status = side == 'a' ? "offset-failed-a" : "offset-failed-b";
				snprintf(r->diagnostic, sizeof(r->diagnostic),
				         "cellGcmAddressToOffset failed for fp_ucode");
				break;
			case -2:
				r->status = side == 'a' ? "sampler-unsupported-a" : "sampler-unsupported-b";
				snprintf(r->diagnostic, sizeof(r->diagnostic),
				         "vertex container declares a sampler (vertex textures are out of scope)");
				break;
			case -5:
				r->status = side == 'a' ? "uniform-unsupported-a" : "uniform-unsupported-b";
				snprintf(r->diagnostic, sizeof(r->diagnostic),
				         "vertex container declares a uniform kind the auto-binder does not synthesise");
				break;
			case -6:
				r->status = side == 'a' ? "unstable-a" : "unstable-b";
				snprintf(r->diagnostic, sizeof(r->diagnostic),
				         "channel %s: 10 draws, no two consecutive readbacks agreed", k_vp_channels[ch].key);
				break;
			case -7:
				r->status = "vp-channel-missing";
				snprintf(r->diagnostic, sizeof(r->diagnostic),
				         "the stager did not provide controls/vpcov_%s.fpo", k_vp_channels[ch].key);
				break;
			default:
				r->status = "internal-error";
				snprintf(r->diagnostic, sizeof(r->diagnostic),
				         "render_vp_side returned unmapped code %d on side %c", rc, side);
				break;
			}
			failed = 1;
			break;
		}
		if (warm_a > warm_max_a) warm_max_a = warm_a;
		if (warm_b > warm_max_b) warm_max_b = warm_b;
		int painted_a = painted_pixels(save_a, rt_pitch);
		int painted_b = painted_pixels(save_b, rt_pitch);
		painted_any |= (painted_a > 0 || painted_b > 0);
		int diff = 0, delta = 0;
		for (int i = 0; i < RT_W * RT_H; i++) {
			u32 a = save_a[i], b = save_b[i];
			if (a == b)
				continue;
			diff++;
			for (int sh = 0; sh < 32; sh += 8) {
				int da = (int)((a >> sh) & 0xff) - (int)((b >> sh) & 0xff);
				if (da < 0) da = -da;
				if (da > delta) delta = da;
			}
		}
		{
			size_t len = strlen(chlist);
			snprintf(chlist + len, sizeof(chlist) - len, "%s%s:%d",
			         len ? "," : "", k_vp_channels[ch].key, diff);
		}
		if (diff > 0) {
			r->diff_channels++;
			snprintf(r->diff_channel, sizeof(r->diff_channel), "%s",
			         r->diff_channels == 1 ? k_vp_channels[ch].key : "-");
			char nm[96];
			snprintf(nm, sizeof(nm), "%s.%s", p->name, k_vp_channels[ch].key);
			dump_artifact(nm, 'a', save_a, rt_pitch * RT_H);
			dump_artifact(nm, 'b', save_b, rt_pitch * RT_H);
		}
		/* The worst channel carries the row's numbers and sensitivity;
		 * the first channel does while nothing has differed, so a green
		 * row still reports the levels it agreed on. */
		if (worst_ch < 0 || diff > worst_pixels) {
			worst_ch = ch;
			worst_pixels = diff;
			worst_delta = delta;
			measure_sensitivity(save_a, rt_pitch, &sens_a);
			measure_sensitivity(save_b, rt_pitch, &sens_b);
		}
	}
	unbind_extra_attributes(ctx);
	cellGcmSetVertexProgram(ctx, vpo, vp_ucode);
	cellGcmCgUploadInternalConsts(ctx, vpo);
	free(cont_a);
	free(cont_b);
	if (failed) {
		r->elapsed_ms = now_ms() - t0;
		return;
	}
	if (!painted_any) {
		r->status = "vacuous";
		snprintf(r->diagnostic, sizeof(r->diagnostic),
		         "no pixel painted on either side in any channel (ch=%s)", chlist);
		r->elapsed_ms = now_ms() - t0;
		return;
	}
	r->diff_pixels = worst_pixels;
	r->max_delta = worst_delta;
	if (r->diff_channels > 0) {
		r->status = "mismatch";
		snprintf(r->artifact, sizeof(r->artifact), "artifacts/%s.<ch>_{a,b}.raw", p->name);
	}
	snprintf(r->diagnostic, sizeof(r->diagnostic),
	         "ch=%s worst=%s levels a=%d/%d/%d/%d b=%d/%d/%d/%d sat a=%d%% b=%d%%"
	         "%s%s%s%s%s",
	         chlist, worst_ch >= 0 ? k_vp_channels[worst_ch].key : "-",
	         sens_a.levels[0], sens_a.levels[1], sens_a.levels[2], sens_a.levels[3],
	         sens_b.levels[0], sens_b.levels[1], sens_b.levels[2], sens_b.levels[3],
	         (sens_a.saturated * 100) / (RT_W * RT_H),
	         (sens_b.saturated * 100) / (RT_W * RT_H),
	         mask_a != mask_b ? " OUTS-DIFFER" : "",
	         unj_a[0] ? " unjudged a=" : "", unj_a,
	         unj_b[0] ? " unjudged b=" : "", unj_b);
	{
		size_t len = strlen(r->diagnostic);
		snprintf(r->diagnostic + len, sizeof(r->diagnostic) - len,
		         " outs a=0x%x b=0x%x inmask a=0x%x b=0x%x outw a=0x%x b=0x%x",
		         mask_a, mask_b, inmask_a, inmask_b, outw_a, outw_b);
	}
	/* A declared channel the ucode never writes is the vertex twin of
	 * output-unwritten: whatever the pixels said, that channel's values
	 * are leftovers.  Only channels the row judges (the declared mask)
	 * count; a decoder that could not trust its read says so instead of
	 * guessing.  Applied after the pixel verdict so a mismatch on
	 * another channel is not hidden, and before any control check. */
	if (!outw_ok_a || !outw_ok_b) {
		r->status = "vp-outw-undecoded";
	} else if ((mask_a & ~outw_a) != 0 || (mask_b & ~outw_b) != 0) {
		r->status = (mask_a & ~outw_a) ? "vp-output-unwritten-a" : "vp-output-unwritten-b";
	}
	if (warm_max_a > 1 || warm_max_b > 1) {
		size_t len = strlen(r->diagnostic);
		snprintf(r->diagnostic + len, sizeof(r->diagnostic) - len,
		         " warmup a=%d b=%d", warm_max_a, warm_max_b);
	}
	{
		size_t len = strlen(r->diagnostic);
		snprintf(r->diagnostic + len, sizeof(r->diagnostic) - len,
		         " size a=%u b=%u insn a=%u b=%u regs a=%u b=%u params a=%u b=%u",
		         sz_a, sz_b, insn_a, insn_b, regs_a, regs_b, params_a, params_b);
	}
	r->elapsed_ms = now_ms() - t0;
}

static int is_vp_role(const char *role)
{
	return strncmp(role, "vp-", 3) == 0 || strncmp(role, "control-vp-", 11) == 0;
}

static void print_row(const sd_pair *p, const sd_result *r)
{
	printf("SDIFF|tier=%s|role=%s|shader=%s|compiler=ab|uniform_set=%s|target=%s|status=%s|max_delta=%d|diff_pixels=%d|total_pixels=%d|diagnostic=%s|elapsed_ms=%ld|artifact=%s\n",
	       p->tier, p->role, p->name, p->uniform_set, g_target,
	       r->status, r->max_delta, r->diff_pixels, r->total_pixels,
	       r->diagnostic, r->elapsed_ms, r->artifact);
}

/* ==== float render-target mode (`@rt f32`) ====
 * Design: docs/local/design-rig-float-target-2026-10-19.md (reviewed,
 * review 2026-10-19 15:34).  The default A8R8G8B8 path above hides any
 * difference below one 8-bit step; this mode renders colour 0 into a
 * CELL_GCM_SURFACE_F_W32Z32Y32X32 target (16 bytes per pixel) and reads
 * it back raw through an NV0039 linear copy, so the two sides are compared
 * bit for bit.  It is a separate runner: a manifest without the directive
 * never reaches it.
 *
 * Initialisation.  RPCS3's Vulkan backend makes an ordinary colour clear a
 * no-op on 32-bit float targets, so nothing here clears colour.  Before
 * every draw of a row the target is painted by an INIT DRAW of the k
 * container (row 0's, `float4 main(uniform float4 k) : COLOR`) with k set to
 * a per-frame sentinel, and that frame is read back and must equal the
 * sentinel EXACTLY on every pixel.  This one check proves, in order, that
 * the draw completed (back-end label), that the surface reached memory,
 * that the NV0039 copy completed (a second label) and that the CPU sees it
 * (sync, then the read): a stale copy fails because the sentinel changes
 * every frame, and a missing copy fails on the alternating fill.  Every
 * wait is bounded (F32_WAIT_MS); a timeout invalidates the run.
 *
 * Verdict (matches f32_compare.py, the authoritative host comparator):
 * mismatch = any raw word differs, except a lane that is NaN on both
 * sides; paired-nan = no other difference but such a lane exists (not a
 * pass); identical.  Both raw images of EVERY row are dumped as
 * artifacts/<name>_{a,b}.f32 for the host comparator.
 *
 * Rows: colour-0 fragment pairs only.  A container declaring COLOR1..3 or
 * replacing depth, or a row naming its own vertex program, is refused as
 * f32-outputs-unsupported rather than judged on part of its output.
 * Required controls, every one judged and passed before the first
 * non-control row, else SHADER_DIFF_INVALID:
 *   control-f32-k  named f32-words, f32-ulp, f32-sub8 and f32-nan: the k
 *                  container on both sides with k = ka / kb; each side
 *                  must read back its own words exactly (lane order, byte
 *                  order, no clamping, NaN preserved as NaN), and the pair
 *                  must judge identical when ka == kb, mismatch on all 4096
 *                  pixels otherwise, paired-nan when the words hold a NaN;
 *   control-f32-xy the stager's varying control (lane x = u, lane y = v,
 *                  lane w = 2.5): x strictly rising along a row and equal
 *                  down a column, y the transpose, w exact - pitch and
 *                  addressing on every pixel;
 *   control-f32-frames  the k container drawn on three successive frames
 *                  with three different word sets, each read back exactly;
 *   control-texture / control-auto, when present: must judge identical. */

#define F32_PITCH   (RT_W * 16u)
#define F32_BYTES   (F32_PITCH * RT_H)
#define F32_WORDS   (F32_BYTES / 4u)
#define F32_WAIT_MS 3000

static u32 g_f32_frame;
/* the fault a matrix negative's side A asks for (set and cleared by run_f32 around
 * that one f32_side call; f32_side arms g_mfault only around the row's own draw) */
static struct { int kind, r, c; } g_mfault_pending;
static u32 g_f32_prev[F32_WORDS];
static u32 g_f32_save_a[F32_WORDS], g_f32_save_b[F32_WORDS];

static int wait_rsx_idle_bounded(CellGcmContextData *ctx, int ms)
{
	vu32 *slot = (vu32 *)cellGcmGetLabelAddress(GCM_LABEL_INDEX);
	uint32_t target = *slot + 1u;
	cellGcmSetWriteBackEndLabel(ctx, GCM_LABEL_INDEX, target);
	cellGcmFlush(ctx);
	for (int waited = 0; *slot != target; waited++) {
		if (waited >= ms * 10)
			return 0;
		usleep(100);
	}
	__asm__ volatile("sync" ::: "memory");
	return 1;
}

static void set_rt_surface_f32(CellGcmContextData *ctx, u32 color_off, u32 depth_off)
{
	CellGcmSurface sf;
	memset(&sf, 0, sizeof(sf));
	sf.colorFormat = GCM_SURFACE_F_W32Z32Y32X32;
	sf.colorTarget = GCM_SURFACE_TARGET_0;
	for (int i = 0; i < 4; i++) {
		sf.colorLocation[i] = GCM_LOCATION_RSX;
		sf.colorOffset[i]   = i ? 0 : color_off;
		sf.colorPitch[i]    = i ? 64 : F32_PITCH;
	}
	/* Depth is never judged in this mode, but a surface is bound; it keeps
	 * its own Z24S8 pitch (4 bytes per pixel), not the colour pitch. */
	sf.depthFormat   = GCM_SURFACE_ZETA_Z24S8;
	sf.depthLocation = GCM_LOCATION_RSX;
	sf.depthOffset   = depth_off;
	sf.depthPitch    = RT_W * 4u;
	sf.type          = GCM_SURFACE_TYPE_LINEAR;
	sf.antiAlias     = GCM_SURFACE_CENTER_1;
	sf.width         = RT_W;
	sf.height        = RT_H;
	cellGcmSetSurface(ctx, &sf);
}

/* Bind one fragment program (samplers, ucode copy, uniforms) and draw it
 * once into the bound float target.  kwords non-NULL sets uniform `k` to
 * those raw words instead of the row's set.  Returns 0 or render_side's
 * codes -1..-5. */
static int f32_draw(CellGcmContextData *ctx, void *container, const char *uniform_set,
                    const u32 *kwords, int textures_ok, int have_tex_control)
{
	CGprogram fpo = (CGprogram)container;
	cellGcmCgInitProgram(fpo);
	int nsamplers = bind_container_samplers(ctx, fpo);
	if (nsamplers < 0) return -2;
	if (nsamplers > 0 && !have_tex_control) return -4;
	if (nsamplers > 0 && !textures_ok) return -3;
	void *blob; u32 fpsize = 0;
	cellGcmCgGetUCode(fpo, &blob, &fpsize);
	void *fp_ucode = local_align(64, fpsize);
	memcpy(fp_ucode, blob, fpsize);
	u32 fp_offset = 0;
	if (check_addr_to_offset(cellGcmAddressToOffset(fp_ucode, &fp_offset), "fp_ucode") < 0) return -9;
	if (kwords) {
		CGparameter k = cellGcmCgGetNamedParameter(fpo, "k");
		if (!k)
			return -1;
		float v[4];
		memcpy(v, kwords, sizeof(v));
		cellGcmSetFragmentProgramParameter(ctx, fpo, k, v, fp_offset);
	} else if (strcmp(uniform_set, "auto") == 0) {
		if (apply_auto_uniforms(ctx, fpo, fp_offset) < 0)
			return -5;
	} else if (!uniformSetIsNone(uniform_set)) {
		for (int i = 0; i < g_nuniforms; i++) {
			if (strcmp(g_uniforms[i].set, uniform_set) != 0)
				continue;
			CGparameter prm = cellGcmCgGetNamedParameter(fpo, g_uniforms[i].name);
			if (!prm)
				return -1;
			cellGcmSetFragmentProgramParameter(ctx, fpo, prm, g_uniforms[i].values, fp_offset);
		}
	}
	set_draw_env_n(ctx, RT_W, RT_H, 1, 0);
	cellGcmSetVertexProgram(ctx, vpo, vp_ucode);
	cellGcmCgUploadInternalConsts(ctx, vpo);
	cellGcmSetVertexDataArray(ctx, position_index, 0, sizeof(vertex_t), 2,
	                          CELL_GCM_VERTEX_F, CELL_GCM_LOCATION_LOCAL,
	                          vertex_buffer_offset + offsetof(vertex_t, pos));
	cellGcmSetVertexDataArray(ctx, texcoord_index, 0, sizeof(vertex_t), 2,
	                          CELL_GCM_VERTEX_F, CELL_GCM_LOCATION_LOCAL,
	                          vertex_buffer_offset + offsetof(vertex_t, uv));
	cellGcmSetFragmentProgram(ctx, fpo, fp_offset);
	rsxDrawVertexArray(ctx, GCM_TYPE_TRIANGLE_STRIP, 0, 4);
	return 0;
}

/* `@readback cpu`: read the float target through its CPU mapping of RSX
 * local memory instead of the NV0039 copy.  Measured 2026-10-19 (boot 4,
 * RPCS3 with Write Color Buffers on): the NV0039 copy returned frame 1's
 * sentinel for every later frame - a successful copy of STALE pixels - so
 * that path is unqualified on this emulator; the CPU read is the separately
 * qualified alternative (the same init/freshness controls judge it). */
static u32  g_f32_rt_off[2];
static u32 *g_f32_rt_ptr[2];

/* Read the float target back into dst.  The fill alternates with the
 * frame so a copy that never lands cannot pass as a frame.  0 on timeout. */
static int f32_readback(CellGcmContextData *ctx, u32 rt_off, u32 *dst)
{
	if (g_f32_cpu_readback) {
		const vu32 *src = NULL;
		for (int i = 0; i < 2; i++)
			if (g_f32_rt_off[i] == rt_off)
				src = (const vu32 *)g_f32_rt_ptr[i];
		if (!src)
			return 0;
		__asm__ volatile("sync" ::: "memory");
		for (u32 i = 0; i < F32_WORDS; i++)
			dst[i] = src[i];
		__asm__ volatile("sync" ::: "memory");
		return 1;
	}
	u32 fill = (g_f32_frame & 1u) ? CLEAR_SENTINEL_ODD : CLEAR_SENTINEL_EVEN;
	for (u32 i = 0; i < F32_WORDS; i++)
		g_readback[i] = fill;
	__asm__ volatile("sync" ::: "memory");
	cellGcmSetTransferData(ctx, CELL_GCM_TRANSFER_LOCAL_TO_MAIN,
	                       g_readback_off, F32_PITCH, rt_off, F32_PITCH, F32_PITCH, RT_H);
	if (!wait_rsx_idle_bounded(ctx, F32_WAIT_MS))
		return 0;
	memcpy(dst, g_readback, F32_BYTES);
	return 1;
}

static void f32_sentinel(u32 frame, u32 w[4])
{
	/* exact binary32 values, distinct per lane and per frame (< 2^14 frames) */
	float s[4] = { -10000.0f - (float)frame, -20000.0f - (float)frame,
	               -30000.0f - (float)frame, -40000.0f - (float)frame };
	memcpy(w, s, sizeof(s));
}

static int f32_is_nan(u32 w)
{
	return (w & 0x7F800000u) == 0x7F800000u && (w & 0x007FFFFFu) != 0u;
}

/* Every pixel equals `w`; a lane whose expected word is a NaN only has to
 * read back as SOME NaN (its payload is reported by the host comparator). */
static int f32_all_equal(const u32 *img, const u32 w[4])
{
	for (u32 i = 0; i < RT_W * RT_H; i++)
		for (int l = 0; l < 4; l++) {
			u32 v = img[i * 4 + l];
			if (f32_is_nan(w[l]) ? !f32_is_nan(v) : v != w[l])
				return 0;
		}
	return 1;
}

static int f32_painted(const u32 *img, const u32 s[4])
{
	int n = 0;
	for (u32 i = 0; i < RT_W * RT_H; i++)
		if (img[i * 4] != s[0] || img[i * 4 + 1] != s[1] ||
		    img[i * 4 + 2] != s[2] || img[i * 4 + 3] != s[3])
			n++;
	return n;
}

/* What the last failed init read back, for the row's diagnostic: pixel 0's
 * four words against the sentinel, and how many pixels hold the copy fill
 * (the copy never landed), the sentinel, or anything else. */
static char g_f32_init_diag[200];

static int dump_f32(const char *name, char side, const u32 *img);

/* Paint the target with this frame's sentinel and prove it came back.
 * Retried against the emulator's asynchronous shader compile (its first
 * draw of a new program can paint nothing).  0, -7 (never exact), -8. */
static int f32_init(CellGcmContextData *ctx, void *kcont, u32 rt_off, u32 depth_off,
                    u32 s[4], u32 *scratch)
{
	g_f32_frame++;
	f32_sentinel(g_f32_frame, s);
	for (int i = 0; i < 10; i++) {
		set_rt_surface_f32(ctx, rt_off, depth_off);
		int rc = f32_draw(ctx, kcont, "0", s, 1, 1);
		if (rc)
			return rc;
		if (!wait_rsx_idle_bounded(ctx, F32_WAIT_MS) || !f32_readback(ctx, rt_off, scratch))
			return -8;
		if (f32_all_equal(scratch, s))
			return 0;
		usleep(200000);
	}
	int fill = 0, sent = 0, other = 0;
	for (u32 i = 0; i < RT_W * RT_H; i++) {
		const u32 *p = scratch + i * 4;
		if (p[0] == p[1] && p[1] == p[2] && p[2] == p[3] &&
		    (p[0] == CLEAR_SENTINEL_EVEN || p[0] == CLEAR_SENTINEL_ODD))
			fill++;
		else if (p[0] == s[0] && p[1] == s[1] && p[2] == s[2] && p[3] == s[3])
			sent++;
		else
			other++;
	}
	snprintf(g_f32_init_diag, sizeof(g_f32_init_diag),
	         "init frame %u px0 %08x,%08x,%08x,%08x want %08x,%08x,%08x,%08x fill=%d sentinel=%d other=%d",
	         (unsigned)g_f32_frame, (unsigned)scratch[0], (unsigned)scratch[1], (unsigned)scratch[2],
	         (unsigned)scratch[3], (unsigned)s[0], (unsigned)s[1], (unsigned)s[2], (unsigned)s[3],
	         fill, sent, other);
	char nm[32];
	snprintf(nm, sizeof(nm), "init-fail-%u", (unsigned)g_f32_frame);
	(void)dump_f32(nm, 'x', scratch);
	return -7;
}

/* One side of a row: init, draw, read back, until two consecutive painted
 * frames agree (the default path's warm-up policy).  Returns 0, -1..-5,
 * -6 (painted, never stable), -7 (init never read back exactly: the
 * readback is not qualified), -8 (an RSX wait timed out). */
static int f32_side(CellGcmContextData *ctx, void *kcont, void *cont, const char *uset,
                    const u32 *kwords, int textures_ok, int have_tex,
                    u32 rt_off, u32 depth_off, u32 *save, int *tries, int *painted)
{
	u32 watermark = g_local_mem_heap;
	int have_prev = 0, ever = 0, rc = 0;
	*painted = 0;
	for (int t = 1; t <= 10; t++) {
		*tries = t;
		g_local_mem_heap = watermark;
		u32 s[4];
		if ((rc = f32_init(ctx, kcont, rt_off, depth_off, s, save)) != 0)
			break;
		/* a matrix negative's fault is armed for this draw only (never the init
		 * draw above), and disarmed before anything else can run */
		g_mfault.kind = g_mfault_pending.kind;
		g_mfault.r = g_mfault_pending.r;
		g_mfault.c = g_mfault_pending.c;
		rc = f32_draw(ctx, cont, uset, kwords, textures_ok, have_tex);
		g_mfault.kind = 0;
		if (rc != 0)
			break;
		if (!wait_rsx_idle_bounded(ctx, F32_WAIT_MS) || !f32_readback(ctx, rt_off, save)) {
			rc = -8;
			break;
		}
		*painted = f32_painted(save, s);
		ever |= *painted > 0;
		/* A partly painted image keeps THIS frame's sentinel in its
		 * unpainted pixels, so it never repeats across frames and the side
		 * reports unstable: such rows stay OPEN.  Rewriting those pixels to
		 * a fixed word set was tried and rejected in review
		 * 2026-10-19 20:12): no ordinary float word can stand in for the
		 * coverage mask, and it destroyed the raw capture.  Judging partial
		 * coverage needs a separate mask, which is not built yet. */
		if (*painted > 0 && have_prev && memcmp(g_f32_prev, save, F32_BYTES) == 0)
			break;
		memcpy(g_f32_prev, save, F32_BYTES);
		have_prev = *painted > 0;
		if (t == 10)
			rc = ever ? -6 : 0;
		else if (!have_prev)
			usleep(200000);
	}
	g_local_mem_heap = watermark;
	return rc;
}

/* 1 when the whole image reached the file; a row whose images were not
 * written cannot be closed from its verdict (the host judges the files). */
static int dump_f32(const char *name, char side, const u32 *img)
{
	char path[sizeof(SD_ROOT) + 96];
	snprintf(path, sizeof(path), SD_ROOT "artifacts/%s_%c.f32", name, side);
	return f32_write_file(path, img, F32_BYTES);
}

static const char *f32_side_status(int rc, char side)
{
	switch (rc) {
	case -1: return side == 'a' ? "uniform-missing-a" : "uniform-missing-b";
	case -9: return side == 'a' ? "offset-failed-a" : "offset-failed-b";
	case -2: return side == 'a' ? "sampler-unsupported-a" : "sampler-unsupported-b";
	case -3: return "textures-invalid";
	case -4: return "samplers-unvalidated";
	case -5: return side == 'a' ? "uniform-unsupported-a" : "uniform-unsupported-b";
	case -6: return side == 'a' ? "unstable-a" : "unstable-b";
	case -7: return "readback-unqualified";
	case -8: return "rsx-timeout";
	default: return "internal-error";
	}
}

/* Raw comparison by the reviewed rules; fills diff (pixels with a raw
 * difference outside paired NaNs) and pnan (lanes NaN on both sides). */
static const char *f32_verdict(const u32 *a, const u32 *b, int *diff, int *pnan, char *first, size_t fsz)
{
	*diff = *pnan = 0;
	first[0] = 0;
	for (u32 i = 0; i < RT_W * RT_H; i++) {
		int d = 0;
		for (int l = 0; l < 4; l++) {
			u32 x = a[i * 4 + l], y = b[i * 4 + l];
			if (f32_is_nan(x) && f32_is_nan(y)) { (*pnan)++; continue; }
			if (x != y) {
				if (!first[0])
					snprintf(first, fsz, "first=%u,%u.%c:%08x/%08x",
					         (unsigned)(i % RT_W), (unsigned)(i / RT_W), "xyzw"[l],
					         (unsigned)x, (unsigned)y);
				d = 1;
			}
		}
		*diff += d;
	}
	return *diff ? "mismatch" : (*pnan ? "paired-nan" : "identical");
}

/* The control-texture binding predicate (review 2026-10-19 17:43): every
 * lane of both images must be a finite value inside [0, 1] BEFORE any
 * quantisation - a NaN, an infinity or an out-of-domain value is reported
 * as -1, never clamped into range - and then both images rounded to 8 bits
 * (round half up of v * 255) must agree: 1 agree, 0 differ. */
static int f32_q8_compare(const u32 *a, const u32 *b)
{
	int agree = 1;
	for (u32 w = 0; w < F32_WORDS; w++) {
		float fa, fb;
		memcpy(&fa, &a[w], 4);
		memcpy(&fb, &b[w], 4);
		if ((a[w] & 0x7F800000u) == 0x7F800000u || (b[w] & 0x7F800000u) == 0x7F800000u)
			return -1;
		if (!(fa >= 0.0f && fa <= 1.0f) || !(fb >= 0.0f && fb <= 1.0f))
			return -1;
		if ((int)(fa * 255.0f + 0.5f) != (int)(fb * 255.0f + 0.5f))
			agree = 0;
	}
	return agree;
}

/* control-f32-xy: lane x rises strictly along every row and is equal down
 * every column, lane y the transpose, lane w is exactly 2.5. */
static int f32_xy_ok(const u32 *img)
{
	float v[4];
	for (u32 y = 0; y < RT_H; y++)
		for (u32 x = 0; x < RT_W; x++) {
			const u32 *p = img + (y * RT_W + x) * 4;
			if (p[3] != 0x40200000u)
				return 0;
			memcpy(v, p, sizeof(v));
			float left[4], up[4];
			if (x) {
				memcpy(left, p - 4, sizeof(left));
				if (!(v[0] > left[0]) || v[1] != left[1]) return 0;
			}
			if (y) {
				memcpy(up, p - RT_W * 4, sizeof(up));
				if (!(v[1] > up[1]) || v[0] != up[0]) return 0;
			}
		}
	return 1;
}

/* ---- matrix binder controls (design r3; recipes in f32_gate.h) ---- */

/* Every uniform matrix the program declares is a plain float4x4 or float3x3:
 * not a half or other dimension, not an array element, not a struct member. */
static int f32_matrix_admitted(CGprogram fp)
{
	for (CGparameter q = cellGcmCgGetFirstLeafParameter(fp); q; q = cellGcmCgGetNextLeafParameter(fp, q)) {
		if (cellGcmCgGetParameterVariability(fp, q) != CG_UNIFORM)
			continue;
		u32 t = cellGcmCgGetParameterType(fp, q);
		if (!matrix_rows(t))
			continue;
		const char *nm = cellGcmCgGetParameterName(fp, q);
		if (!nm || strchr(nm, '[') || strchr(nm, '.'))
			return 0;
		if (t != CG_FLOAT4x4 && t != CG_FLOAT3x3)
			return 0;
	}
	return 1;
}

/* The probe container declares u_matrix as a matrix PARENT of the recipe's type
 * with one uniform row leaf per row of the right vector type: the parameter
 * table apply_fp_matrix walks, so the probe exercises that path. */
static int f32_matrix_reflection_ok(CGprogram fp, const f32_matrix_recipe *m)
{
	static const u32 want[4] = { CG_FLOAT4x4, CG_FLOAT3x3, CG_FLOAT3x4, CG_FLOAT4x3 };
	CGparameter parent = cellGcmCgGetNamedParameter(fp, "u_matrix");
	if (!parent || cellGcmCgGetParameterType(fp, parent) != want[m->shape] ||
	    cellGcmCgGetParameterVariability(fp, parent) != CG_UNIFORM)
		return 0;
	int rows = f32_matrix_shape_rows[m->shape], cols = f32_matrix_shape_cols[m->shape];
	for (int r = 0; r < rows; r++) {
		char nm[32];
		snprintf(nm, sizeof(nm), "u_matrix[%d]", r);
		CGparameter leaf = cellGcmCgGetNamedParameter(fp, nm);
		if (!leaf || cellGcmCgGetParameterVariability(fp, leaf) != CG_UNIFORM ||
		    cellGcmCgGetParameterType(fp, leaf) != (u32)(CG_FLOAT + cols - 1))
			return 0;
	}
	return 1;
}

/* What a skipped row leaves behind: the words of u_matrix[row]'s embedded
 * constant slot(s) in the container's own ucode (halfword-swapped there), which
 * every draw copies fresh, and the literal 2.5 pad in a 3-wide probe's fourth
 * lane.  0 if the row has no embedded slot or its slots disagree. */
static int f32_matrix_skip_words(const void *container, u32 size, const f32_matrix_recipe *m, u32 out[4])
{
	const u8 *b = (const u8 *)container;
	if (size < 32)
		return 0;
	u32 count = be32_at(b, 12), parr = be32_at(b, 16), ucode = be32_at(b, 28);
	char want[32];
	snprintf(want, sizeof(want), "u_matrix[%d]", m->row);
	for (u32 i = 0; i < count; i++) {
		u32 rec = parr + 48u * i;
		if (rec + 48u > size)
			return 0;
		u32 nmo = be32_at(b, rec + 16), emb = be32_at(b, rec + 24);
		if (nmo >= size || strncmp((const char *)b + nmo, want, sizeof(want)) != 0)
			continue;
		if (!emb || emb + 4u > size)
			return 0;
		u32 n = be32_at(b, emb);
		if (!n || emb + 4u + 4u * n > size)
			return 0;
		int cols = f32_matrix_shape_cols[m->shape];
		for (u32 j = 0; j < n; j++) {
			u32 off = ucode + be32_at(b, emb + 4u + 4u * j);
			if (off + 16u > size)
				return 0;
			u32 w[4];
			for (int l = 0; l < 4; l++) {
				u32 raw = be32_at(b, off + 4u * (u32)l);
				w[l] = l < cols ? ((raw << 16) | (raw >> 16)) : 0x40200000u;
			}
			if (j && memcmp(w, out, sizeof(w)) != 0)
				return 0;
			memcpy(out, w, sizeof(w));
		}
		return 1;
	}
	return 0;
}

/* The number of embedded constant slots of the parameter `name` in a container
 * (0: it has none, so the program never reads it), or -1 if it is not declared. */
static int f32_leaf_emb_count(const void *container, u32 size, const char *name)
{
	const u8 *b = (const u8 *)container;
	if (size < 32)
		return -1;
	u32 count = be32_at(b, 12), parr = be32_at(b, 16);
	size_t n = strlen(name) + 1;
	for (u32 i = 0; i < count; i++) {
		u32 rec = parr + 48u * i;
		if (rec + 48u > size)
			return -1;
		u32 nmo = be32_at(b, rec + 16), emb = be32_at(b, rec + 24);
		if (nmo >= size || n > size - nmo || memcmp(b + nmo, name, n) != 0)
			continue;
		if (!emb)
			return 0;
		if (emb + 4u > size)
			return -1;
		return (int)be32_at(b, emb);
	}
	return -1;
}

/* What a matrix twin's two containers declare (judged by f32_matrix_twin_refusal). */
static const f32_twin_facts *f32_twin_facts_of(void *A, u32 sa, void *B, u32 sb, f32_twin_facts *f)
{
	memset(f, 0, sizeof(*f));
	f->a_shape = -1;
	f->same_bytes = sa == sb && memcmp(A, B, sa) == 0;
	for (int s = 0; s < 4; s++) {
		f32_matrix_recipe shape;
		memset(&shape, 0, sizeof(shape));
		shape.shape = s;
		if (f32_matrix_reflection_ok((CGprogram)A, &shape))
			f->a_shape = s;
	}
	f->a_rows_referenced = f->a_shape >= 0;
	for (int r = 0; f->a_shape >= 0 && r < f32_matrix_shape_rows[f->a_shape]; r++) {
		char nm[32];
		snprintf(nm, sizeof(nm), "u_matrix[%d]", r);
		if (f32_leaf_emb_count(A, sa, nm) <= 0)
			f->a_rows_referenced = 0;
	}
	for (CGparameter q = cellGcmCgGetFirstLeafParameter((CGprogram)A); q;
	     q = cellGcmCgGetNextLeafParameter((CGprogram)A, q)) {
		const char *nm = cellGcmCgGetParameterName((CGprogram)A, q);
		if (cellGcmCgGetParameterVariability((CGprogram)A, q) == CG_UNIFORM &&
		    (!nm || (strcmp(nm, "u_matrix") != 0 && strncmp(nm, "u_matrix[", 9) != 0)))
			f->a_other_uniforms = 1;
	}
	for (CGparameter q = cellGcmCgGetFirstLeafParameter((CGprogram)B); q;
	     q = cellGcmCgGetNextLeafParameter((CGprogram)B, q))
		if (cellGcmCgGetParameterVariability((CGprogram)B, q) == CG_UNIFORM)
			f->b_uniforms = 1;
	return f;
}

static int run_f32(CellGcmContextData *ctx)
{
	printf("shader-differential: float render-target mode (F_W32Z32Y32X32, NV0039 readback, %d rows)\n",
	       g_npairs);
	u32 a_off, b_off, z_off;
	void *ca = local_align(128, F32_BYTES), *cb = local_align(128, F32_BYTES);
	void *dz = local_align(128, RT_W * 4u * RT_H);
	if (cellGcmAddressToOffset(ca, &a_off) || cellGcmAddressToOffset(cb, &b_off) ||
	    cellGcmAddressToOffset(dz, &z_off)) {
		printf("shader-differential: f32 RT alloc failed\nSHADER_DIFF_INVALID\n");
		return 2;
	}
	g_f32_rt_off[0] = a_off; g_f32_rt_ptr[0] = (u32 *)ca;
	g_f32_rt_off[1] = b_off; g_f32_rt_ptr[1] = (u32 *)cb;
	printf("shader-differential: f32 readback path = %s\n", g_f32_cpu_readback ? "cpu" : "nv0039");
	if (g_npairs < 1 || strcmp(g_pairs[0].role, "control-f32-k") != 0) {
		printf("shader-differential: f32 mode needs a control-f32-k row first (its container is the init program)\nSHADER_DIFF_INVALID\n");
		return 2;
	}
	u32 ksz = 0;
	void *kcont = load_container(g_pairs[0].a_path, &ksz);
	if (!kcont) {
		printf("shader-differential: cannot load the k container %s\nSHADER_DIFF_INVALID\n", g_pairs[0].a_path);
		return 2;
	}
	/* Every control is required; any failure latches the run INVALID
	 * (f32_gate.h).  The uniform and auto gates also start CLOSED: only a
	 * passing control-uniform / control-auto row opens them. */
	f32_gate gate;
	f32_gate_init(&gate);
	/* a manifest with any matrix control asks for the whole matrix set */
	for (int i = 0; i < g_npairs; i++)
		if (f32_is_matrix_role(g_pairs[i].role))
			f32_gate_request_matrix(&gate);
	int textures_ok = 1, have_tex = 0, autos_ok = 0, uniforms_ok = 0;
	int n_ident = 0, n_mismatch = 0, n_pnan = 0, n_refused = 0, n_vacuous = 0, n_other = 0, n_withheld = 0;
	for (int i = 0; i < g_npairs; i++) {
		sd_pair *p = &g_pairs[i];
		sd_result r;
		memset(&r, 0, sizeof(r));
		r.total_pixels = RT_W * RT_H;
		r.artifact[0] = 0;
		snprintf(r.artifact, sizeof(r.artifact), "-");
		int is_control = strncmp(p->role, "control-", 8) == 0;
		struct timeval t0, t1;
		gettimeofday(&t0, NULL);
		if (!is_control && !f32_gate_corpus_allowed(&gate)) {
			r.status = "withheld-controls-invalid";
			snprintf(r.diagnostic, sizeof(r.diagnostic), "first-failed-control=%s", gate.first_failure);
			n_withheld++;
			print_row(p, &r);
			continue;
		}
		const int is_tex_ctl = strcmp(p->role, "control-texture") == 0 ||
		                       strcmp(p->role, "control-texture-neg") == 0;
		if (is_tex_ctl)
			have_tex = 1;
		u32 sa = 0, sb = 0;
		void *A = load_container(p->a_path, &sa);
		void *B = load_container(p->b_path, &sb);
		const int is_k = strcmp(p->role, "control-f32-k") == 0;
		const int is_xy = strcmp(p->role, "control-f32-xy") == 0;
		const int is_frames = strcmp(p->role, "control-f32-frames") == 0;
		const int is_mprobe = strcmp(p->role, "control-binder-matrix-probe") == 0;
		const int is_mneg = strcmp(p->role, "control-binder-matrix-neg") == 0;
		const int is_mtwin = strcmp(p->role, "control-binder-matrix") == 0;
		const char *twin_refuse = NULL;
		f32_twin_facts tf;
		int ok_control = 1;
		char diag[320] = "";
		/* Decided for EVERY row, controls included, before any special case
		 * (f32_row_refusal): unsupported outputs, vertex program, judge=,
		 * or binder kinds float mode has no proving set for. */
		sd_outdecl da, db;
		unsigned bneed = 0;
		const char *refuse = NULL;
		int set_known = 1;
		if (A && B) {
			fp_declared_outputs(A, sa, &da);
			fp_declared_outputs(B, sb, &db);
			cellGcmCgInitProgram((CGprogram)A);
			cellGcmCgInitProgram((CGprogram)B);
			bneed = binder_needed((CGprogram)A, strcmp(p->uniform_set, "auto") == 0) |
			        binder_needed((CGprogram)B, strcmp(p->uniform_set, "auto") == 0);
			refuse = f32_row_refusal(da.color_mask, db.color_mask, da.depth_replace, db.depth_replace,
			                         p->vp_path[0] != 0, p->judge_mask_extra || p->judge_depth_extra, bneed,
			                         f32_matrix_admitted((CGprogram)A) && f32_matrix_admitted((CGprogram)B),
			                         f32_gate_matrix_ready(&gate), f32_is_matrix_role(p->role));
			/* a named set with no entries would apply nothing, silently */
			if (!uniformSetIsNone(p->uniform_set) && strcmp(p->uniform_set, "auto") != 0) {
				set_known = 0;
				for (int u = 0; u < g_nuniforms; u++)
					if (strcmp(g_uniforms[u].set, p->uniform_set) == 0)
						set_known = 1;
			}
		}
		if (!A || !B) {
			r.status = !A ? "load-failed-a" : "load-failed-b";
			ok_control = 0;
		} else if (refuse) {
			r.status = refuse;
			snprintf(diag, sizeof(diag), "colours a=%x b=%x depth a=%d b=%d vp=%s judge=%d binder=0x%x (RECT=1 CUBE=2 3D=4 matrix=8)",
			         da.color_mask, db.color_mask, da.depth_replace, db.depth_replace,
			         p->vp_path[0] ? p->vp_path : "-", p->judge_mask_extra || p->judge_depth_extra, bneed);
			ok_control = 0;
			n_refused += !is_control;
		} else if (!set_known) {
			r.status = "uniform-set-unknown";
			ok_control = 0;
		} else if (is_k && (!p->has_ka || !p->has_kb)) {
			r.status = "control-f32-k-needs-ka-kb";
			ok_control = 0;
		} else if (is_k && !f32_k_recipe_ok(p->name, p->ka, p->kb)) {
			/* a named core control's words are fixed in f32_gate.h, never
			 * taken from the manifest alone (review of f37d5f41) */
			r.status = "control-f32-k-recipe-mismatch";
			ok_control = 0;
		} else if (is_mtwin && (twin_refuse = f32_matrix_twin_refusal(p->name, p->uniform_set, p->a_path, p->b_path,
		                                                             f32_twin_facts_of(A, sa, B, sb, &tf))) != NULL) {
			/* a twin's pinned recipe: its shape, its two containers, auto uniforms */
			r.status = twin_refuse;
			snprintf(diag, sizeof(diag), "a_shape=%d a_rows_read=%d a_other_uniforms=%d b_uniforms=%d same=%d",
			         tf.a_shape, tf.a_rows_referenced, tf.a_other_uniforms, tf.b_uniforms, tf.same_bytes);
			ok_control = 0;
		} else if (is_mtwin && !f32_gate_matrix_prereq_ok(&gate)) {
			/* never draw a matrix control before its prerequisites passed */
			r.status = "matrix-prereq-unmet";
			ok_control = 0;
		} else if (is_mprobe || is_mneg) {
			/* a direct matrix probe or an injected-fault negative: the pinned recipe,
			 * the parameter table it must exercise, then side A (with the negative's
			 * fault, armed for that draw only) and side B (never faulted) must each
			 * read back their exact words on every pixel */
			const f32_matrix_recipe *m = f32_matrix_recipe_find(p->role, p->name);
			u32 skipw[4] = { 0, 0, 0, 0 };
			int ta = 0, tb = 0, pa = 0, pb = 0, ra = 0, rb = 0;
			if (!m || !f32_matrix_fields_ok(p->role, p->name, p->has_expect, p->expect, p->has_normal, p->normal)) {
				r.status = "matrix-recipe-mismatch";
				ok_control = 0;
			} else if (!f32_matrix_reflection_ok((CGprogram)A, m) || !f32_matrix_reflection_ok((CGprogram)B, m)) {
				r.status = "matrix-probe-reflection-unexpected";
				ok_control = 0;
			} else if (m->fault == 2 && (!f32_matrix_skip_words(A, sa, m, skipw) ||
			                             memcmp(skipw, p->expect, sizeof(skipw)) != 0)) {
				r.status = "matrix-skip-words-unverified";
				snprintf(diag, sizeof(diag), "container words %08x,%08x,%08x,%08x", (unsigned)skipw[0],
				         (unsigned)skipw[1], (unsigned)skipw[2], (unsigned)skipw[3]);
				ok_control = 0;
			} else if (!f32_gate_matrix_prereq_ok(&gate)) {
				r.status = "matrix-prereq-unmet";
				ok_control = 0;
			} else if (!autos_ok) {
				r.status = "auto-invalid";
				ok_control = 0;
			} else {
				g_mfault_pending.kind = m->fault;
				g_mfault_pending.r = m->fault_r;
				g_mfault_pending.c = m->fault_c;
				ra = f32_side(ctx, kcont, A, "auto", NULL, 1, have_tex, a_off, z_off, g_f32_save_a, &ta, &pa);
				g_mfault_pending.kind = 0;
				g_mfault.kind = 0;
				rb = ra ? 0 : f32_side(ctx, kcont, B, "auto", NULL, 1, have_tex, b_off, z_off, g_f32_save_b, &tb, &pb);
				if (ra || rb) {
					r.status = f32_side_status(ra ? ra : rb, ra ? 'a' : 'b');
					ok_control = 0;
					if (ra == -7 || ra == -8 || rb == -7 || rb == -8)
						f32_gate_fail(&gate, p->name);
				} else {
					const u32 *want_b = is_mneg ? p->normal : p->expect;
					int a_ok = f32_all_equal(g_f32_save_a, p->expect), b_ok = f32_all_equal(g_f32_save_b, want_b);
					ok_control = a_ok && b_ok;
					r.status = ok_control ? (is_mneg ? "matrix-neg-detected" : "matrix-probe-pass")
					                      : (is_mneg ? "matrix-neg-missed" : "matrix-probe-fail");
					snprintf(diag, sizeof(diag), "a=%08x,%08x,%08x,%08x %s b=%08x,%08x,%08x,%08x %s",
					         (unsigned)g_f32_save_a[0], (unsigned)g_f32_save_a[1], (unsigned)g_f32_save_a[2],
					         (unsigned)g_f32_save_a[3], a_ok ? "as-pinned" : "NOT-AS-PINNED",
					         (unsigned)g_f32_save_b[0], (unsigned)g_f32_save_b[1], (unsigned)g_f32_save_b[2],
					         (unsigned)g_f32_save_b[3], b_ok ? "as-pinned" : "NOT-AS-PINNED");
					int wa = dump_f32(p->name, 'a', g_f32_save_a), wb = dump_f32(p->name, 'b', g_f32_save_b);
					if (wa && wb) {
						snprintf(r.artifact, sizeof(r.artifact), "artifacts/%s_{a,b}.f32", p->name);
					} else {
						snprintf(r.artifact, sizeof(r.artifact), "WRITE-FAILED a=%d b=%d", wa, wb);
						f32_gate_artifact_failed(&gate, p->name);
					}
				}
			}
		} else if (is_frames) {
			/* three frames, three word sets, each read back exactly */
			int tries = 0, painted = 0, rc = 0;
			r.status = "identical";
			for (int fr = 0; fr < 3 && !rc; fr++) {
				float kv[4] = { (float)(fr + 1), -(float)(fr + 1), 0.5f * (float)(fr + 1), 1000.0f + (float)fr };
				u32 kw[4];
				memcpy(kw, kv, sizeof(kw));
				rc = f32_side(ctx, kcont, A, "0", kw, 1, 1, a_off, z_off, g_f32_save_a, &tries, &painted);
				if (!rc && !f32_all_equal(g_f32_save_a, kw)) {
					snprintf(diag, sizeof(diag), "frame %d did not read back its words", fr);
					r.status = "control-failed";
					ok_control = 0;
					break;
				}
			}
			if (rc) {
				r.status = f32_side_status(rc, 'a');
				ok_control = 0;
				if (rc == -7)
					snprintf(diag, sizeof(diag), "%s", g_f32_init_diag);
			}
		} else {
			{
				int ta = 0, tb = 0, pa = 0, pb = 0;
				const char *us = p->uniform_set;
				int tex_ok = textures_ok, use_tex = have_tex;
				const int named_set = !uniformSetIsNone(us) && strcmp(us, "auto") != 0;
				if (strcmp(us, "auto") == 0 && !autos_ok && strcmp(p->role, "control-auto") != 0) {
					r.status = "auto-invalid";
					ok_control = 0;
				} else if (named_set && !uniforms_ok && strcmp(p->role, "control-uniform") != 0) {
					r.status = "uniforms-invalid";
					ok_control = 0;
				} else {
					/* As on the default path: the uniform and auto controls are
					 * asymmetric (side B has the value baked and no parameter),
					 * so their set applies to side A only; the texture control
					 * may bind samplers while its own gate is still closed. */
					const char *us_b = (strcmp(p->role, "control-uniform") == 0 ||
					                    strcmp(p->role, "control-uniform-neg") == 0 ||
					                    strcmp(p->role, "control-auto") == 0) ? "0" : us;
					/* control-uniform-neg: the set is NOT applied to side A
					 * either, so A shows its embedded default against B's baked
					 * value - the pair must differ, proving the uniform control
					 * can see a missing application. */
					const char *us_a = strcmp(p->role, "control-uniform-neg") == 0 ? "0" : us;
					if (is_tex_ctl)
						tex_ok = 1;
					int ra = f32_side(ctx, kcont, A, us_a, is_k ? p->ka : NULL, tex_ok, use_tex,
					                  a_off, z_off, g_f32_save_a, &ta, &pa);
					int rb = ra ? 0 : f32_side(ctx, kcont, B, us_b, is_k ? p->kb : NULL, tex_ok, use_tex,
					                           b_off, z_off, g_f32_save_b, &tb, &pb);
					r.painted_a = pa;
					r.painted_b = pb;
					if (ra || rb) {
						r.status = f32_side_status(ra ? ra : rb, ra ? 'a' : 'b');
						if (ra == -7 || rb == -7)
							snprintf(diag, sizeof(diag), "%s", g_f32_init_diag);
						ok_control = 0;
						if (ra == -7 || ra == -8 || rb == -7 || rb == -8)
							f32_gate_fail(&gate, p->name);  /* the instrument itself failed */
					} else if (pa == 0 && pb == 0) {
						r.status = "vacuous";
						ok_control = 0;
					} else {
						int pn = 0;
						char first[96];
						r.status = f32_verdict(g_f32_save_a, g_f32_save_b, &r.diff_pixels, &pn, first, sizeof(first));
						snprintf(diag, sizeof(diag), "tries a=%d b=%d painted a=%d b=%d paired_nan_lanes=%d %s",
						         ta, tb, pa, pb, pn, first);
						int wa = dump_f32(p->name, 'a', g_f32_save_a);
						int wb = dump_f32(p->name, 'b', g_f32_save_b);
						if (wa && wb) {
							snprintf(r.artifact, sizeof(r.artifact), "artifacts/%s_{a,b}.f32", p->name);
						} else {
							/* The verdict stays as compared (and is still counted);
							 * the run is latched INVALID in the gate, where no later
							 * control result can clear it (review 20:12). */
							snprintf(r.artifact, sizeof(r.artifact), "WRITE-FAILED a=%d b=%d", wa, wb);
							f32_gate_artifact_failed(&gate, p->name);
						}
						if (is_k) {
							int same = memcmp(p->ka, p->kb, sizeof(p->ka)) == 0;
							int nan = 0;
							for (int l = 0; l < 4; l++) nan |= f32_is_nan(p->ka[l]);
							const char *want = !same ? "mismatch" : (nan ? "paired-nan" : "identical");
							if (!f32_all_equal(g_f32_save_a, p->ka) || !f32_all_equal(g_f32_save_b, p->kb) ||
							    strcmp(r.status, want) != 0 ||
							    (!same && r.diff_pixels != RT_W * RT_H)) {
								ok_control = 0;
								snprintf(diag + strlen(diag), sizeof(diag) - strlen(diag),
								         " want=%s words-exact a=%d b=%d", want,
								         f32_all_equal(g_f32_save_a, p->ka), f32_all_equal(g_f32_save_b, p->kb));
							}
						} else if (is_xy) {
							if (strcmp(r.status, "identical") != 0 || !f32_xy_ok(g_f32_save_a)) {
								ok_control = 0;
								strncat(diag, " xy-addressing-failed", sizeof(diag) - strlen(diag) - 1);
							}
						} else if (is_tex_ctl) {
							/* The baked twin writes n/255 literals, and the RSX does
							 * not expand an 8-bit texel to exactly n/255 (measured on
							 * hardware 2026-10-19: 0x3f7d0000 against 0x3f7cfcfe), so
							 * this control cannot be bit-exact.  It proves BINDING
							 * (the right texture, channels, wrap), judged by a stated
							 * 8-bit predicate (f32_q8_compare) with the raw status kept;
							 * this is a binding test, not a proof that it reproduces
							 * the default target's conversion for every value.  The
							 * -neg twin (a wrong channel permutation baked) must be
							 * DETECTED by the same predicate.  Corpus rows stay
							 * bit-exact. */
							int q = f32_q8_compare(g_f32_save_a, g_f32_save_b);
							const int neg = strcmp(p->role, "control-texture-neg") == 0;
							ok_control = neg ? q == 0 : q == 1;
							const char *raw = r.status;
							r.status = q < 0 ? "binding-out-of-domain" :
							           neg ? (q == 0 ? "binding-neg-detected" : "binding-neg-missed") :
							                 (q == 1 ? "binding-pass-8bit" : "binding-fail-8bit");
							snprintf(diag + strlen(diag), sizeof(diag) - strlen(diag), " raw=%s", raw);
						} else if (strcmp(p->role, "control-uniform-neg") == 0) {
							/* must SEE the missing application as a difference */
							ok_control = strcmp(r.status, "mismatch") == 0;
							r.status = ok_control ? "uniform-neg-detected" : "uniform-neg-missed";
						} else if (is_control) {
							ok_control = strcmp(r.status, "identical") == 0;
						}
					}
				}
			}
		}
		if (is_control) {
			/* every control is required: a failure latches the run INVALID */
			if (f32_is_matrix_role(p->role))
				f32_gate_matrix_control(&gate, p->role, p->name, ok_control);
			else
				f32_gate_control(&gate, p->role, p->name, ok_control);
			if (!ok_control) {
				if (is_tex_ctl) textures_ok = 0;
				else if (strcmp(p->role, "control-auto") == 0) autos_ok = 0;
				else if (strcmp(p->role, "control-uniform") == 0) uniforms_ok = 0;
				if (strcmp(r.status, "identical") == 0 || strcmp(r.status, "mismatch") == 0 ||
				    strcmp(r.status, "paired-nan") == 0)
					r.status = "control-failed";
			} else {
				if (strcmp(p->role, "control-auto") == 0) autos_ok = 1;
				if (strcmp(p->role, "control-uniform") == 0) uniforms_ok = 1;
			}
		} else {
			if (strcmp(r.status, "identical") == 0) n_ident++;
			else if (strcmp(r.status, "mismatch") == 0) { n_mismatch++; f32_gate_corpus_result(&gate, 1); }
			else if (strcmp(r.status, "paired-nan") == 0) n_pnan++;
			else if (strcmp(r.status, "vacuous") == 0) n_vacuous++;
			else if (strncmp(r.status, "f32-", 4) != 0) n_other++;
			/* poison canary: the k container must still read back exactly */
			static const u32 canary_w[4] = { 0x3fc00000u, 0xc0200000u, 0x40500000u, 0xc0840000u };
			int ct = 0, cp = 0;
			int crc = f32_side(ctx, kcont, kcont, "0", canary_w, 1, 1, a_off, z_off, g_f32_save_a, &ct, &cp);
			if (crc || !f32_all_equal(g_f32_save_a, canary_w)) {
				snprintf(r.diagnostic, sizeof(r.diagnostic), "%s", diag);
				gettimeofday(&t1, NULL);
				r.elapsed_ms = (t1.tv_sec - t0.tv_sec) * 1000L + (t1.tv_usec - t0.tv_usec) / 1000L;
				print_row(p, &r);
				printf("shader-differential: f32 canary failed after row %s\nSHADER_DIFF_INVALID\n", p->name);
				return 2;
			}
		}
		snprintf(r.diagnostic, sizeof(r.diagnostic), "%s", diag[0] ? diag : "-");
		gettimeofday(&t1, NULL);
		r.elapsed_ms = (t1.tv_sec - t0.tv_sec) * 1000L + (t1.tv_usec - t0.tv_usec) / 1000L;
		print_row(p, &r);
		free(A);
		free(B);
	}
	int rc = f32_gate_exit(&gate);
	/* the binding controls are required only once a corpus row was judged */
	for (int q = 0; q < (gate.checked ? F32_GATE_NREQ : F32_GATE_NCORE); q++)
		if (!gate.passed[q])
			printf("shader-differential: required f32 control '%s' did not pass\n", f32_gate_required[q]);
	if (gate.invalid)
		printf("shader-differential: run INVALID, first failed control: %s\n", gate.first_failure);
	printf("shader-differential: f32 summary identical=%d mismatch=%d paired_nan=%d vacuous=%d refused=%d other=%d withheld=%d frames=%u\n",
	       n_ident, n_mismatch, n_pnan, n_vacuous, n_refused, n_other, n_withheld, (unsigned)g_f32_frame);
	puts(f32_gate_verdict(rc));
	return rc;
}

int main(int argc, const char **argv)
{
	(void)argc; (void)argv;
#ifdef SD_LOG_FILE
	/* hardware package (SD_HW_PKG): no TTY on a console, so every line goes
	 * to this file, unbuffered, so a hang keeps everything printed before it */
	if (freopen(SD_LOG_FILE, "w", stdout))
		setvbuf(stdout, NULL, _IONBF, 0);
#endif
	printf("shader-differential: A/B pixel-differential rig, increment 1\n");

	if (!load_manifest()) {
		printf("SHADER_DIFF_INVALID\n");
		return 2;
	}
	if (!load_uniforms()) {
		printf("SHADER_DIFF_INVALID\n");
		return 2;
	}
	printf("shader-differential: %d pairs, %d uniform entries, target=%s\n",
	       g_npairs, g_nuniforms, g_target);

	sys_addr_t host_addr = 0;
	/* LV2 pages, not the sbrk heap (see gcm_host_buffer.h).  Never freed
	 * after GCM init — the RSX may still fetch from it; process exit
	 * reclaims it. */
	if (gcm_host_buffer_alloc(HOST_SIZE, &host_addr) != 0) {
		printf("shader-differential: gcm_host_buffer_alloc failed\nSHADER_DIFF_INVALID\n");
		return 2;
	}
	if (!init_screen((void *)(uintptr_t)host_addr, HOST_SIZE)) {
		printf("shader-differential: init failed\nSHADER_DIFF_INVALID\n");
		return 2;
	}
	CellGcmContextData *ctx = (CellGcmContextData *)gCellGcmCurrentContext;

	display_buffer buffers[MAX_BUFFERS];
	for (int i = 0; i < MAX_BUFFERS; i++) {
		if (!make_buffer(&buffers[i], i)) {
			printf("shader-differential: buffer init failed\nSHADER_DIFF_INVALID\n");
			cellGcmFinish(ctx, 0);
			return 2;
		}
	}
	if (cellGcmSetFlip(ctx, (uint8_t)(MAX_BUFFERS - 1)) == 0) {
		cellGcmFlush(ctx);
		cellGcmSetWaitFlip(ctx);
	}

	/* Bind the backbuffer once and idle before any RT switch (proven
	 * boot sequence — see the readback rig). */
	set_rt_surface(ctx, buffers[0].offset, disp_depth_offset,
	               display_pitch, (u16)display_w, (u16)display_h);
	wait_rsx_idle(ctx);

	/* ---- shared VP + geometry ---- */
	vpo = (CGprogram)sd_pos_allch_vpo;
	cellGcmCgInitProgram(vpo);
	u32 vpsize = 0;
	cellGcmCgGetUCode(vpo, &vp_ucode, &vpsize);

	CGparameter pos = cellGcmCgGetNamedParameter(vpo, "in_position");
	CGparameter tc  = cellGcmCgGetNamedParameter(vpo, "in_texcoord");
	position_index  = pos ? (int)cellGcmCgGetParameterResource(vpo, pos) - CG_ATTR0 : 0;
	texcoord_index  = tc  ? (int)cellGcmCgGetParameterResource(vpo, tc)  - CG_ATTR0 : 8;

	vertex_buffer = (vertex_t *)local_align(128, 4 * sizeof(vertex_t));
	vertex_buffer[0] = (vertex_t){{-1.0f,  1.0f}, {0.0f, 0.0f}};
	vertex_buffer[1] = (vertex_t){{ 1.0f,  1.0f}, {1.0f, 0.0f}};
	vertex_buffer[2] = (vertex_t){{-1.0f, -1.0f}, {0.0f, 1.0f}};
	vertex_buffer[3] = (vertex_t){{ 1.0f, -1.0f}, {1.0f, 1.0f}};
	if (check_addr_to_offset(cellGcmAddressToOffset(vertex_buffer, &vertex_buffer_offset), "vertex_buffer") < 0) { printf("shader-differential: vertex_buffer offset failed\nSHADER_DIFF_INVALID\n"); cellGcmFinish(ctx, 0); return 2; }

	/* VP rows: attributes 1..15, one float4 per vertex each, laid out
	 * per attribute so every array has stride 16 (attr_lane). */
	attr_buffer = (attr_vertex_t *)local_align(128, ATTR_COUNT * 4 * sizeof(attr_vertex_t));
	for (int a = 1; a <= ATTR_COUNT; a++)
		for (int vtx = 0; vtx < 4; vtx++)
			attr_lane(a, vertex_buffer[vtx].uv[0], vertex_buffer[vtx].uv[1],
			          attr_buffer[(a - 1) * 4 + vtx]);
	if (check_addr_to_offset(cellGcmAddressToOffset(attr_buffer, &attr_buffer_offset), "attr_buffer") < 0) { printf("shader-differential: attr_buffer offset failed\nSHADER_DIFF_INVALID\n"); cellGcmFinish(ctx, 0); return 2; }

	cellGcmCgUploadInternalConsts(ctx, vpo);

	if (!init_procedural_texture()) {
		printf("shader-differential: texture alloc failed\nSHADER_DIFF_INVALID\n");
		cellGcmFinish(ctx, 0);
		return 2;
	}

	/* ---- readback buffer at the host region's tail ---- */
	g_readback = (u32 *)((char *)(uintptr_t)host_addr + HOST_SIZE - (64 * 1024));
	if (cellGcmAddressToOffset(g_readback, &g_readback_off) != 0) {
		printf("shader-differential: readback offset failed\nSHADER_DIFF_INVALID\n");
		cellGcmFinish(ctx, 0);
		return 2;
	}

	/* `@rt f32`: the float render-target runner owns the whole run (its 64 KB
	 * images fit the readback buffer above exactly); without the directive
	 * nothing below changes. */
	if (g_rt_f32) {
		int rc = run_f32(ctx);
		/* RPCS3 holds its TTY log open exclusively while it runs, so the
		 * host cannot read the verdict there before the emulator exits;
		 * this file in dev_hdd0 is what the boot script polls. */
		FILE *vf = fopen(SD_ROOT "f32-verdict.txt", "w");
		if (vf) {
			fprintf(vf, "%s\n", rc == 0 ? "SHADER_DIFF_OK" : rc == 1 ? "SHADER_DIFF_FAIL" : "SHADER_DIFF_INVALID");
			fclose(vf);
		}
		cellGcmFinish(ctx, 0);
		return rc;
	}

	/* ---- four colour RTs per side (A and B), one shared zeta ----
	 * Colour target 0 is every row's; targets 1..3 and the zeta surface
	 * are bound only for rows whose containers declare them (differential-manifest-judging).
	 * 64x64 A8R8G8B8, 16 KB each. */
	u32 rt_pitch = RT_W * 4;
	u32 rt_sz    = rt_pitch * RT_H;
	u32 rt_a_offs[4], rt_b_offs[4];
	u32 rt_depth_off = 0;
	int rt_alloc_ok = 1;
	for (int t = 0; t < 4; t++) {
		u32 *ra = (u32 *)local_align(64, rt_sz);
		u32 *rb = (u32 *)local_align(64, rt_sz);
		if (cellGcmAddressToOffset(ra, &rt_a_offs[t]) != 0 ||
		    cellGcmAddressToOffset(rb, &rt_b_offs[t]) != 0)
			rt_alloc_ok = 0;
	}
	void *rt_depth = local_align(64, rt_sz);
	if (!rt_alloc_ok || cellGcmAddressToOffset(rt_depth, &rt_depth_off) != 0) {
		printf("shader-differential: RT alloc failed\nSHADER_DIFF_INVALID\n");
		cellGcmFinish(ctx, 0);
		return 2;
	}
	u32 rt_a_off = rt_a_offs[0], rt_b_off = rt_b_offs[0];

	/* One save image per judged output per side: 0..3 colour, 4 depth. */
	u32 *save_a_all[SD_OUT_MAX], *save_b_all[SD_OUT_MAX];
	int save_ok = 1;
	for (int o = 0; o < SD_OUT_MAX; o++) {
		save_a_all[o] = (u32 *)malloc(rt_sz);
		save_b_all[o] = (u32 *)malloc(rt_sz);
		if (!save_a_all[o] || !save_b_all[o])
			save_ok = 0;
	}
	if (!save_ok) {
		printf("shader-differential: save alloc failed\nSHADER_DIFF_INVALID\n");
		cellGcmFinish(ctx, 0);
		return 2;
	}
	u32 *save_a = save_a_all[0], *save_b = save_b_all[0];

	/* ---- controls first, judged in manifest order ---- */
	int controls_ok = 1;
	int uniforms_ok = 1;   /* flipped by a failed control-uniform row */
	int uniforms_skipped = 0;
	int textures_ok = 1;   /* flipped by a failed control-texture row */
	int textures_skipped = 0;
	int autos_ok = 1;      /* flipped by a failed control-auto row */
	int unsupported = 0;   /* gated rows the binder could not serve */
	int vacuous = 0;       /* gated rows where neither side painted */
	int blind = 0;         /* gated rows whose KIL never fired: no verdict on the kill */
	int unstable = 0;      /* gated rows where a side never repeated a frame */
	int unjudged = 0;     /* path-pair rows whose premise row was not identical */
	int vp_ok = 1;         /* flipped by a failed control-vp-identical/mismatch */
	int vp_autos_ok = 1;   /* flipped by a failed control-vp-auto */
	int vp_skipped = 0;    /* vp rows withheld behind a red VP control */
	const char *prev_role = "";       /* the row before this one, for path-pair */
	const char *prev_status = "";
	const char *prev_name = "";
	const char *prev_a_path = "";
	u32 canary_sz = 0;
	void *canary = load_container(g_pairs[0].a_path, &canary_sz);
	if (!canary) {
		printf("shader-differential: cannot load the identity control's container for the poison canary\nSHADER_DIFF_INVALID\n");
		cellGcmFinish(ctx, 0);
		return 2;
	}
	int have_tex_control = 0;
	/* GATE EXISTENCE IS NOT GATE SUCCESS (differential-manifest-judging).  The MRT and
	 * depth instruments are proven by a COMPLETE set of reference-
	 * compiled controls, each of which must RUN AND PASS ahead of any row
	 * that leans on the instrument.  Both gates start closed and nothing
	 * but a passing control opens them: a missing control, a control
	 * placed after the corpus, or a red control withholds every row that
	 * needs the instrument.  The first draft initialised the gates open
	 * and scanned for the mismatch role's mere presence, so a manifest
	 * with its controls after the corpus judged the corpus blind and a
	 * deleted identical/blind control went unnoticed (review
	 * 2026-09-06).  The stager refuses such manifests before they are
	 * written; this is the second line. */
	unsigned mrt_seen = 0, mrt_pass = 0, depth_seen = 0, depth_pass = 0;
	int outputs_skipped = 0;   /* rows withheld behind an incomplete or red MRT/depth proving set */
	for (int i = 0; i < g_npairs; i++) {
		if (strcmp(g_pairs[i].role, "control-texture") == 0)
			have_tex_control = 1;
	}
	int failures = 0;
	for (int i = 0; i < g_npairs; i++) {
		const sd_pair *p = &g_pairs[i];
		sd_result r;

		/* A failed uniform control invalidates uniform-DEPENDENT rows
		 * only: judging them would compare unapplied embedded defaults
		 * and report plausible verdicts about values nobody set. */
		if (!uniforms_ok && i > 1 && !uniformSetIsNone(p->uniform_set) &&
		    strcmp(p->role, "control-uniform") != 0) {
			r.status = "uniforms-invalid";
			r.max_delta = 0;
			r.diff_pixels = 0;
			r.total_pixels = 0;
			r.elapsed_ms = 0;
			snprintf(r.diagnostic, sizeof(r.diagnostic),
			         "skipped: control-uniform failed");
			snprintf(r.artifact, sizeof(r.artifact), "-");
			print_row(p, &r);
			uniforms_skipped++;
			prev_role = p->role;
			prev_status = r.status;
			prev_name = p->name;
			prev_a_path = p->a_path;
			continue;
		}

		/* A path-pair row is an measurement comparison only while its
		 * premise holds: the established compiler row immediately before it (the
		 * same shader's default-path container against the established compiler)
		 * must have judged identical.  "Default equals general" is
		 * satisfiable by both being wrong the same way, so the row
		 * checks the premise in the run rather than assuming it, and a
		 * failed premise withholds the verdict as unjudged - the
		 * premise row itself already failed the run as a reference
		 * row (review condition on the path-pair role). */
		if (strcmp(p->role, "path-pair") == 0 &&
		    !(strcmp(prev_role, "reference") == 0 &&
		      strcmp(prev_status, "identical") == 0 &&
		      strcmp(prev_a_path, p->a_path) == 0)) {
			r.status = "path-pair-unjudged";
			r.max_delta = 0;
			r.diff_pixels = 0;
			r.total_pixels = 0;
			r.elapsed_ms = 0;
			snprintf(r.diagnostic, sizeof(r.diagnostic),
			         "premise row before it (%s %s, %s) is not an identical reference row for this default container",
			         prev_name[0] ? prev_name : "none",
			         prev_role[0] ? prev_role : "none",
			         prev_status[0] ? prev_status : "none");
			snprintf(r.artifact, sizeof(r.artifact), "-");
			print_row(p, &r);
			unjudged++;
			prev_role = p->role;
			prev_status = r.status;
			prev_name = p->name;
			prev_a_path = p->a_path;
			continue;
		}

		/* A failed auto control invalidates auto rows only, counted
		 * with the uniform skips: they are uniform-dependent rows. */
		if (!autos_ok && strcmp(p->uniform_set, "auto") == 0 &&
		    strcmp(p->role, "control-auto") != 0) {
			r.status = "auto-invalid";
			r.max_delta = 0;
			r.diff_pixels = 0;
			r.total_pixels = 0;
			r.elapsed_ms = 0;
			snprintf(r.diagnostic, sizeof(r.diagnostic),
			         "skipped: control-auto failed");
			snprintf(r.artifact, sizeof(r.artifact), "-");
			print_row(p, &r);
			uniforms_skipped++;
			prev_role = p->role;
			prev_status = r.status;
			prev_name = p->name;
			prev_a_path = p->a_path;
			continue;
		}

		/* VP rows behind a red VP control are withheld, the same shape
		 * as the uniform and texture gates: a comparator that could not
		 * see a one-lane difference between two vertex programs, or
		 * whose synthesised matrices disagree with the host's, judges
		 * nothing about a vertex program. */
		if (strncmp(p->role, "vp-", 3) == 0 &&
		    (!vp_ok || (!vp_autos_ok && strcmp(p->uniform_set, "auto") == 0))) {
			r.status = vp_ok ? "vp-auto-invalid" : "vp-controls-invalid";
			r.max_delta = 0;
			r.diff_pixels = 0;
			r.total_pixels = 0;
			r.elapsed_ms = 0;
			snprintf(r.diagnostic, sizeof(r.diagnostic),
			         vp_ok ? "skipped: control-vp-auto failed"
			               : "skipped: a VP comparator control failed");
			snprintf(r.artifact, sizeof(r.artifact), "-");
			print_row(p, &r);
			vp_skipped++;
			prev_role = p->role;
			prev_status = r.status;
			prev_name = p->name;
			prev_a_path = p->a_path;
			continue;
		}
		/* vp-path-pair: the same premise rule as path-pair, against the
		 * vp-reference row immediately before it. */
		if (strcmp(p->role, "vp-path-pair") == 0 &&
		    !(strcmp(prev_role, "vp-reference") == 0 &&
		      strcmp(prev_status, "identical") == 0 &&
		      strcmp(prev_a_path, p->a_path) == 0)) {
			r.status = "vp-path-pair-unjudged";
			r.max_delta = 0;
			r.diff_pixels = 0;
			r.total_pixels = 0;
			r.elapsed_ms = 0;
			snprintf(r.diagnostic, sizeof(r.diagnostic),
			         "premise row before it (%s %s, %s) is not an identical vp-reference row for this default container",
			         prev_name[0] ? prev_name : "none",
			         prev_role[0] ? prev_role : "none",
			         prev_status[0] ? prev_status : "none");
			snprintf(r.artifact, sizeof(r.artifact), "-");
			print_row(p, &r);
			unjudged++;
			prev_role = p->role;
			prev_status = r.status;
			prev_name = p->name;
			prev_a_path = p->a_path;
			continue;
		}

		if (is_vp_role(p->role))
			judge_vp_pair(ctx, p, rt_a_off, rt_b_off, rt_depth_off, rt_pitch,
			              save_a, save_b, &r);
		else
			judge_pair(ctx, p, textures_ok, have_tex_control,
			           gate_state(mrt_seen, mrt_pass, SD_MRT_C_ALL),
			           gate_state(depth_seen, depth_pass, SD_DEP_C_ALL),
			           rt_a_offs, rt_b_offs, rt_depth_off, rt_pitch,
			           save_a_all, save_b_all, &r);
		print_row(p, &r);
		prev_role = p->role;
		prev_status = r.status;
		prev_name = p->name;
		prev_a_path = p->a_path;

		if (strcmp(r.status, "textures-invalid") == 0) {
			/* Withheld, not failed: the red texture control already
			 * counted, the same accounting as the uniform skip. */
			textures_skipped++;
			continue;
		}
		if (strcmp(r.status, "mrt-invalid") == 0 || strcmp(r.status, "depth-invalid") == 0) {
			/* Withheld behind a red MRT/depth control, which already
			 * counted as the failure. */
			outputs_skipped++;
			continue;
		}
		if (strcmp(r.status, "mrt-unvalidated") == 0 || strcmp(r.status, "depth-unvalidated") == 0) {
			/* Withheld because the proving set had not run and passed
			 * ahead of this row: counted as withheld for the summary
			 * AND as a failure below, since no control failed for it. */
			outputs_skipped++;
		}

		if (strcmp(p->role, "control-vp-identical") == 0) {
			/* One vertex container byte-copied twice under every
			 * channel it declares: must judge identical. */
			if (strcmp(r.status, "identical") != 0) {
				printf("shader-differential: control-vp-identical judged '%s' - a byte-copied vertex pair must be identical; vp rows will not be judged\n",
				       r.status);
				vp_ok = 0;
				failures++;
			}
			goto post_row;
		}
		if (strcmp(p->role, "control-vp-mismatch") == 0) {
			/* Two vertex programs differing in ONE output lane: must
			 * judge mismatch, and in exactly one channel - the
			 * comparator must localise, not just notice. */
			if (strcmp(r.status, "mismatch") != 0 || r.diff_channels != 1 ||
			    strcmp(r.diff_channel, "tc1") != 0) {
				/* The channel must be THE one the fixture changed, not
				 * merely one: a wiring fault between the channel table
				 * and the coverage FPs that reported one wrong channel
				 * would otherwise open every vp row (review finding,
				 * review). */
				printf("shader-differential: control-vp-mismatch judged '%s' in %d channel(s) (%s) - the VP comparator did not see the one-lane difference as channel tc1 alone; vp rows will not be judged\n",
				       r.status, r.diff_channels, r.diff_channel);
				vp_ok = 0;
				failures++;
			}
			goto post_row;
		}
		if (strcmp(p->role, "control-vp-unwritten") == 0) {
			/* A reference-compiled vertex program declaring a TEXCOORD
			 * it never writes, byte-copied: the decoder must name it.
			 * Fails the run, withholds nothing. */
			int ok = strcmp(r.status, "vp-output-unwritten-a") == 0;
			printf("shader-differential: control-vp-unwritten: status %s: %s\n",
			       r.status, ok ? "the VP outw decoder names a declared-but-unwritten channel"
			                    : "NOT NAMED - a vertex program that never writes a channel it declares would pass this rig unseen");
			if (!ok)
				failures++;
			goto post_row;
		}
		if (strcmp(p->role, "control-vp-auto") == 0) {
			/* Synthesised matrix and vector vs the stager's baked twin:
			 * identical iff auto_matrix_element / auto_value agree with
			 * the host's copies AND the upload lands row by row. */
			if (strcmp(r.status, "identical") != 0) {
				printf("shader-differential: control-vp-auto judged '%s' - synthesised VP uniforms disagree with the host's; auto vp rows will not be judged\n",
				       r.status);
				vp_autos_ok = 0;
				failures++;
			}
			goto post_row;
		}

		if (strcmp(p->role, "control-calibration") == 0) {
			/* A tenth-of-a-step bias crosses a rounding boundary on
			 * about one pixel column in ten.  Fewer than 5% moved
			 * means the comparator has lost sensitivity below the
			 * quantisation floor; more than 20%, or any delta above
			 * 1, means it is not comparing the images it claims to.
			 * Fails the run, withholds nothing: every verdict in the
			 * run rests on this floor, and the number is printed. */
			int pct10 = r.total_pixels ? (r.diff_pixels * 1000) / r.total_pixels : 0;
			int ok = strcmp(r.status, "mismatch") == 0 && r.max_delta == 1 &&
			         pct10 >= 50 && pct10 <= 200;
			printf("shader-differential: control-calibration: %d.%d%% of pixels moved by max_delta %d under a 1/2550 bias (window 5%%..20%%, max_delta 1): %s\n",
			       pct10 / 10, pct10 % 10, r.max_delta, ok ? "sensitivity at the quantisation floor" : "OUTSIDE THE WINDOW - the comparator's sensitivity is not what every verdict assumes");
			if (!ok)
				failures++;
			goto post_row;
		}

		if (strcmp(p->role, "control-discard") == 0) {
			/* Two reference-compiled programs that KILL different
			 * bands of the quad: side A u < 0.25 (16 columns, 1024
			 * pixels), side B u < 0.5 (32 columns).  The comparator
			 * must see the 1024 pixels A painted and B killed, the
			 * painted counts must be the arithmetic ones, and the KIL
			 * decoder must have found a kill on both sides - a row
			 * that proves the judge sees a wrong discard as a wrong
			 * band, before any discard witness is believed.  Fails the
			 * run, withholds nothing. */
			int ok = strcmp(r.status, "mismatch") == 0 &&
			         r.painted_a == 3072 && r.painted_b == 2048 &&
			         r.diff_pixels == 1024 && r.kil_a >= 1 && r.kil_b >= 1;
			printf("shader-differential: control-discard: status %s, painted a=%d b=%d (expect 3072/2048), diff_pixels %d (expect 1024), kil a=%u b=%u: %s\n",
			       r.status, r.painted_a, r.painted_b, r.diff_pixels, r.kil_a, r.kil_b,
			       ok ? "the judge sees a kill band" : "NOT AS EXPECTED - a wrong discard could pass this rig unseen");
			if (!ok)
				failures++;
			goto post_row;
		}
		if (strcmp(p->role, "control-discard-blind") == 0) {
			/* One reference-compiled program whose KIL cannot fire
			 * (v.x < -1 on a 0..1 lane), byte-copied to both sides:
			 * must judge discard-blind.  The instrument that names a
			 * witness whose discard never ran is seen to fire once, on
			 * purpose, or its silence on a real row means nothing. */
			int ok = strcmp(r.status, "discard-blind") == 0 &&
			         r.kil_a >= 1 && r.kil_b >= 1;
			printf("shader-differential: control-discard-blind: status %s, painted a=%d b=%d, kil a=%u b=%u: %s\n",
			       r.status, r.painted_a, r.painted_b, r.kil_a, r.kil_b,
			       ok ? "a never-firing KIL is named" : "NOT NAMED - a blind discard witness would read as a verdict");
			if (!ok)
				failures++;
			goto post_row;
		}

		/* ---- every declared output (differential-manifest-judging): the instrument is
		 * proven on reference-compiled controls before any row leans on
		 * it.  All five are reference-compiled by the stager. ---- */
		if (strcmp(p->role, "control-mrt-identical") == 0) {
			/* One four-target container byte-copied twice: identical,
			 * with all four targets judged - the row that proves the
			 * per-target readback lands at all. */
			int ok = strcmp(r.status, "identical") == 0 && r.out_targets == 4 && r.out_mask == 0xf;
			printf("shader-differential: control-mrt-identical: status %s, targets %d judged 0x%x: %s\n",
			       r.status, r.out_targets, r.out_mask,
			       ok ? "four targets read back and agree" : "NOT AS EXPECTED - the MRT readback is not proven");
			mrt_seen |= SD_MRT_C_IDENT;
			if (ok) mrt_pass |= SD_MRT_C_IDENT; else failures++;
			goto post_row;
		}
		if (strcmp(p->role, "control-mrt-mismatch") == 0) {
			/* Two four-target containers that differ ONLY in COLOR2: a
			 * colour-0-only judge calls them identical; this one must
			 * name c2 and nothing else.  Fails the run and closes the
			 * MRT gate. */
			int ok = strcmp(r.status, "mismatch") == 0 && r.out_targets == 4 &&
			         r.out_diff[0] == 0 && r.out_diff[1] == 0 &&
			         r.out_diff[2] > 0 && r.out_diff[3] == 0;
			printf("shader-differential: control-mrt-mismatch: status %s, out c0=%d c1=%d c2=%d c3=%d (expect only c2 to differ): %s\n",
			       r.status, r.out_diff[0], r.out_diff[1], r.out_diff[2], r.out_diff[3],
			       ok ? "the judge sees the third target" : "NOT AS EXPECTED - a wrong colour target could pass this rig unseen");
			mrt_seen |= SD_MRT_C_MIS;
			if (ok) mrt_pass |= SD_MRT_C_MIS; else failures++;
			goto post_row;
		}
		if (strcmp(p->role, "control-sparse-identical") == 0) {
			/* A COLOR1-only container twice: identical with TWO targets
			 * bound, ONLY c1 judged, and every pixel painted on c1 - the
			 * row that proves a program painting nothing on colour 0 is
			 * neither vacuous nor judged on colour 0's leftovers. */
			int ok = strcmp(r.status, "identical") == 0 && r.out_targets == 2 &&
			         r.out_mask == 0x2 && r.painted_a == RT_W * RT_H;
			printf("shader-differential: control-sparse-identical: status %s, bound %d judged 0x%x painted %d: %s\n",
			       r.status, r.out_targets, r.out_mask, r.painted_a,
			       ok ? "a COLOR1-only program is judged on c1 alone" : "NOT AS EXPECTED - a COLOR1-only program cannot get a verdict");
			mrt_seen |= SD_MRT_C_SPARSE_ID;
			if (ok) mrt_pass |= SD_MRT_C_SPARSE_ID; else failures++;
			goto post_row;
		}
		if (strcmp(p->role, "control-sparse-mismatch") == 0) {
			/* COLOR1-only pair differing only in c1's blue (0.5 vs 0.75,
			 * 63 or 64 in 8-bit steps): mismatch on c1, every pixel,
			 * with c0 neither judged nor reported. */
			int ok = strcmp(r.status, "mismatch") == 0 && r.out_mask == 0x2 &&
			         r.out_diff[0] == 0 && r.out_diff[1] == RT_W * RT_H &&
			         r.out_maxd[1] >= 60 && r.out_maxd[1] <= 66;
			printf("shader-differential: control-sparse-mismatch: status %s, judged 0x%x, c1 diff %d max_delta %d (expect 4096 px, ~63): %s\n",
			       r.status, r.out_mask, r.out_diff[1], r.out_maxd[1],
			       ok ? "the judge sees a COLOR1-only difference" : "NOT AS EXPECTED - a wrong COLOR1-only output could pass this rig unseen");
			mrt_seen |= SD_MRT_C_SPARSE_MIS;
			if (ok) mrt_pass |= SD_MRT_C_SPARSE_MIS; else failures++;
			goto post_row;
		}
		if (strcmp(p->role, "control-sparse-skip") == 0) {
			/* COLOR0+COLOR2 twice: THREE targets bound, c0 and c2 judged,
			 * c1 (register R2, scratch for this program) not compared.
			 * Proves the judged set and the bound count are two numbers. */
			int ok = strcmp(r.status, "identical") == 0 && r.out_targets == 3 && r.out_mask == 0x5;
			printf("shader-differential: control-sparse-skip: status %s, bound %d judged 0x%x: %s\n",
			       r.status, r.out_targets, r.out_mask,
			       ok ? "a skipped target is bound but not judged" : "NOT AS EXPECTED - an undeclared target's scratch would be compared");
			mrt_seen |= SD_MRT_C_SPARSE_SKIP;
			if (ok) mrt_pass |= SD_MRT_C_SPARSE_SKIP; else failures++;
			goto post_row;
		}
		if (strcmp(p->role, "control-depth-identical") == 0) {
			/* One depth-exporting container twice: identical with the
			 * zeta surface judged. */
			int ok = strcmp(r.status, "identical") == 0 && r.out_depth &&
			         r.depth_flag_a && r.depth_flag_b;
			printf("shader-differential: control-depth-identical: status %s, depth judged %d, depthReplace a=%d b=%d: %s\n",
			       r.status, r.out_depth, r.depth_flag_a, r.depth_flag_b,
			       ok ? "the zeta surface reads back and agrees" : "NOT AS EXPECTED - the depth readback is not proven");
			depth_seen |= SD_DEP_C_IDENT;
			if (ok) depth_pass |= SD_DEP_C_IDENT; else failures++;
			goto post_row;
		}
		if (strcmp(p->role, "control-depth-mismatch") == 0) {
			/* Colour identical, exported depth differs by a known
			 * constant (+0.125 of the unit range = 2097152 Z24 units):
			 * must judge mismatch on z ALONE, and the measured delta
			 * must be that arithmetic one within 30%, which is what
			 * pins the zeta word's Z24-high layout rather than
			 * assuming it. */
			int ok = strcmp(r.status, "mismatch") == 0 && r.out_depth &&
			         r.out_diff[0] == 0 && r.out_diff[SD_OUT_Z] > 0 &&
			         r.out_maxd[SD_OUT_Z] >= 1468006 && r.out_maxd[SD_OUT_Z] <= 2726297;
			printf("shader-differential: control-depth-mismatch: status %s, c0 diff %d, z diff %d max_delta %d Z24 (expect ~2097152): %s\n",
			       r.status, r.out_diff[0], r.out_diff[SD_OUT_Z], r.out_maxd[SD_OUT_Z],
			       ok ? "the judge sees a depth difference of the expected size" : "NOT AS EXPECTED - a wrong depth export could pass this rig unseen");
			depth_seen |= SD_DEP_C_MIS;
			if (ok) depth_pass |= SD_DEP_C_MIS; else failures++;
			goto post_row;
		}
		if (strcmp(p->role, "control-depth-blind") == 0) {
			/* An exporter that writes the interpolated Z back, against
			 * a container declaring no depth at all: identical, with
			 * depth judged on the exporter's flag alone.  Proves depth
			 * judgement is not merely 'declared differs'. */
			int ok = strcmp(r.status, "identical") == 0 && r.out_depth &&
			         (r.depth_flag_a != r.depth_flag_b);
			printf("shader-differential: control-depth-blind: status %s, depth judged %d, depthReplace a=%d b=%d, z diff %d: %s\n",
			       r.status, r.out_depth, r.depth_flag_a, r.depth_flag_b, r.out_diff[SD_OUT_Z],
			       ok ? "an unchanged depth is not called different" : "NOT AS EXPECTED - depth judgement would flag exports that change nothing");
			depth_seen |= SD_DEP_C_BLIND;
			if (ok) depth_pass |= SD_DEP_C_BLIND; else failures++;
			goto post_row;
		}
		if (strcmp(p->role, "control-depthonly-identical") == 0) {
			/* A container whose ONLY output is depth, twice: identical
			 * with NO colour judged, depth judged, and every pixel drawn
			 * on the zeta surface. */
			int ok = strcmp(r.status, "identical") == 0 && r.out_mask == 0 &&
			         r.out_depth && r.painted_a == RT_W * RT_H;
			printf("shader-differential: control-depthonly-identical: status %s, judged 0x%x depth %d painted %d: %s\n",
			       r.status, r.out_mask, r.out_depth, r.painted_a,
			       ok ? "a depth-only program is judged on z alone" : "NOT AS EXPECTED - a depth-only program cannot get a verdict");
			depth_seen |= SD_DEP_C_ONLY_ID;
			if (ok) depth_pass |= SD_DEP_C_ONLY_ID; else failures++;
			goto post_row;
		}
		if (strcmp(p->role, "control-depthonly-mismatch") == 0) {
			/* Depth-only pair whose exported depths differ by +0.125:
			 * mismatch on z alone, every pixel, the arithmetic Z24 delta,
			 * and no colour delta at all. */
			int ok = strcmp(r.status, "mismatch") == 0 && r.out_mask == 0 && r.out_depth &&
			         r.out_diff[SD_OUT_Z] == RT_W * RT_H && r.max_delta == 0 &&
			         r.out_maxd[SD_OUT_Z] >= 1468006 && r.out_maxd[SD_OUT_Z] <= 2726297;
			printf("shader-differential: control-depthonly-mismatch: status %s, judged 0x%x, z diff %d max_delta %d Z24 (expect 4096 px, ~2097152), colour max_delta %d: %s\n",
			       r.status, r.out_mask, r.out_diff[SD_OUT_Z], r.out_maxd[SD_OUT_Z], r.max_delta,
			       ok ? "the judge sees a depth-only difference" : "NOT AS EXPECTED - a wrong depth-only export could pass this rig unseen");
			depth_seen |= SD_DEP_C_ONLY_MIS;
			if (ok) depth_pass |= SD_DEP_C_ONLY_MIS; else failures++;
			goto post_row;
		}

		if (binder_group(p->role)>=0) {
			if (binder_control_result(p,&r)<0) failures++;
			printf("shader-differential: binder gate ready=0x%x failed=0x%x after %s\n",
			       binder_ready(),g_binder_failed,p->name);
			goto post_row;
		}

		if (strcmp(p->role, "control-texture") == 0) {
			/* Sampled-vs-arithmetic twin: identical iff the procedural
			 * texture is bound where the container's sampler says and
			 * sampled nearest, texel-aligned.  Gates sampler-declaring
			 * rows only; its failure counts even with none present. */
			if (strcmp(r.status, "identical") != 0) {
				printf("shader-differential: control-texture judged '%s' - texture binding is not working; sampler-declaring pairs will not be judged\n",
				       r.status);
				textures_ok = 0;
				failures++;
			}
			goto post_row;
		}

		if (strcmp(p->role, "control-auto") == 0) {
			/* Synthesised-vs-baked twin: identical iff the guest's
			 * auto_value and the stager's Auto-Value agree AND the
			 * patch path applies them.  Gates auto rows only; its
			 * failure counts even with none present. */
			if (strcmp(r.status, "identical") != 0) {
				printf("shader-differential: control-auto judged '%s' - synthesised uniforms disagree with the host's; auto rows will not be judged\n",
				       r.status);
				autos_ok = 0;
				failures++;
			}
			goto post_row;
		}

		if (strcmp(p->role, "control-uniform") == 0) {
			/* Uniform-vs-baked twin: identical iff application works.
			 * Not a probe (it gates) and not a standing control (it
			 * invalidates only uniform-dependent rows).  Its failure
			 * COUNTS AS A FAILURE even when no dependent rows exist:
			 * a run with a red control must not read green. */
			if (strcmp(r.status, "identical") != 0) {
				printf("shader-differential: control-uniform judged '%s' — uniform application is not working; uniform-dependent pairs will not be judged\n",
				       r.status);
				uniforms_ok = 0;
				failures++;
			}
			goto post_row;
		}

		if (i == 0) {
			/* control-identical must judge identical. */
			if (strcmp(r.status, "identical") != 0) {
				printf("shader-differential: control-identical judged '%s' — a byte-copied pair must be identical; the rig is not valid\n",
				       r.status);
				controls_ok = 0;
			}
		} else if (i == 1) {
			/* control-mismatch must judge mismatch: the comparator
			 * must SEE the deliberate difference before any real
			 * pair is trusted. */
			if (strcmp(r.status, "mismatch") != 0) {
				printf("shader-differential: control-mismatch judged '%s' — the comparator did not see a deliberate difference; the rig is not valid\n",
				       r.status);
				controls_ok = 0;
			}
			if (!controls_ok) {
				printf("shader-differential: %d remaining pairs NOT judged\nSHADER_DIFF_INVALID\n",
				       g_npairs - 2);
				cellGcmSetWaitFlip(ctx);
				cellGcmFinish(ctx, 1);
				return 2;
			}
		} else if (strcmp(p->role, "probe") == 0) {
			/* Probe rows measure; they never gate. */
		} else if (strncmp(r.status, "unstable", 8) == 0) {
			/* Output varied between draws on one side: a statement
			 * about the shader (uninitialised state), counted on its
			 * own line so it is never mistaken for an emulator stall
			 * or a plain mismatch. */
			unstable++;
		} else if (strcmp(r.status, "vacuous") == 0) {
			/* Neither side painted: no verdict about the compiler was
			 * reached.  Counted on its own line, loudly, and never as
			 * identical.  A control that comes out vacuous has already
			 * failed its own check above (it is not identical). */
			vacuous++;
		} else if (strcmp(r.status, "discard-blind") == 0) {
			/* Both sides painted everything under a KIL: the discard
			 * was never exercised, so the row is neither a pass nor a
			 * compiler finding.  Own line, never identical.  On a
			 * sweep row (blind-ok) that is inventory; on a curated row
			 * it is a regression of the list from discriminating to
			 * blind and fails the run by name. */
			blind++;
			if (!p->blind_ok) {
				printf("shader-differential: curated row %s read discard-blind - its KIL never fired under the rig's inputs; a curated row must be identical AND discriminating\n",
				       p->name);
				failures++;
			}
		} else if (strncmp(r.status, "sampler-unsupported", 19) == 0 ||
		           strncmp(r.status, "uniform-unsupported", 19) == 0 ||
		           strcmp(r.status, "uniforms-differ") == 0 ||
		           strcmp(r.status, "uniforms-unlisted") == 0) {
			/* A pair the RIG cannot bind is a rig limit, not a
			 * compiler finding: counted on its own line so a corpus
			 * sweep reports "not judged" rather than "failed" for it.
			 * Every other non-identical status on a gated row - a
			 * mismatch, a load failure, an unvalidated sampler - still
			 * fails the run. */
			unsupported++;
		} else {
			if (strcmp(r.status, "identical") != 0)
				failures++;
		}

	post_row:
		/* Poison check after EVERY row that drew, the three non-standing
		 * controls included (they reach here by goto; review finding: a
		 * control that poisons must be blamed itself, not the next row).
		 * Rows withheld without drawing - uniforms-invalid, auto-invalid,
		 * textures-invalid - cannot have poisoned anything and skip it.
		 * Rows 0..1 are validated by their own verdicts. */
		if (i > 1 && !canary_paints(ctx, canary, rt_a_off, rt_depth_off,
		                            rt_pitch, save_a)) {
			printf("shader-differential: RSX state poisoned after row %d (%s, role %s): a constant-colour canary draw painted nothing, so no later verdict would mean anything; %d rows not judged\nSHADER_DIFF_INVALID\n",
			       i, p->name, p->role, g_npairs - 1 - i);
			free(canary);
			cellGcmSetWaitFlip(ctx);
			cellGcmFinish(ctx, 1);
			return 2;
		}
#ifdef SD_SABOTAGE_TEXTURE
		/* Sabotage build only: scribble over image 6 after row 3 so the
		 * integrity canary below is seen to fire once, on purpose. */
		if (i == 3) {
			volatile u32 *px = (volatile u32 *)g_tex_perm_base[6];
			for (u32 k = 0; k < 12; k++)
				px[4 * TEX_W + k] = 0x9e011700u;
		}
#endif
		/* Texture-integrity check after every row that drew: the images
		 * every later sampler reads must still hold their texels.  The
		 * lifetime bug this guards against (images created inside a row
		 * above the bump heap's watermark, overwritten by the next row's
		 * ucode) produced 2..13-pixel mismatches and a "reference
		 * alternates pixel to pixel" band that were reported as compiler
		 * findings (per-sampler-pixel-discrimination, retracted). */
		if (i > 1) {
			int bad = textures_intact();
			if (bad >= 0) {
				printf("shader-differential: texture image %d (%s) no longer holds its texels after row %d (%s, role %s): every later sampled verdict would be against a corrupted input; %d rows not judged\nSHADER_DIFF_INVALID\n",
				       bad, k_tex_perm[bad], i, p->name, p->role, g_npairs - 1 - i);
				free(canary);
				cellGcmSetWaitFlip(ctx);
				cellGcmFinish(ctx, 1);
				return 2;
			}
		}
	}
	free(canary);

	int corpus = g_npairs - 2;
	printf("shader-differential: controls valid, %d judged pairs, %d gate failures, %d uniform-dependent pairs skipped, %d sampler-dependent pairs skipped, %d pairs the binder could not serve, %d vacuous pairs (neither side painted), %d discard-blind pairs (a KIL that never fired: no verdict on the kill), %d path-pair rows unjudged, %d unstable pairs (a side never repeated a frame), %d vp rows withheld behind a red VP control, %d rows withheld behind a red MRT/depth control\n",
	       corpus - uniforms_skipped - textures_skipped - unsupported - vacuous - blind - unjudged - unstable - vp_skipped - outputs_skipped,
	       failures, uniforms_skipped, textures_skipped, unsupported, vacuous, blind, unjudged, unstable, vp_skipped, outputs_skipped);
	/* What makes a red uniform control fail the run is the control's
	 * own failures++ in its branch above — by the time rows are
	 * skipped, failures is already nonzero.  No second guard here:
	 * a line that re-failed on uniforms_skipped would be a no-op
	 * that READS as the load-bearing check (review finding). */
	printf("%s\n", failures == 0 ? "SHADER_DIFF_OK" : "SHADER_DIFF_FAIL");

	cellGcmSetWaitFlip(ctx);
	cellGcmFinish(ctx, 1);
	return failures == 0 ? 0 : 1;
}
