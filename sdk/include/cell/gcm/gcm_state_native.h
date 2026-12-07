/* <cell/gcm/gcm_state_native.h> — shared NV40 state natives.
 * Single writer for the logic-op, depth, blend, dither, stencil, and
 * raster-state emitter pairs; each safe/unsafe pair owns one method
 * (or method sequence) so callers can no longer emit stale words.
 *
 * SAFE natives reserve via ps3tc_gcm_reserve (shared ring-full / callback
 * path, same as gcm_tex_bridge.h).  When (current + count) exceeds end and
 * no callback is registered, the reservation is refused: the native emits
 * nothing and current is left unchanged, so the safe path never writes past
 * the ring.  If a callback is present it may relocate current/end and report
 * success (resume the write) or refuse (no write).  UNSAFE natives
 * plain-write, no buffer check, no callback.
 *
 * Needs CellGcmContextData in scope (from <cell/gcm.h>, or a local
 * typedef in commands.c). */
#ifndef PS3TC_CELL_GCM_STATE_NATIVE_H
#define PS3TC_CELL_GCM_STATE_NATIVE_H

#include <rsx/nv40.h>
#include <cell/gcm/gcm_cg_bridge.h>

#ifdef __cplusplus
extern "C" {
#endif

/* safe: ring-full reserved via the shared helper. */
static inline void ps3tc_gcm_state_logic_op(CellGcmContextData *ctx, uint32_t op)
{
    uint32_t *w = ps3tc_gcm_reserve(ctx, 2);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_COLOR_LOGIC_OP, 1);
    *w    = op;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe: plain writes, no buffer check. */
static inline void ps3tc_gcm_state_logic_op_unsafe(CellGcmContextData *ctx, uint32_t op)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_COLOR_LOGIC_OP, 1);
    ctx->current[1] = op;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe */
static inline void ps3tc_gcm_state_logic_op_enable(CellGcmContextData *ctx, uint32_t enable)
{
    uint32_t *w = ps3tc_gcm_reserve(ctx, 2);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_COLOR_LOGIC_OP_ENABLE, 1);
    *w    = enable;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_logic_op_enable_unsafe(CellGcmContextData *ctx, uint32_t enable)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_COLOR_LOGIC_OP_ENABLE, 1);
    ctx->current[1] = enable;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* ================================================================== *
 * Depth group — NV40TCL_DEPTH_* and NV40TCL_DEPTH_BOUNDS_*.
 * Each emitter carries a single method header + data words.
 * SetDepthMask maps to depth_write_enable (== rsxSetDepthWriteEnable).
 * depth_bounds carries the zMin/zMax float BIT PATTERNS (IEEE bits),
 * not values; both data words are written under DEPTH_BOUNDS_MIN with
 * count=2 so the auto-increment lands zMax at DEPTH_BOUNDS_MAX.
 * =================================================================== */

/* safe */
static inline void ps3tc_gcm_state_depth_func(CellGcmContextData *ctx, uint32_t func)
{
    uint32_t *w = ps3tc_gcm_reserve(ctx, 2);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_DEPTH_FUNC, 1);
    *w    = func;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_depth_func_unsafe(CellGcmContextData *ctx, uint32_t func)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_DEPTH_FUNC, 1);
    ctx->current[1] = func;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe */
static inline void ps3tc_gcm_state_depth_test_enable(CellGcmContextData *ctx, uint32_t enable)
{
    uint32_t *w = ps3tc_gcm_reserve(ctx, 2);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_DEPTH_TEST_ENABLE, 1);
    *w    = enable;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_depth_test_enable_unsafe(CellGcmContextData *ctx, uint32_t enable)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_DEPTH_TEST_ENABLE, 1);
    ctx->current[1] = enable;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe — the native behind both cellGcmSetDepthMask and rsxSetDepthWriteEnable. */
static inline void ps3tc_gcm_state_depth_write_enable(CellGcmContextData *ctx, uint32_t enable)
{
    uint32_t *w = ps3tc_gcm_reserve(ctx, 2);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_DEPTH_WRITE_ENABLE, 1);
    *w    = enable;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_depth_write_enable_unsafe(CellGcmContextData *ctx, uint32_t enable)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_DEPTH_WRITE_ENABLE, 1);
    ctx->current[1] = enable;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe */
static inline void ps3tc_gcm_state_depth_bounds_test_enable(CellGcmContextData *ctx, uint32_t enable)
{
    uint32_t *w = ps3tc_gcm_reserve(ctx, 2);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_DEPTH_BOUNDS_TEST_ENABLE, 1);
    *w    = enable;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_depth_bounds_test_enable_unsafe(CellGcmContextData *ctx, uint32_t enable)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_DEPTH_BOUNDS_TEST_ENABLE, 1);
    ctx->current[1] = enable;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe — 3 words; zMin/zMax written as IEEE-32 bit patterns. */
static inline void ps3tc_gcm_state_depth_bounds(CellGcmContextData *ctx, f32 zMin, f32 zMax)
{
    ieee32 a, b;
    a.f = zMin; b.f = zMax;
    uint32_t *w = ps3tc_gcm_reserve(ctx, 3);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_DEPTH_BOUNDS_MIN, 2);
    *w++ = a.u;
    *w   = b.u;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 3);
}

/* unsafe — 3 words; IEEE-32 bit patterns, no buffer check. */
static inline void ps3tc_gcm_state_depth_bounds_unsafe(CellGcmContextData *ctx, f32 zMin, f32 zMax)
{
    ieee32 a, b;
    a.f = zMin; b.f = zMax;
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_DEPTH_BOUNDS_MIN, 2);
    ctx->current[1] = a.u;
    ctx->current[2] = b.u;
    ctx->current   += 3;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 3, 3);
}

/* ================================================================== *
 * Fog group: single-value mode + float pair.
 * ================================================================== */

/* safe — fog_mode (FOG_MODE 0x8cc, count=1, 2 words). */
static inline void ps3tc_gcm_state_fog_mode(CellGcmContextData *ctx, uint32_t mode)
{
    uint32_t *w = ps3tc_gcm_reserve(ctx, 2);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_FOG_MODE, 1);
    *w    = mode;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_fog_mode_unsafe(CellGcmContextData *ctx, uint32_t mode)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_FOG_MODE, 1);
    ctx->current[1] = mode;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe — fog_params (FOG_EQUATION_CONSTANT 0x8d0, count=2, 3 words).
 * p0/p1 are written as IEEE-32 bit patterns (same pattern as depth_bounds). */
static inline void ps3tc_gcm_state_fog_params(CellGcmContextData *ctx, f32 p0, f32 p1)
{
    ieee32 a, b;
    a.f = p0; b.f = p1;
    uint32_t *w = ps3tc_gcm_reserve(ctx, 3);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_FOG_EQUATION_CONSTANT, 2);
    *w++ = a.u;
    *w   = b.u;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 3);
}

/* unsafe */
static inline void ps3tc_gcm_state_fog_params_unsafe(CellGcmContextData *ctx, f32 p0, f32 p1)
{
    ieee32 a, b;
    a.f = p0; b.f = p1;
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_FOG_EQUATION_CONSTANT, 2);
    ctx->current[1] = a.u;
    ctx->current[2] = b.u;
    ctx->current   += 3;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 3, 3);
}

/* ================================================================== *
 * Anti-aliasing / clip / FP / zminmax / freq-divider group.
 * ================================================================== */

/* safe — anti_aliasing_control (ANTI_ALIASING_CONTROL 0x1d7c, count=1, 2 words).
 * Packing: enable bits 0-3, alphaToCoverage bits 4-7, alphaToOne bits 8-15,
 * sampleMask bits 16-31 (identical to the pre-patch rsx* body). */
static inline void ps3tc_gcm_state_anti_aliasing_control(CellGcmContextData *ctx,
    uint32_t enable, uint32_t alpha_to_coverage, uint32_t alpha_to_one, uint32_t sample_mask)
{
    uint32_t val = ((sample_mask << 16) | (alpha_to_one << 8) | (alpha_to_coverage << 4) | enable);
    uint32_t *w = ps3tc_gcm_reserve(ctx, 2);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_ANTI_ALIASING_CONTROL, 1);
    *w    = val;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_anti_aliasing_control_unsafe(CellGcmContextData *ctx,
    uint32_t enable, uint32_t alpha_to_coverage, uint32_t alpha_to_one, uint32_t sample_mask)
{
    uint32_t val = ((sample_mask << 16) | (alpha_to_one << 8) | (alpha_to_coverage << 4) | enable);
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_ANTI_ALIASING_CONTROL, 1);
    ctx->current[1] = val;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe — user_clip_plane_control (CLIP_PLANE_ENABLE 0x1478, count=1, 2 words).
 * Each plane is a 4-bit enable, packed: plane0 bits 0-3 ... plane5 bits 20-23. */
static inline void ps3tc_gcm_state_user_clip_plane_control(CellGcmContextData *ctx,
    uint32_t p0, uint32_t p1, uint32_t p2, uint32_t p3, uint32_t p4, uint32_t p5)
{
    uint32_t val = ((p5 << 20) | (p4 << 16) | (p3 << 12) | (p2 << 8) | (p1 << 4) | p0);
    uint32_t *w = ps3tc_gcm_reserve(ctx, 2);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_CLIP_PLANE_ENABLE, 1);
    *w    = val;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_user_clip_plane_control_unsafe(CellGcmContextData *ctx,
    uint32_t p0, uint32_t p1, uint32_t p2, uint32_t p3, uint32_t p4, uint32_t p5)
{
    uint32_t val = ((p5 << 20) | (p4 << 16) | (p3 << 12) | (p2 << 8) | (p1 << 4) | p0);
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_CLIP_PLANE_ENABLE, 1);
    ctx->current[1] = val;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe — fragment_program_gamma_enable (FP_PACKER 0x1fec, count=1, 2 words). */
static inline void ps3tc_gcm_state_fragment_program_gamma_enable(CellGcmContextData *ctx,
                                                                  uint32_t enable)
{
    uint32_t *w = ps3tc_gcm_reserve(ctx, 2);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_FP_PACKER, 1);
    *w    = enable;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_fragment_program_gamma_enable_unsafe(CellGcmContextData *ctx,
                                                                         uint32_t enable)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_FP_PACKER, 1);
    ctx->current[1] = enable;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe — zminmax_control (DEPTH_CONTROL 0x1d78, count=1, 2 words).
 * Packing: cullNearFar bits 0-3, zClampEnable bits 4-7, cullIgnoreW bits 8-11. */
static inline void ps3tc_gcm_state_zminmax_control(CellGcmContextData *ctx,
                                                   uint32_t cull_near_far,
                                                   uint32_t zclamp_enable,
                                                   uint32_t cull_ignore_w)
{
    uint32_t val = (cull_near_far | (zclamp_enable << 4) | (cull_ignore_w << 8));
    uint32_t *w = ps3tc_gcm_reserve(ctx, 2);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_DEPTH_CONTROL, 1);
    *w    = val;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_zminmax_control_unsafe(CellGcmContextData *ctx,
                                                           uint32_t cull_near_far,
                                                           uint32_t zclamp_enable,
                                                           uint32_t cull_ignore_w)
{
    uint32_t val = (cull_near_far | (zclamp_enable << 4) | (cull_ignore_w << 8));
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_DEPTH_CONTROL, 1);
    ctx->current[1] = val;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe — render_enable (RENDER_ENABLE 0x1e98).
 * Two shapes inherited from the pre-patch rsx* body (commands_impl.h:493-510):
 *   mode == GCM_CONDITIONAL: 4 words  [NOP, 0, RENDER_ENABLE, 0x2000000|offset]
 *   otherwise:                 2 words [RENDER_ENABLE, 0x1000000]
 * offset = 0x10 * index.  The reservation count differs (4 vs 2) per branch —
 * the safe native must reserve for the shape it takes.
 *
 * GCM_CONDITIONAL is the PPU enum (value 2, rsx/gcm_sys.h:681). We include
 * it here so the native stays self-contained; the forwarder's caller-facing
 * name is `enable` but the wire semantics is the `mode` selector. */
#ifndef PS3TC_GCM_RENDER_CONDITIONAL
#  define PS3TC_GCM_RENDER_CONDITIONAL 2u /* == GCM_CONDITIONAL, rsx/gcm_sys.h */
#endif
static inline void ps3tc_gcm_state_render_enable(CellGcmContextData *ctx,
                                                  uint8_t mode, uint32_t index)
{
    uint32_t offset = 0x10u * index;
    if (mode == PS3TC_GCM_RENDER_CONDITIONAL)
    {
        uint32_t *w = ps3tc_gcm_reserve(ctx, 4);
        if (!w) return;
        PS3TC_GCM_DEBUG_KEEP(w);
        *w++ = PS3TC_GCM_METHOD(NV40TCL_NOP, 1);
        *w++ = 0;
        *w++ = PS3TC_GCM_METHOD(NV40TCL_RENDER_ENABLE, 1);
        *w   = (0x2000000u | offset);
        PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 4);
    }
    else
    {
        uint32_t *w = ps3tc_gcm_reserve(ctx, 2);
        if (!w) return;
        PS3TC_GCM_DEBUG_KEEP(w);
        *w++ = PS3TC_GCM_METHOD(NV40TCL_RENDER_ENABLE, 1);
        *w   = 0x1000000u;
        PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
    }
}

/* unsafe — both branches written plainly. */
static inline void ps3tc_gcm_state_render_enable_unsafe(CellGcmContextData *ctx,
                                                         uint8_t mode, uint32_t index)
{
    uint32_t offset = 0x10u * index;
    if (mode == PS3TC_GCM_RENDER_CONDITIONAL)
    {
        ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_NOP, 1);
        ctx->current[1] = 0;
        ctx->current[2] = PS3TC_GCM_METHOD(NV40TCL_RENDER_ENABLE, 1);
        ctx->current[3] = (0x2000000u | offset);
        ctx->current   += 4;
        PS3TC_GCM_DEBUG_PACKET(ctx->current - 4, 4);
    }
    else
    {
        ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_RENDER_ENABLE, 1);
        ctx->current[1] = 0x1000000u;
        ctx->current   += 2;
        PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
    }
}

/* safe — frequency_divider_operation (DIVIDER_FREQUENCY_OP 0x1fc0, count=1, 2 words).
 * op is a u16; the wire word is the value in the low 16 bits. */
static inline void ps3tc_gcm_state_frequency_divider_operation(CellGcmContextData *ctx,
                                                                uint16_t op)
{
    uint32_t *w = ps3tc_gcm_reserve(ctx, 2);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_DIVIDER_FREQUENCY_OP, 1);
    *w   = (uint32_t)op;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_frequency_divider_operation_unsafe(CellGcmContextData *ctx,
                                                                       uint16_t op)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_DIVIDER_FREQUENCY_OP, 1);
    ctx->current[1] = (uint32_t)op;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* ================================================================== *
 * Blend / dither group — NV40TCL_BLEND_* and NV40TCL_DITHER_ENABLE.
 *   blend_func      (0x314) 3 words: (sfalpha<<16) | sfcolor, (dfalpha<<16) | dfcolor
 *   blend_equation  (0x320) 2 words: (alpha<<16) | color
 *   blend_color     (0x31c / 0x37c) 4 words: TWO method packets
 *                            BLEND_COLOR -> color0, BLEND_COLOR2 -> color1
 *   blend_enable    (0x310) 2 words
 *   dither_enable   (0x300) 2 words
 * =================================================================== */

/* safe */
static inline void ps3tc_gcm_state_blend_enable(CellGcmContextData *ctx, uint32_t enable)
{
    uint32_t *w = ps3tc_gcm_reserve(ctx, 2);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_BLEND_ENABLE, 1);
    *w    = enable;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_blend_enable_unsafe(CellGcmContextData *ctx, uint32_t enable)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_BLEND_ENABLE, 1);
    ctx->current[1] = enable;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe — 3 words; two 16-bit values each packed low/high. */
static inline void ps3tc_gcm_state_blend_func(CellGcmContextData *ctx,
                                              uint16_t sfcolor, uint16_t dfcolor,
                                              uint16_t sfalpha, uint16_t dfalpha)
{
    uint32_t *w = ps3tc_gcm_reserve(ctx, 3);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_BLEND_FUNC_SRC, 2);
    *w++ = ((uint32_t)sfalpha << 16) | (uint32_t)sfcolor;
    *w   = ((uint32_t)dfalpha << 16) | (uint32_t)dfcolor;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 3);
}

/* unsafe */
static inline void ps3tc_gcm_state_blend_func_unsafe(CellGcmContextData *ctx,
                                                     uint16_t sfcolor, uint16_t dfcolor,
                                                     uint16_t sfalpha, uint16_t dfalpha)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_BLEND_FUNC_SRC, 2);
    ctx->current[1] = ((uint32_t)sfalpha << 16) | (uint32_t)sfcolor;
    ctx->current[2] = ((uint32_t)dfalpha << 16) | (uint32_t)dfcolor;
    ctx->current   += 3;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 3, 3);
}

/* safe — 2 words; (alpha<<16) | color packed into one word. */
static inline void ps3tc_gcm_state_blend_equation(CellGcmContextData *ctx,
                                                  uint16_t color, uint16_t alpha)
{
    uint32_t *w = ps3tc_gcm_reserve(ctx, 2);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_BLEND_EQUATION, 1);
    *w    = ((uint32_t)alpha << 16) | (uint32_t)color;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_blend_equation_unsafe(CellGcmContextData *ctx,
                                                         uint16_t color, uint16_t alpha)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_BLEND_EQUATION, 1);
    ctx->current[1] = ((uint32_t)alpha << 16) | (uint32_t)color;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe — 4 words; TWO method packets: BLEND_COLOR -> color0, BLEND_COLOR2 -> color1. */
static inline void ps3tc_gcm_state_blend_color(CellGcmContextData *ctx,
                                               uint32_t color0, uint32_t color1)
{
    uint32_t *w = ps3tc_gcm_reserve(ctx, 4);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_BLEND_COLOR, 1);
    *w++ = color0;
    *w++ = PS3TC_GCM_METHOD(NV40TCL_BLEND_COLOR2, 1);
    *w   = color1;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 4);
}

/* unsafe */
static inline void ps3tc_gcm_state_blend_color_unsafe(CellGcmContextData *ctx,
                                                      uint32_t color0, uint32_t color1)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_BLEND_COLOR, 1);
    ctx->current[1] = color0;
    ctx->current[2] = PS3TC_GCM_METHOD(NV40TCL_BLEND_COLOR2, 1);
    ctx->current[3] = color1;
    ctx->current   += 4;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 4, 4);
}

/* safe */
static inline void ps3tc_gcm_state_dither_enable(CellGcmContextData *ctx, uint32_t enable)
{
    uint32_t *w = ps3tc_gcm_reserve(ctx, 2);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_DITHER_ENABLE, 1);
    *w    = enable;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_dither_enable_unsafe(CellGcmContextData *ctx, uint32_t enable)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_DITHER_ENABLE, 1);
    ctx->current[1] = enable;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* ================================================================== *
 * Stencil group — NV40TCL_STENCIL_{BACK,FRONT}_*.
 * Register names follow rsx/nv40.h; the mapping is unchanged from the
 * pre-patch rsx* bodies (SetStencil* -> STENCIL_BACK_*,
 * SetBackStencil* -> STENCIL_FRONT_*).
 * All three "Func"/"Op" functions carry count=3 (3 consecutive methods
 * under one header).  The two Enable functions and Mask are count=1.
 * =================================================================== */

/* safe — stencil_test_enable (STENCIL_BACK_ENABLE, 0x328) */
static inline void ps3tc_gcm_state_stencil_test_enable(CellGcmContextData *ctx, uint32_t enable)
{
    uint32_t *w = ps3tc_gcm_reserve(ctx, 2);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_STENCIL_BACK_ENABLE, 1);
    *w    = enable;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_stencil_test_enable_unsafe(CellGcmContextData *ctx, uint32_t enable)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_STENCIL_BACK_ENABLE, 1);
    ctx->current[1] = enable;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe — two_sided_stencil_test_enable (STENCIL_FRONT_ENABLE, 0x348) */
static inline void ps3tc_gcm_state_two_sided_stencil_test_enable(CellGcmContextData *ctx, uint32_t enable)
{
    uint32_t *w = ps3tc_gcm_reserve(ctx, 2);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_STENCIL_FRONT_ENABLE, 1);
    *w    = enable;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_two_sided_stencil_test_enable_unsafe(CellGcmContextData *ctx, uint32_t enable)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_STENCIL_FRONT_ENABLE, 1);
    ctx->current[1] = enable;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe — stencil_func (STENCIL_BACK_FUNC_FUNC, 0x330, count=3, 4 words) */
static inline void ps3tc_gcm_state_stencil_func(CellGcmContextData *ctx,
                                                 uint32_t func, uint32_t ref, uint32_t mask)
{
    uint32_t *w = ps3tc_gcm_reserve(ctx, 4);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_STENCIL_BACK_FUNC_FUNC, 3);
    *w++ = func;
    *w++ = ref;
    *w   = mask;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 4);
}

/* unsafe */
static inline void ps3tc_gcm_state_stencil_func_unsafe(CellGcmContextData *ctx,
                                                        uint32_t func, uint32_t ref, uint32_t mask)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_STENCIL_BACK_FUNC_FUNC, 3);
    ctx->current[1] = func;
    ctx->current[2] = ref;
    ctx->current[3] = mask;
    ctx->current   += 4;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 4, 4);
}

/* safe — stencil_mask (STENCIL_BACK_MASK, 0x32c) */
static inline void ps3tc_gcm_state_stencil_mask(CellGcmContextData *ctx, uint32_t mask)
{
    uint32_t *w = ps3tc_gcm_reserve(ctx, 2);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_STENCIL_BACK_MASK, 1);
    *w    = mask;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_stencil_mask_unsafe(CellGcmContextData *ctx, uint32_t mask)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_STENCIL_BACK_MASK, 1);
    ctx->current[1] = mask;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe — stencil_op (STENCIL_BACK_OP_FAIL, 0x33c, count=3, 4 words) */
static inline void ps3tc_gcm_state_stencil_op(CellGcmContextData *ctx,
                                               uint32_t fail, uint32_t zfail, uint32_t zpass)
{
    uint32_t *w = ps3tc_gcm_reserve(ctx, 4);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_STENCIL_BACK_OP_FAIL, 3);
    *w++ = fail;
    *w++ = zfail;
    *w   = zpass;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 4);
}

/* unsafe */
static inline void ps3tc_gcm_state_stencil_op_unsafe(CellGcmContextData *ctx,
                                                      uint32_t fail, uint32_t zfail, uint32_t zpass)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_STENCIL_BACK_OP_FAIL, 3);
    ctx->current[1] = fail;
    ctx->current[2] = zfail;
    ctx->current[3] = zpass;
    ctx->current   += 4;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 4, 4);
}

/* safe — back_stencil_func (STENCIL_FRONT_FUNC_FUNC, 0x350, count=3, 4 words) */
static inline void ps3tc_gcm_state_back_stencil_func(CellGcmContextData *ctx,
                                                       uint32_t func, uint32_t ref, uint32_t mask)
{
    uint32_t *w = ps3tc_gcm_reserve(ctx, 4);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_STENCIL_FRONT_FUNC_FUNC, 3);
    *w++ = func;
    *w++ = ref;
    *w   = mask;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 4);
}

/* unsafe */
static inline void ps3tc_gcm_state_back_stencil_func_unsafe(CellGcmContextData *ctx,
                                                              uint32_t func, uint32_t ref, uint32_t mask)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_STENCIL_FRONT_FUNC_FUNC, 3);
    ctx->current[1] = func;
    ctx->current[2] = ref;
    ctx->current[3] = mask;
    ctx->current   += 4;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 4, 4);
}

/* safe — back_stencil_mask (STENCIL_FRONT_MASK, 0x34c) */
static inline void ps3tc_gcm_state_back_stencil_mask(CellGcmContextData *ctx, uint32_t mask)
{
    uint32_t *w = ps3tc_gcm_reserve(ctx, 2);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_STENCIL_FRONT_MASK, 1);
    *w    = mask;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_back_stencil_mask_unsafe(CellGcmContextData *ctx, uint32_t mask)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_STENCIL_FRONT_MASK, 1);
    ctx->current[1] = mask;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe — back_stencil_op (STENCIL_FRONT_OP_FAIL, 0x35c, count=3, 4 words) */
static inline void ps3tc_gcm_state_back_stencil_op(CellGcmContextData *ctx,
                                                     uint32_t fail, uint32_t zfail, uint32_t zpass)
{
    uint32_t *w = ps3tc_gcm_reserve(ctx, 4);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_STENCIL_FRONT_OP_FAIL, 3);
    *w++ = fail;
    *w++ = zfail;
    *w   = zpass;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 4);
}

/* unsafe */
static inline void ps3tc_gcm_state_back_stencil_op_unsafe(CellGcmContextData *ctx,
                                                            uint32_t fail, uint32_t zfail, uint32_t zpass)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_STENCIL_FRONT_OP_FAIL, 3);
    ctx->current[1] = fail;
    ctx->current[2] = zfail;
    ctx->current[3] = zpass;
    ctx->current   += 4;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 4, 4);
}

/* ================================================================== *
 * Raster state group — color mask, shade model, cull/front-face,
 * polygon mode, polygon offset, antialias, alpha test.
 * All args are written verbatim (no clamping or translation in the
 * pre-patch rsx* bodies; this is preserved exactly here).
 * =================================================================== */

/* safe — color_mask (COLOR_MASK 0x324) */
static inline void ps3tc_gcm_state_color_mask(CellGcmContextData *ctx, uint32_t mask)
{
    uint32_t *w = ps3tc_gcm_reserve(ctx, 2);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_COLOR_MASK, 1);
    *w    = mask;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_color_mask_unsafe(CellGcmContextData *ctx, uint32_t mask)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_COLOR_MASK, 1);
    ctx->current[1] = mask;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe — color_mask_mrt (MRT_COLOR_MASK 0x370) */
static inline void ps3tc_gcm_state_color_mask_mrt(CellGcmContextData *ctx, uint32_t mask)
{
    uint32_t *w = ps3tc_gcm_reserve(ctx, 2);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_MRT_COLOR_MASK, 1);
    *w    = mask;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_color_mask_mrt_unsafe(CellGcmContextData *ctx, uint32_t mask)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_MRT_COLOR_MASK, 1);
    ctx->current[1] = mask;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe — shade_model (SHADE_MODEL 0x368).  Backs both cellGcmSetShadeModel
 * and cellGcmSetShadeMode (ABI alias, same value). */
static inline void ps3tc_gcm_state_shade_model(CellGcmContextData *ctx, uint32_t model)
{
    uint32_t *w = ps3tc_gcm_reserve(ctx, 2);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_SHADE_MODEL, 1);
    *w    = model;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_shade_model_unsafe(CellGcmContextData *ctx, uint32_t model)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_SHADE_MODEL, 1);
    ctx->current[1] = model;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe — cull_face_enable (CULL_FACE_ENABLE 0x183c) */
static inline void ps3tc_gcm_state_cull_face_enable(CellGcmContextData *ctx, uint32_t enable)
{
    uint32_t *w = ps3tc_gcm_reserve(ctx, 2);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_CULL_FACE_ENABLE, 1);
    *w    = enable;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_cull_face_enable_unsafe(CellGcmContextData *ctx, uint32_t enable)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_CULL_FACE_ENABLE, 1);
    ctx->current[1] = enable;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe — cull_face (CULL_FACE 0x1830).  Value written verbatim. */
static inline void ps3tc_gcm_state_cull_face(CellGcmContextData *ctx, uint32_t cull)
{
    uint32_t *w = ps3tc_gcm_reserve(ctx, 2);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_CULL_FACE, 1);
    *w    = cull;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_cull_face_unsafe(CellGcmContextData *ctx, uint32_t cull)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_CULL_FACE, 1);
    ctx->current[1] = cull;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe — front_face (FRONT_FACE 0x1834).  Value written verbatim. */
static inline void ps3tc_gcm_state_front_face(CellGcmContextData *ctx, uint32_t dir)
{
    uint32_t *w = ps3tc_gcm_reserve(ctx, 2);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_FRONT_FACE, 1);
    *w    = dir;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_front_face_unsafe(CellGcmContextData *ctx, uint32_t dir)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_FRONT_FACE, 1);
    ctx->current[1] = dir;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe — front_polygon_mode (POLYGON_MODE_FRONT 0x1828) */
static inline void ps3tc_gcm_state_front_polygon_mode(CellGcmContextData *ctx, uint32_t mode)
{
    uint32_t *w = ps3tc_gcm_reserve(ctx, 2);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_POLYGON_MODE_FRONT, 1);
    *w    = mode;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_front_polygon_mode_unsafe(CellGcmContextData *ctx, uint32_t mode)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_POLYGON_MODE_FRONT, 1);
    ctx->current[1] = mode;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe — back_polygon_mode (POLYGON_MODE_BACK 0x182c) */
static inline void ps3tc_gcm_state_back_polygon_mode(CellGcmContextData *ctx, uint32_t mode)
{
    uint32_t *w = ps3tc_gcm_reserve(ctx, 2);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_POLYGON_MODE_BACK, 1);
    *w    = mode;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_back_polygon_mode_unsafe(CellGcmContextData *ctx, uint32_t mode)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_POLYGON_MODE_BACK, 1);
    ctx->current[1] = mode;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe — polygon_offset_fill_enable (POLYGON_OFFSET_FILL_ENABLE 0xa68) */
static inline void ps3tc_gcm_state_polygon_offset_fill_enable(CellGcmContextData *ctx, uint32_t enable)
{
    uint32_t *w = ps3tc_gcm_reserve(ctx, 2);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_POLYGON_OFFSET_FILL_ENABLE, 1);
    *w    = enable;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_polygon_offset_fill_enable_unsafe(CellGcmContextData *ctx, uint32_t enable)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_POLYGON_OFFSET_FILL_ENABLE, 1);
    ctx->current[1] = enable;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe — line_smooth_enable (LINE_SMOOTH_ENABLE 0x3bc) */
static inline void ps3tc_gcm_state_line_smooth_enable(CellGcmContextData *ctx, uint32_t enable)
{
    uint32_t *w = ps3tc_gcm_reserve(ctx, 2);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_LINE_SMOOTH_ENABLE, 1);
    *w    = enable;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_line_smooth_enable_unsafe(CellGcmContextData *ctx, uint32_t enable)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_LINE_SMOOTH_ENABLE, 1);
    ctx->current[1] = enable;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe — polygon_smooth_enable (POLYGON_SMOOTH_ENABLE 0x1838)
 * (rsx name: rsxSetPolygonSmoothEnable; cell name: cellGcmSetPolySmoothEnable.) */
static inline void ps3tc_gcm_state_polygon_smooth_enable(CellGcmContextData *ctx, uint32_t enable)
{
    uint32_t *w = ps3tc_gcm_reserve(ctx, 2);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_POLYGON_SMOOTH_ENABLE, 1);
    *w    = enable;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_polygon_smooth_enable_unsafe(CellGcmContextData *ctx, uint32_t enable)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_POLYGON_SMOOTH_ENABLE, 1);
    ctx->current[1] = enable;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe — alpha_test_enable (ALPHA_TEST_ENABLE 0x304) */
static inline void ps3tc_gcm_state_alpha_test_enable(CellGcmContextData *ctx, uint32_t enable)
{
    uint32_t *w = ps3tc_gcm_reserve(ctx, 2);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_ALPHA_TEST_ENABLE, 1);
    *w    = enable;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_alpha_test_enable_unsafe(CellGcmContextData *ctx, uint32_t enable)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_ALPHA_TEST_ENABLE, 1);
    ctx->current[1] = enable;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe — alpha_func (ALPHA_TEST_FUNC 0x308, count=2, 3 words) */
static inline void ps3tc_gcm_state_alpha_func(CellGcmContextData *ctx,
                                               uint32_t func, uint32_t ref)
{
    uint32_t *w = ps3tc_gcm_reserve(ctx, 3);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_ALPHA_TEST_FUNC, 2);
    *w++ = func;
    *w   = ref;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 3);
}

/* unsafe */
static inline void ps3tc_gcm_state_alpha_func_unsafe(CellGcmContextData *ctx,
                                                      uint32_t func, uint32_t ref)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_ALPHA_TEST_FUNC, 2);
    ctx->current[1] = func;
    ctx->current[2] = ref;
    ctx->current   += 3;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 3, 3);
}

/* safe — polygon_offset (POLYGON_OFFSET_FACTOR 0xa78, count=2, 3 words).
 * factor/units are written as IEEE-32 bit patterns (same as depth_bounds). */
static inline void ps3tc_gcm_state_polygon_offset(CellGcmContextData *ctx,
                                                   f32 factor, f32 units)
{
    ieee32 a, b;
    a.f = factor; b.f = units;
    uint32_t *w = ps3tc_gcm_reserve(ctx, 3);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_POLYGON_OFFSET_FACTOR, 2);
    *w++ = a.u;
    *w   = b.u;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 3);
}

/* unsafe */
static inline void ps3tc_gcm_state_polygon_offset_unsafe(CellGcmContextData *ctx,
                                                          f32 factor, f32 units)
{
    ieee32 a, b;
    a.f = factor; b.f = units;
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_POLYGON_OFFSET_FACTOR, 2);
    ctx->current[1] = a.u;
    ctx->current[2] = b.u;
    ctx->current   += 3;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 3, 3);
}
/* ================================================================== *
 * Viewport / scissor / clear-value / zcull / scull group.
 * ================================================================== */

/* safe — viewport (24 words, 3 methods; copied verbatim from the pre-patch
 * rsxSetViewport body, including the two identical VIEWPORT_OFFSET
 * packets, which is the wire contract).
 *   VIEWPORT_HORIZ (count=2) : (width<<16)|x, (height<<16)|y
 *   DEPTH_RANGE    (count=2) : min, max          (IEEE-32)
 *   VIEWPORT_OFFSET (count=8): offset[4], scale[4]  (IEEE-32)   x2 */
static inline void ps3tc_gcm_state_viewport(CellGcmContextData *ctx,
    uint16_t x, uint16_t y, uint16_t w, uint16_t h,
    f32 min, f32 max, const f32 scale[4], const f32 offset[4])
{
    ieee32 _min, _max;
    ieee32 _offset[4], _scale[4];
    _min.f = min; _max.f = max;
    _scale[0].f = scale[0]; _scale[1].f = scale[1];
    _scale[2].f = scale[2]; _scale[3].f = scale[3];
    _offset[0].f = offset[0]; _offset[1].f = offset[1];
    _offset[2].f = offset[2]; _offset[3].f = offset[3];
    uint32_t *p = ps3tc_gcm_reserve(ctx, 24);
    if (!p) return;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0]  = PS3TC_GCM_METHOD(NV40TCL_VIEWPORT_HORIZ, 2);
    p[1]  = ((uint32_t)w << 16) | x;
    p[2]  = ((uint32_t)h << 16) | y;
    p[3]  = PS3TC_GCM_METHOD(NV40TCL_DEPTH_RANGE, 2);
    p[4]  = _min.u;
    p[5]  = _max.u;
    p[6]  = PS3TC_GCM_METHOD(NV40TCL_VIEWPORT_OFFSET, 8);
    p[7]  = _offset[0].u; p[8]  = _offset[1].u; p[9]  = _offset[2].u; p[10] = _offset[3].u;
    p[11] = _scale[0].u;  p[12] = _scale[1].u;  p[13] = _scale[2].u;  p[14] = _scale[3].u;
    p[15] = PS3TC_GCM_METHOD(NV40TCL_VIEWPORT_OFFSET, 8);
    p[16] = _offset[0].u; p[17] = _offset[1].u; p[18] = _offset[2].u; p[19] = _offset[3].u;
    p[20] = _scale[0].u;  p[21] = _scale[1].u;  p[22] = _scale[2].u;  p[23] = _scale[3].u;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 24);
}

/* unsafe — 24 words, plain write, no reservation. */
static inline void ps3tc_gcm_state_viewport_unsafe(CellGcmContextData *ctx,
    uint16_t x, uint16_t y, uint16_t w, uint16_t h,
    f32 min, f32 max, const f32 scale[4], const f32 offset[4])
{
    ieee32 _min, _max;
    ieee32 _offset[4], _scale[4];
    _min.f = min; _max.f = max;
    _scale[0].f = scale[0]; _scale[1].f = scale[1];
    _scale[2].f = scale[2]; _scale[3].f = scale[3];
    _offset[0].f = offset[0]; _offset[1].f = offset[1];
    _offset[2].f = offset[2]; _offset[3].f = offset[3];
    ctx->current[0]  = PS3TC_GCM_METHOD(NV40TCL_VIEWPORT_HORIZ, 2);
    ctx->current[1]  = ((uint32_t)w << 16) | x;
    ctx->current[2]  = ((uint32_t)h << 16) | y;
    ctx->current[3]  = PS3TC_GCM_METHOD(NV40TCL_DEPTH_RANGE, 2);
    ctx->current[4]  = _min.u;
    ctx->current[5]  = _max.u;
    ctx->current[6]  = PS3TC_GCM_METHOD(NV40TCL_VIEWPORT_OFFSET, 8);
    ctx->current[7]  = _offset[0].u; ctx->current[8]  = _offset[1].u;
    ctx->current[9]  = _offset[2].u; ctx->current[10] = _offset[3].u;
    ctx->current[11] = _scale[0].u;  ctx->current[12] = _scale[1].u;
    ctx->current[13] = _scale[2].u;  ctx->current[14] = _scale[3].u;
    ctx->current[15] = PS3TC_GCM_METHOD(NV40TCL_VIEWPORT_OFFSET, 8);
    ctx->current[16] = _offset[0].u; ctx->current[17] = _offset[1].u;
    ctx->current[18] = _offset[2].u; ctx->current[19] = _offset[3].u;
    ctx->current[20] = _scale[0].u;  ctx->current[21] = _scale[1].u;
    ctx->current[22] = _scale[2].u;  ctx->current[23] = _scale[3].u;
    ctx->current   += 24;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 24, 24);
}

/* safe — scissor (SCISSOR_HORIZ count=2, 3 words). */
static inline void ps3tc_gcm_state_scissor(CellGcmContextData *ctx,
                                           uint16_t x, uint16_t y, uint16_t w, uint16_t h)
{
    uint32_t *p = ps3tc_gcm_reserve(ctx, 3);
    if (!p) return;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_METHOD(NV40TCL_SCISSOR_HORIZ, 2);
    p[1] = ((uint32_t)w << 16) | x;
    p[2] = ((uint32_t)h << 16) | y;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 3);
}

/* unsafe */
static inline void ps3tc_gcm_state_scissor_unsafe(CellGcmContextData *ctx,
    uint16_t x, uint16_t y, uint16_t w, uint16_t h)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_SCISSOR_HORIZ, 2);
    ctx->current[1] = ((uint32_t)w << 16) | x;
    ctx->current[2] = ((uint32_t)h << 16) | y;
    ctx->current   += 3;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 3, 3);
}

/* safe — clear_color (CLEAR_VALUE_COLOR count=1, 2 words). */
static inline void ps3tc_gcm_state_clear_color(CellGcmContextData *ctx, uint32_t color)
{
    uint32_t *p = ps3tc_gcm_reserve(ctx, 2);
    if (!p) return;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_METHOD(NV40TCL_CLEAR_VALUE_COLOR, 1);
    p[1] = color;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_clear_color_unsafe(CellGcmContextData *ctx, uint32_t color)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_CLEAR_VALUE_COLOR, 1);
    ctx->current[1] = color;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe — clear_depth_stencil (CLEAR_VALUE_DEPTH count=1, 2 words). */
static inline void ps3tc_gcm_state_clear_depth_stencil(CellGcmContextData *ctx, uint32_t value)
{
    uint32_t *p = ps3tc_gcm_reserve(ctx, 2);
    if (!p) return;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_METHOD(NV40TCL_CLEAR_VALUE_DEPTH, 1);
    p[1] = value;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_clear_depth_stencil_unsafe(CellGcmContextData *ctx, uint32_t value)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_CLEAR_VALUE_DEPTH, 1);
    ctx->current[1] = value;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe — zcull_control (ZCULL_CONTROL0 count=1, 2 words): (fmt<<4)|dir. */
static inline void ps3tc_gcm_state_zcull_control(CellGcmContextData *ctx,
                                                 uint32_t zcull_dir, uint32_t zcull_fmt)
{
    uint32_t *p = ps3tc_gcm_reserve(ctx, 2);
    if (!p) return;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_METHOD(NV40TCL_ZCULL_CONTROL0, 1);
    p[1] = ((zcull_fmt << 4) | zcull_dir);
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_zcull_control_unsafe(CellGcmContextData *ctx,
    uint32_t zcull_dir, uint32_t zcull_fmt)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_ZCULL_CONTROL0, 1);
    ctx->current[1] = ((zcull_fmt << 4) | zcull_dir);
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe — zcull_enable (ZCULL_ENABLE count=1, 2 words): (stencil<<1)|depth. */
static inline void ps3tc_gcm_state_zcull_enable(CellGcmContextData *ctx,
                                                uint32_t depth, uint32_t stencil)
{
    uint32_t *p = ps3tc_gcm_reserve(ctx, 2);
    if (!p) return;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_METHOD(NV40TCL_ZCULL_ENABLE, 1);
    p[1] = ((stencil << 1) | depth);
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_zcull_enable_unsafe(CellGcmContextData *ctx,
    uint32_t depth, uint32_t stencil)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_ZCULL_ENABLE, 1);
    ctx->current[1] = ((stencil << 1) | depth);
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe — zcull_limit (ZCULL_CONTROL1 count=1, 2 words): (mfl<<16)|pb. */
static inline void ps3tc_gcm_state_zcull_limit(CellGcmContextData *ctx,
                                               uint16_t move_forward_limit, uint16_t push_back_limit)
{
    uint32_t *p = ps3tc_gcm_reserve(ctx, 2);
    if (!p) return;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_METHOD(NV40TCL_ZCULL_CONTROL1, 1);
    p[1] = ((uint32_t)move_forward_limit << 16) | push_back_limit;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_zcull_limit_unsafe(CellGcmContextData *ctx,
    uint16_t move_forward_limit, uint16_t push_back_limit)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_ZCULL_CONTROL1, 1);
    ctx->current[1] = ((uint32_t)move_forward_limit << 16) | push_back_limit;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe — zcull_stats_enable (ZCULL_STATS_ENABLE count=1, 2 words). */
static inline void ps3tc_gcm_state_zcull_stats_enable(CellGcmContextData *ctx, uint32_t enable)
{
    uint32_t *p = ps3tc_gcm_reserve(ctx, 2);
    if (!p) return;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_METHOD(NV40TCL_ZCULL_STATS_ENABLE, 1);
    p[1] = enable;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_zcull_stats_enable_unsafe(CellGcmContextData *ctx, uint32_t enable)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_ZCULL_STATS_ENABLE, 1);
    ctx->current[1] = enable;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe — scull_control (SCULL_CONTROL count=1, 2 words):
 * (mask<<24)|(ref<<16)|func.  func is a u8 in the wire word. */
static inline void ps3tc_gcm_state_scull_control(CellGcmContextData *ctx,
                                                 uint8_t s_func, uint8_t s_ref, uint8_t s_mask)
{
    uint32_t *p = ps3tc_gcm_reserve(ctx, 2);
    if (!p) return;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_METHOD(NV40TCL_SCULL_CONTROL, 1);
    p[1] = ((s_mask << 24) | (s_ref << 16) | s_func);
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_scull_control_unsafe(CellGcmContextData *ctx,
    uint8_t s_func, uint8_t s_ref, uint8_t s_mask)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_SCULL_CONTROL, 1);
    ctx->current[1] = ((s_mask << 24) | (s_ref << 16) | s_func);
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe — invalidate_zcull (INVALIDATE_ZCULL count=1, 2 words, value 0). */
static inline void ps3tc_gcm_state_invalidate_zcull(CellGcmContextData *ctx)
{
    uint32_t *p = ps3tc_gcm_reserve(ctx, 2);
    if (!p) return;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_METHOD(NV40TCL_INVALIDATE_ZCULL, 1);
    p[1] = 0;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_invalidate_zcull_unsafe(CellGcmContextData *ctx)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_INVALIDATE_ZCULL, 1);
    ctx->current[1] = 0;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* ===================================================================
 * Texture border color, vertex-attribute output mask, Z-pass pixel
 * count, clear-zcull surface, reference command, cache invalidates,
 * vertex-data 4-vector and report reset.  Each SAFE variant reserves
 * via ps3tc_gcm_reserve; each UNSAFE variant plain-writes.
 *
 * Parameter widths match the pre-patch rsx* signatures exactly (none
 * of these forwarders truncate a wider public argument, so no extra
 * byte-case is required).
 * =================================================================== */

/* safe — texture_border_color (TEX_BORDER_COLOR(index) count=1, 2 words). */
static inline void ps3tc_gcm_state_texture_border_color(CellGcmContextData *ctx,
                                                        uint8_t index, uint32_t color)
{
    uint32_t *p = ps3tc_gcm_reserve(ctx, 2);
    if (!p) return;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_METHOD(NV40TCL_TEX_BORDER_COLOR(index), 1);
    p[1] = color;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_texture_border_color_unsafe(CellGcmContextData *ctx,
                                                               uint8_t index, uint32_t color)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_TEX_BORDER_COLOR(index), 1);
    ctx->current[1] = color;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe — vertex_attrib_output_mask (VP_RESULT_EN count=1, 2 words). */
static inline void ps3tc_gcm_state_vertex_attrib_output_mask(CellGcmContextData *ctx,
                                                             uint32_t mask)
{
    uint32_t *p = ps3tc_gcm_reserve(ctx, 2);
    if (!p) return;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_METHOD(NV40TCL_VP_RESULT_EN, 1);
    p[1] = mask;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* Which vertex attributes the vertex program reads (bit n = attribute n).
 * cellGcmSetVertexProgram writes the program's own mask here; a caller
 * that sets it again overrides it, and a clear bit disables that input. */
static inline void ps3tc_gcm_state_vertex_attrib_input_mask(CellGcmContextData *ctx,
                                                            uint16_t mask)
{
    uint32_t *p = ps3tc_gcm_reserve(ctx, 2);
    if (!p) return;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_METHOD(NV40TCL_VP_ATTRIB_EN, 1);
    p[1] = (uint32_t)mask;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_vertex_attrib_input_mask_unsafe(CellGcmContextData *ctx,
                                                                   uint16_t mask)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_VP_ATTRIB_EN, 1);
    ctx->current[1] = (uint32_t)mask;
    ctx->current += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_vertex_attrib_output_mask_unsafe(CellGcmContextData *ctx,
                                                                    uint32_t mask)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_VP_RESULT_EN, 1);
    ctx->current[1] = mask;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe — zpass_pixel_count_enable (QUERY_ENABLE count=1, 2 words). */
static inline void ps3tc_gcm_state_zpass_pixel_count_enable(CellGcmContextData *ctx,
                                                            uint32_t enable)
{
    uint32_t *p = ps3tc_gcm_reserve(ctx, 2);
    if (!p) return;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_METHOD(NV40TCL_QUERY_ENABLE, 1);
    p[1] = enable;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_zpass_pixel_count_enable_unsafe(CellGcmContextData *ctx,
                                                                   uint32_t enable)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_QUERY_ENABLE, 1);
    ctx->current[1] = enable;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe — clear_zcull_surface (CLEAR_ZCULL_SURFACE count=1, 2 words, (stencil<<1)|depth). */
static inline void ps3tc_gcm_state_clear_zcull_surface(CellGcmContextData *ctx,
                                                       uint32_t depth, uint32_t stencil)
{
    uint32_t *p = ps3tc_gcm_reserve(ctx, 2);
    if (!p) return;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_METHOD(NV40TCL_CLEAR_ZCULL_SURFACE, 1);
    p[1] = ((stencil << 1) | depth);
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_clear_zcull_surface_unsafe(CellGcmContextData *ctx,
                                                              uint32_t depth, uint32_t stencil)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_CLEAR_ZCULL_SURFACE, 1);
    ctx->current[1] = ((stencil << 1) | depth);
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe — reference_command (NV406ETCL_SET_REF count=1, 2 words). */
static inline void ps3tc_gcm_state_reference_command(CellGcmContextData *ctx, uint32_t ref_value)
{
    uint32_t *p = ps3tc_gcm_reserve(ctx, 2);
    if (!p) return;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_METHOD(NV406ETCL_SET_REF, 1);
    p[1] = ref_value;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_reference_command_unsafe(CellGcmContextData *ctx, uint32_t ref_value)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV406ETCL_SET_REF, 1);
    ctx->current[1] = ref_value;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe — invalidate_vertex_cache (VTX_CACHE_INVALIDATE2 + 3x VTX_CACHE_INVALIDATE, 8 words). */
static inline void ps3tc_gcm_state_invalidate_vertex_cache(CellGcmContextData *ctx)
{
    uint32_t *p = ps3tc_gcm_reserve(ctx, 8);
    if (!p) return;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_METHOD(NV40TCL_VTX_CACHE_INVALIDATE2, 1);
    p[1] = 0;
    p[2] = PS3TC_GCM_METHOD(NV40TCL_VTX_CACHE_INVALIDATE, 1);
    p[3] = 0;
    p[4] = PS3TC_GCM_METHOD(NV40TCL_VTX_CACHE_INVALIDATE, 1);
    p[5] = 0;
    p[6] = PS3TC_GCM_METHOD(NV40TCL_VTX_CACHE_INVALIDATE, 1);
    p[7] = 0;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 8);
}

/* unsafe */
static inline void ps3tc_gcm_state_invalidate_vertex_cache_unsafe(CellGcmContextData *ctx)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_VTX_CACHE_INVALIDATE2, 1);
    ctx->current[1] = 0;
    ctx->current[2] = PS3TC_GCM_METHOD(NV40TCL_VTX_CACHE_INVALIDATE, 1);
    ctx->current[3] = 0;
    ctx->current[4] = PS3TC_GCM_METHOD(NV40TCL_VTX_CACHE_INVALIDATE, 1);
    ctx->current[5] = 0;
    ctx->current[6] = PS3TC_GCM_METHOD(NV40TCL_VTX_CACHE_INVALIDATE, 1);
    ctx->current[7] = 0;
    ctx->current   += 8;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 8, 8);
}

/* safe — invalidate_texture_cache (TEX_CACHE_CTL count=1, 2 words). */
static inline void ps3tc_gcm_state_invalidate_texture_cache(CellGcmContextData *ctx, uint32_t type)
{
    uint32_t *p = ps3tc_gcm_reserve(ctx, 2);
    if (!p) return;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_METHOD(NV40TCL_TEX_CACHE_CTL, 1);
    p[1] = type;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_invalidate_texture_cache_unsafe(CellGcmContextData *ctx, uint32_t type)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_TEX_CACHE_CTL, 1);
    ctx->current[1] = type;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe — vertex_data_4f (VTX_ATTR_4F_X(index) count=4, 5 words, v[4] IEEE-32 bits). */
static inline void ps3tc_gcm_state_vertex_data_4f(CellGcmContextData *ctx,
                                                  uint8_t index, const f32 v[4])
{
    ieee32 w0, w1, w2, w3;
    w0.f = v[0]; w1.f = v[1]; w2.f = v[2]; w3.f = v[3];
    uint32_t *p = ps3tc_gcm_reserve(ctx, 5);
    if (!p) return;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_METHOD(NV40TCL_VTX_ATTR_4F_X(index), 4);
    p[1] = w0.u;
    p[2] = w1.u;
    p[3] = w2.u;
    p[4] = w3.u;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 5);
}

/* unsafe */
static inline void ps3tc_gcm_state_vertex_data_4f_unsafe(CellGcmContextData *ctx,
                                                         uint8_t index, const f32 v[4])
{
    ieee32 w0, w1, w2, w3;
    w0.f = v[0]; w1.f = v[1]; w2.f = v[2]; w3.f = v[3];
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_VTX_ATTR_4F_X(index), 4);
    ctx->current[1] = w0.u;
    ctx->current[2] = w1.u;
    ctx->current[3] = w2.u;
    ctx->current[4] = w3.u;
    ctx->current   += 5;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 5, 5);
}

/* safe - vertex_data_2f (VTX_ATTR_2F_X(index) count=2, 3 words, v[2] IEEE-32 bits). */
static inline void ps3tc_gcm_state_vertex_data_2f(CellGcmContextData *ctx,
                                                  uint8_t index, const f32 v[2])
{
    ieee32 w0, w1;
    w0.f = v[0]; w1.f = v[1];
    uint32_t *p = ps3tc_gcm_reserve(ctx, 3);
    if (!p) return;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_METHOD(NV40TCL_VTX_ATTR_2F_X(index), 2);
    p[1] = w0.u;
    p[2] = w1.u;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 3);
}

/* unsafe */
static inline void ps3tc_gcm_state_vertex_data_2f_unsafe(CellGcmContextData *ctx,
                                                         uint8_t index, const f32 v[2])
{
    ieee32 w0, w1;
    w0.f = v[0]; w1.f = v[1];
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_VTX_ATTR_2F_X(index), 2);
    ctx->current[1] = w0.u;
    ctx->current[2] = w1.u;
    ctx->current   += 3;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 3, 3);
}

/* safe - vertex_data_3f (VTX_ATTR_3F_X(index) count=3, 4 words, v[3] IEEE-32 bits). */
static inline void ps3tc_gcm_state_vertex_data_3f(CellGcmContextData *ctx,
                                                  uint8_t index, const f32 v[3])
{
    ieee32 w0, w1, w2;
    w0.f = v[0]; w1.f = v[1]; w2.f = v[2];
    uint32_t *p = ps3tc_gcm_reserve(ctx, 4);
    if (!p) return;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_METHOD(NV40TCL_VTX_ATTR_3F_X(index), 3);
    p[1] = w0.u;
    p[2] = w1.u;
    p[3] = w2.u;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 4);
}

/* unsafe */
static inline void ps3tc_gcm_state_vertex_data_3f_unsafe(CellGcmContextData *ctx,
                                                         uint8_t index, const f32 v[3])
{
    ieee32 w0, w1, w2;
    w0.f = v[0]; w1.f = v[1]; w2.f = v[2];
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_VTX_ATTR_3F_X(index), 3);
    ctx->current[1] = w0.u;
    ctx->current[2] = w1.u;
    ctx->current[3] = w2.u;
    ctx->current   += 4;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 4, 4);
}

/* safe - vertex_data_2s (VTX_ATTR_2I(index) count=1, 2 words, two s16 halves, low first). */
static inline void ps3tc_gcm_state_vertex_data_2s(CellGcmContextData *ctx,
                                                  uint8_t index, const int16_t v[2])
{
    uint32_t *p = ps3tc_gcm_reserve(ctx, 2);
    if (!p) return;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_METHOD(NV40TCL_VTX_ATTR_2I(index), 1);
    p[1] = ((uint32_t)(uint16_t)v[0] | ((uint32_t)(uint16_t)v[1] << 16));
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_vertex_data_2s_unsafe(CellGcmContextData *ctx,
                                                         uint8_t index, const int16_t v[2])
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_VTX_ATTR_2I(index), 1);
    ctx->current[1] = ((uint32_t)(uint16_t)v[0] | ((uint32_t)(uint16_t)v[1] << 16));
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe - vertex_data_4s (VTX_ATTR_4I_0(index) count=2, 3 words, four s16 halves, low first). */
static inline void ps3tc_gcm_state_vertex_data_4s(CellGcmContextData *ctx,
                                                  uint8_t index, const int16_t v[4])
{
    uint32_t *p = ps3tc_gcm_reserve(ctx, 3);
    if (!p) return;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_METHOD(NV40TCL_VTX_ATTR_4I_0(index), 2);
    p[1] = ((uint32_t)(uint16_t)v[0] | ((uint32_t)(uint16_t)v[1] << 16));
    p[2] = ((uint32_t)(uint16_t)v[2] | ((uint32_t)(uint16_t)v[3] << 16));
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 3);
}

/* unsafe */
static inline void ps3tc_gcm_state_vertex_data_4s_unsafe(CellGcmContextData *ctx,
                                                         uint8_t index, const int16_t v[4])
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_VTX_ATTR_4I_0(index), 2);
    ctx->current[1] = ((uint32_t)(uint16_t)v[0] | ((uint32_t)(uint16_t)v[1] << 16));
    ctx->current[2] = ((uint32_t)(uint16_t)v[2] | ((uint32_t)(uint16_t)v[3] << 16));
    ctx->current   += 3;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 3, 3);
}

/* safe - vertex_data_scaled4s (VTX_ATTR_4I_SCALED_0(index) count=2, 3 words, four s16 halves, low first). */
static inline void ps3tc_gcm_state_vertex_data_scaled4s(CellGcmContextData *ctx,
                                                        uint8_t index, const int16_t v[4])
{
    uint32_t *p = ps3tc_gcm_reserve(ctx, 3);
    if (!p) return;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_METHOD(NV40TCL_VTX_ATTR_4I_SCALED_0(index), 2);
    p[1] = ((uint32_t)(uint16_t)v[0] | ((uint32_t)(uint16_t)v[1] << 16));
    p[2] = ((uint32_t)(uint16_t)v[2] | ((uint32_t)(uint16_t)v[3] << 16));
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 3);
}

/* unsafe */
static inline void ps3tc_gcm_state_vertex_data_scaled4s_unsafe(CellGcmContextData *ctx,
                                                               uint8_t index, const int16_t v[4])
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_VTX_ATTR_4I_SCALED_0(index), 2);
    ctx->current[1] = ((uint32_t)(uint16_t)v[0] | ((uint32_t)(uint16_t)v[1] << 16));
    ctx->current[2] = ((uint32_t)(uint16_t)v[2] | ((uint32_t)(uint16_t)v[3] << 16));
    ctx->current   += 3;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 3, 3);
}

/* safe - vertex_data_4ub (VTX_ATTR_4UB(index) count=1, 2 words, v[0] in the low byte). */
static inline void ps3tc_gcm_state_vertex_data_4ub(CellGcmContextData *ctx,
                                                   uint8_t index, const uint8_t v[4])
{
    uint32_t *p = ps3tc_gcm_reserve(ctx, 2);
    if (!p) return;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_METHOD(NV40TCL_VTX_ATTR_4UB(index), 1);
    p[1] = ((uint32_t)v[0] | ((uint32_t)v[1] << 8) | ((uint32_t)v[2] << 16) | ((uint32_t)v[3] << 24));
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_vertex_data_4ub_unsafe(CellGcmContextData *ctx,
                                                          uint8_t index, const uint8_t v[4])
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_VTX_ATTR_4UB(index), 1);
    ctx->current[1] = ((uint32_t)v[0] | ((uint32_t)v[1] << 8) | ((uint32_t)v[2] << 16) | ((uint32_t)v[3] << 24));
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe - vertex_data_array_format (VTXFMT(index) count=1, 2 words; the format half of vertex_data_array). */
static inline void ps3tc_gcm_state_vertex_data_array_format(CellGcmContextData *ctx,
                                                            uint8_t index, uint16_t frequency, uint8_t stride, uint8_t size, uint8_t type)
{
    uint32_t *p = ps3tc_gcm_reserve(ctx, 2);
    if (!p) return;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_METHOD(NV40TCL_VTXFMT(index), 1);
    p[1] = (((uint32_t)frequency << 16) | ((uint32_t)stride << NV40TCL_VTXFMT_STRIDE_SHIFT) | ((uint32_t)size << NV40TCL_VTXFMT_SIZE_SHIFT) | type);
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_vertex_data_array_format_unsafe(CellGcmContextData *ctx,
                                                                   uint8_t index, uint16_t frequency, uint8_t stride, uint8_t size, uint8_t type)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_VTXFMT(index), 1);
    ctx->current[1] = (((uint32_t)frequency << 16) | ((uint32_t)stride << NV40TCL_VTXFMT_STRIDE_SHIFT) | ((uint32_t)size << NV40TCL_VTXFMT_SIZE_SHIFT) | type);
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe - vertex_data_array_offset (VTXBUF_ADDRESS(index) count=1, 2 words; the offset half of vertex_data_array). */
static inline void ps3tc_gcm_state_vertex_data_array_offset(CellGcmContextData *ctx,
                                                            uint8_t index, uint8_t location, uint32_t offset)
{
    uint32_t *p = ps3tc_gcm_reserve(ctx, 2);
    if (!p) return;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_METHOD(NV40TCL_VTXBUF_ADDRESS(index), 1);
    p[1] = (((uint32_t)location << 31) | offset);
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_vertex_data_array_offset_unsafe(CellGcmContextData *ctx,
                                                                   uint8_t index, uint8_t location, uint32_t offset)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_VTXBUF_ADDRESS(index), 1);
    ctx->current[1] = (((uint32_t)location << 31) | offset);
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe - vertex_program_start_slot (VP_START_FROM_ID count=1, 2 words). */
static inline void ps3tc_gcm_state_vertex_program_start_slot(CellGcmContextData *ctx,
                                                             uint32_t slot)
{
    uint32_t *p = ps3tc_gcm_reserve(ctx, 2);
    if (!p) return;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_METHOD(NV40TCL_VP_START_FROM_ID, 1);
    p[1] = slot;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_vertex_program_start_slot_unsafe(CellGcmContextData *ctx,
                                                                    uint32_t slot)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_VP_START_FROM_ID, 1);
    ctx->current[1] = slot;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe - polygon_stipple_enable (POLYGON_STIPPLE_ENABLE count=1, 2 words). */
static inline void ps3tc_gcm_state_polygon_stipple_enable(CellGcmContextData *ctx,
                                                          uint32_t enable)
{
    uint32_t *p = ps3tc_gcm_reserve(ctx, 2);
    if (!p) return;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_METHOD(NV40TCL_POLYGON_STIPPLE_ENABLE, 1);
    p[1] = enable;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_polygon_stipple_enable_unsafe(CellGcmContextData *ctx,
                                                                 uint32_t enable)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_POLYGON_STIPPLE_ENABLE, 1);
    ctx->current[1] = enable;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe - polygon_stipple_pattern (POLYGON_STIPPLE_PATTERN(0) count=32, 33 words). */
static inline void ps3tc_gcm_state_polygon_stipple_pattern(CellGcmContextData *ctx,
                                                           const uint32_t pattern[32])
{
    uint32_t *p = ps3tc_gcm_reserve(ctx, 33);
    if (!p) return;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_METHOD(NV40TCL_POLYGON_STIPPLE_PATTERN(0), 32);
    for (unsigned i = 0; i < 32u; ++i)
        p[1 + i] = pattern[i];
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 33);
}

/* unsafe */
static inline void ps3tc_gcm_state_polygon_stipple_pattern_unsafe(CellGcmContextData *ctx,
                                                                  const uint32_t pattern[32])
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_POLYGON_STIPPLE_PATTERN(0), 32);
    for (unsigned i = 0; i < 32u; ++i)
        ctx->current[1 + i] = pattern[i];
    ctx->current   += 33;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 33, 33);
}

/* safe — clear_report (QUERY_RESET count=1, 2 words).  The pre-patch rsx took u32; the
 * cellGcm forwarder passes a wider uint8_t, which widens losslessly, so the native keeps u32. */
static inline void ps3tc_gcm_state_clear_report(CellGcmContextData *ctx, uint32_t type)
{
    uint32_t *p = ps3tc_gcm_reserve(ctx, 2);
    if (!p) return;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_METHOD(NV40TCL_QUERY_RESET, 1);
    p[1] = type;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_clear_report_unsafe(CellGcmContextData *ctx, uint32_t type)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_QUERY_RESET, 1);
    ctx->current[1] = type;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* ===================================================================
 * Surface, vertex data array, vertex program constants, update FP
 * parameter, nop command, and report location.
 * Each SAFE variant reserves via ps3tc_gcm_reserve; each UNSAFE
 * variant plain-writes.
 * =================================================================== */

/* floor(log2(x)) as 31 - __cntlzw(x) computes it (0xffffffff for x == 0), without
 * needing <ppu_intrinsics.h>: this header is included by applications that never
 * include it, and builds on non-PowerPC hosts too. */
static inline uint32_t ps3tc_gcm_log2_floor(uint32_t x)
{
    return x ? 31u - (uint32_t)__builtin_clz(x) : 0xffffffffu;
}

/* Shader window word: the surface height (a height of 4096 is sent as
 * 4095, the field's limit), the window origin in bit 12 (0 top, 1 bottom)
 * and the pixel center in bit 16 (0 half, 1 integer). */
static inline uint32_t ps3tc_gcm_shader_window_word(uint32_t height, uint32_t origin, uint32_t pixelCenter)
{
    return (height - ((height & 0x1000u) >> 12)) | (origin << 12) | (pixelCenter << 16);
}

/* safe — surface window (multi-method framebuffer configuration, 32 words).
 * Emits DMA color/zeta binds, RT format/pitch/offsets, RT enable,
 * window offset, RT horizontal/vertical dimensions, and shader window. */
static inline void ps3tc_gcm_state_surface_window(CellGcmContextData *ctx, const CellGcmSurface *surface,
                                                  uint32_t origin, uint32_t pixelCenter)
{
    uint32_t log2Width = ps3tc_gcm_log2_floor(surface->width);
    uint32_t log2Height = ps3tc_gcm_log2_floor(surface->height);

    uint32_t *p = ps3tc_gcm_reserve(ctx, 32);
    if (!p) return;
    PS3TC_GCM_DEBUG_KEEP(p);

    p[0]  = PS3TC_GCM_METHOD(NV40TCL_DMA_COLOR0, 1);
    p[1]  = GCM_DMA_MEMORY_FRAME_BUFFER + surface->colorLocation[0];
    p[2]  = PS3TC_GCM_METHOD(NV40TCL_DMA_COLOR1, 1);
    p[3]  = GCM_DMA_MEMORY_FRAME_BUFFER + surface->colorLocation[1];
    p[4]  = PS3TC_GCM_METHOD(NV40TCL_DMA_COLOR2, 2);
    p[5]  = GCM_DMA_MEMORY_FRAME_BUFFER + surface->colorLocation[2];
    p[6]  = GCM_DMA_MEMORY_FRAME_BUFFER + surface->colorLocation[3];
    p[7]  = PS3TC_GCM_METHOD(NV40TCL_DMA_ZETA, 1);
    p[8]  = GCM_DMA_MEMORY_FRAME_BUFFER + surface->depthLocation;
    p[9]  = PS3TC_GCM_METHOD(NV40TCL_RT_FORMAT, 6);
    p[10] = ((log2Height << NV40TCL_RT_FORMAT_LOG2_HEIGHT_SHIFT) |
             (log2Width  << NV40TCL_RT_FORMAT_LOG2_WIDTH_SHIFT) |
             (surface->antiAlias << NV40TCL_RT_FORMAT_ANTIALIAS_SHIFT) |
             (surface->type << NV40TCL_RT_FORMAT_TYPE_SHIFT) |
             (surface->depthFormat << NV40TCL_RT_FORMAT_ZETA_SHIFT) |
             (surface->colorFormat << NV40TCL_RT_FORMAT_COLOR_SHIFT));
    p[11] = surface->colorPitch[0];
    p[12] = surface->colorOffset[0];
    p[13] = surface->depthOffset;
    p[14] = surface->colorOffset[1];
    p[15] = surface->colorPitch[1];
    p[16] = PS3TC_GCM_METHOD(NV40TCL_ZETA_PITCH, 1);
    p[17] = surface->depthPitch;
    p[18] = PS3TC_GCM_METHOD(NV40TCL_COLOR2_PITCH, 4);
    p[19] = surface->colorPitch[2];
    p[20] = surface->colorPitch[3];
    p[21] = surface->colorOffset[2];
    p[22] = surface->colorOffset[3];
    p[23] = PS3TC_GCM_METHOD(NV40TCL_RT_ENABLE, 1);
    p[24] = surface->colorTarget;
    p[25] = PS3TC_GCM_METHOD(NV40TCL_WINDOW_OFFSET, 1);
    p[26] = ((surface->y << 16) | surface->x);
    p[27] = PS3TC_GCM_METHOD(NV40TCL_RT_HORIZ, 2);
    p[28] = ((surface->width << 16) | surface->x);
    p[29] = ((surface->height << 16) | surface->y);
    p[30] = PS3TC_GCM_METHOD(NV40TCL_SHADER_WINDOW, 1);
    p[31] = ps3tc_gcm_shader_window_word(surface->height, origin, pixelCenter);
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 32);
}

/* unsafe */
static inline void ps3tc_gcm_state_surface_window_unsafe(CellGcmContextData *ctx, const CellGcmSurface *surface,
                                                         uint32_t origin, uint32_t pixelCenter)
{
    uint32_t log2Width = ps3tc_gcm_log2_floor(surface->width);
    uint32_t log2Height = ps3tc_gcm_log2_floor(surface->height);

    ctx->current[0]  = PS3TC_GCM_METHOD(NV40TCL_DMA_COLOR0, 1);
    ctx->current[1]  = GCM_DMA_MEMORY_FRAME_BUFFER + surface->colorLocation[0];
    ctx->current[2]  = PS3TC_GCM_METHOD(NV40TCL_DMA_COLOR1, 1);
    ctx->current[3]  = GCM_DMA_MEMORY_FRAME_BUFFER + surface->colorLocation[1];
    ctx->current[4]  = PS3TC_GCM_METHOD(NV40TCL_DMA_COLOR2, 2);
    ctx->current[5]  = GCM_DMA_MEMORY_FRAME_BUFFER + surface->colorLocation[2];
    ctx->current[6]  = GCM_DMA_MEMORY_FRAME_BUFFER + surface->colorLocation[3];
    ctx->current[7]  = PS3TC_GCM_METHOD(NV40TCL_DMA_ZETA, 1);
    ctx->current[8]  = GCM_DMA_MEMORY_FRAME_BUFFER + surface->depthLocation;
    ctx->current[9]  = PS3TC_GCM_METHOD(NV40TCL_RT_FORMAT, 6);
    ctx->current[10] = ((log2Height << NV40TCL_RT_FORMAT_LOG2_HEIGHT_SHIFT) |
                        (log2Width  << NV40TCL_RT_FORMAT_LOG2_WIDTH_SHIFT) |
                        (surface->antiAlias << NV40TCL_RT_FORMAT_ANTIALIAS_SHIFT) |
                        (surface->type << NV40TCL_RT_FORMAT_TYPE_SHIFT) |
                        (surface->depthFormat << NV40TCL_RT_FORMAT_ZETA_SHIFT) |
                        (surface->colorFormat << NV40TCL_RT_FORMAT_COLOR_SHIFT));
    ctx->current[11] = surface->colorPitch[0];
    ctx->current[12] = surface->colorOffset[0];
    ctx->current[13] = surface->depthOffset;
    ctx->current[14] = surface->colorOffset[1];
    ctx->current[15] = surface->colorPitch[1];
    ctx->current[16] = PS3TC_GCM_METHOD(NV40TCL_ZETA_PITCH, 1);
    ctx->current[17] = surface->depthPitch;
    ctx->current[18] = PS3TC_GCM_METHOD(NV40TCL_COLOR2_PITCH, 4);
    ctx->current[19] = surface->colorPitch[2];
    ctx->current[20] = surface->colorPitch[3];
    ctx->current[21] = surface->colorOffset[2];
    ctx->current[22] = surface->colorOffset[3];
    ctx->current[23] = PS3TC_GCM_METHOD(NV40TCL_RT_ENABLE, 1);
    ctx->current[24] = surface->colorTarget;
    ctx->current[25] = PS3TC_GCM_METHOD(NV40TCL_WINDOW_OFFSET, 1);
    ctx->current[26] = ((surface->y << 16) | surface->x);
    ctx->current[27] = PS3TC_GCM_METHOD(NV40TCL_RT_HORIZ, 2);
    ctx->current[28] = ((surface->width << 16) | surface->x);
    ctx->current[29] = ((surface->height << 16) | surface->y);
    ctx->current[30] = PS3TC_GCM_METHOD(NV40TCL_SHADER_WINDOW, 1);
    ctx->current[31] = ps3tc_gcm_shader_window_word(surface->height, origin, pixelCenter);
    ctx->current    += 32;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 32, 32);
}

/* SetSurface is SetSurfaceWindow with the window origin at the bottom and
 * pixel centers at the half (CELL_GCM_WINDOW_ORIGIN_BOTTOM,
 * CELL_GCM_WINDOW_PIXEL_CENTER_HALF). */
static inline void ps3tc_gcm_state_surface(CellGcmContextData *ctx, const CellGcmSurface *surface)
{
    ps3tc_gcm_state_surface_window(ctx, surface, 1u, 0u);
}

static inline void ps3tc_gcm_state_surface_unsafe(CellGcmContextData *ctx, const CellGcmSurface *surface)
{
    ps3tc_gcm_state_surface_window_unsafe(ctx, surface, 1u, 0u);
}

/* safe — vertex_data_array (VTXFMT(index) + VTXBUF_ADDRESS(index), 4 words). */
static inline void ps3tc_gcm_state_vertex_data_array(CellGcmContextData *ctx,
                                                     uint8_t index, uint16_t frequency,
                                                     uint8_t stride, uint8_t size,
                                                     uint8_t type, uint8_t location,
                                                     uint32_t offset)
{
    uint32_t *p = ps3tc_gcm_reserve(ctx, 4);
    if (!p) return;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_METHOD(NV40TCL_VTXFMT(index), 1);
    p[1] = ((frequency << 16) | (stride << NV40TCL_VTXFMT_STRIDE_SHIFT) | (size << NV40TCL_VTXFMT_SIZE_SHIFT) | type);
    p[2] = PS3TC_GCM_METHOD(NV40TCL_VTXBUF_ADDRESS(index), 1);
    p[3] = ((location << 31) | offset);
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 4);
}

/* unsafe */
static inline void ps3tc_gcm_state_vertex_data_array_unsafe(CellGcmContextData *ctx,
                                                            uint8_t index, uint16_t frequency,
                                                            uint8_t stride, uint8_t size,
                                                            uint8_t type, uint8_t location,
                                                            uint32_t offset)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_VTXFMT(index), 1);
    ctx->current[1] = ((frequency << 16) | (stride << NV40TCL_VTXFMT_STRIDE_SHIFT) | (size << NV40TCL_VTXFMT_SIZE_SHIFT) | type);
    ctx->current[2] = PS3TC_GCM_METHOD(NV40TCL_VTXBUF_ADDRESS(index), 1);
    ctx->current[3] = ((location << 31) | offset);
    ctx->current   += 4;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 4, 4);
}

/* safe — vertex_program_constants (variable-length constant upload).
 * Emits VP_UPLOAD_CONST_ID packets in chunks of 32 floats (34 words per chunk)
 * plus a remainder packet of (2 + rest) words. Exact reserve: loop*34 + (rest ? 2 + rest : 0). */
static inline void ps3tc_gcm_state_vertex_program_constants(CellGcmContextData *ctx,
                                                            uint32_t start, uint32_t count,
                                                            const f32 *data)
{
    uint32_t loop = count >> 5;
    uint32_t rest = count & 0x1f;
    uint32_t reserve = loop * 34 + (rest != 0 ? 2 + rest : 0);
    if (reserve == 0) return;

    uint32_t *p = ps3tc_gcm_reserve(ctx, reserve);
    if (!p) return;
    PS3TC_GCM_DEBUG_KEEP(p);

    const f32 *value = data;
    for (uint32_t i = 0; i < loop; i++) {
        uint32_t loadAt = start + i * 8;
        p[0] = PS3TC_GCM_METHOD(NV40TCL_VP_UPLOAD_CONST_ID, 33);
        p[1] = loadAt;
        memcpy(&p[2], value, sizeof(f32) * 16);
        memcpy(&p[18], &value[16], sizeof(f32) * 16);
        p += 34;
        value += 32;
    }
    if (rest) {
        p[0] = PS3TC_GCM_METHOD(NV40TCL_VP_UPLOAD_CONST_ID, rest + 1);
        p[1] = start + (loop << 3);
        memcpy(&p[2], value, sizeof(f32) * rest);
    }
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, reserve);
}

/* unsafe */
static inline void ps3tc_gcm_state_vertex_program_constants_unsafe(CellGcmContextData *ctx,
                                                                   uint32_t start, uint32_t count,
                                                                   const f32 *data)
{
    uint32_t loop = count >> 5;
    uint32_t rest = count & 0x1f;
    const f32 *value = data;
    PS3TC_GCM_DEBUG_KEEP(ctx->current);
    for (uint32_t i = 0; i < loop; i++) {
        uint32_t loadAt = start + i * 8;
        ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_VP_UPLOAD_CONST_ID, 33);
        ctx->current[1] = loadAt;
        memcpy(&ctx->current[2], value, sizeof(f32) * 16);
        memcpy(&ctx->current[18], &value[16], sizeof(f32) * 16);
        ctx->current += 34;
        value += 32;
    }
    if (rest) {
        ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_VP_UPLOAD_CONST_ID, rest + 1);
        ctx->current[1] = start + (loop << 3);
        memcpy(&ctx->current[2], value, sizeof(f32) * rest);
        ctx->current += 2 + rest;
    }
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, ctx->current - ps3tc_gcm_dbg_start);
}

/* safe — update_fragment_program_location (NV40TCL_FP_ADDRESS count=1, 2 words). */
static inline void ps3tc_gcm_state_update_fragment_program_location(CellGcmContextData *ctx,
                                                                    uint32_t offset, uint32_t location)
{
    uint32_t *p = ps3tc_gcm_reserve(ctx, 2);
    if (!p) return;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_METHOD(NV40TCL_FP_ADDRESS, 1);
    p[1] = ((location + 1) | (offset & 0x1fffffff));
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_update_fragment_program_location_unsafe(CellGcmContextData *ctx,
                                                                           uint32_t offset, uint32_t location)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_FP_ADDRESS, 1);
    ctx->current[1] = ((location + 1) | (offset & 0x1fffffff));
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe — update_fragment_program_parameter (cellGcm form: fixed GCM_LOCATION_RSX). */
static inline void ps3tc_gcm_state_update_fragment_program_parameter(CellGcmContextData *ctx,
                                                                     uint32_t offset)
{
    ps3tc_gcm_state_update_fragment_program_location(ctx, offset, GCM_LOCATION_RSX);
}

/* unsafe */
static inline void ps3tc_gcm_state_update_fragment_program_parameter_unsafe(CellGcmContextData *ctx,
                                                                            uint32_t offset)
{
    ps3tc_gcm_state_update_fragment_program_location_unsafe(ctx, offset, GCM_LOCATION_RSX);
}

/* safe — nop_command (count words of 0). Zero words if count == 0. */
static inline void ps3tc_gcm_state_nop_command(CellGcmContextData *ctx, uint32_t count)
{
    if (count == 0) return;
    uint32_t *p = ps3tc_gcm_reserve(ctx, count);
    if (!p) return;
    for (uint32_t i = 0; i < count; i++)
        p[i] = 0;
    PS3TC_GCM_DEBUG_PACKET(p, count);
}

/* unsafe */
static inline void ps3tc_gcm_state_nop_command_unsafe(CellGcmContextData *ctx, uint32_t count)
{
    for (uint32_t i = 0; i < count; i++)
        ctx->current[i] = 0;
    ctx->current += count;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - count, count);
}

/* safe — report_location (NV40TCL_DMA_QUERY count=1, 2 words; handle by location). */
static inline void ps3tc_gcm_state_report_location(CellGcmContextData *ctx, uint32_t location)
{
    uint32_t handle = (location == GCM_LOCATION_CELL) ? 0xBAD68000 : 0x66626660;
    uint32_t *p = ps3tc_gcm_reserve(ctx, 2);
    if (!p) return;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_METHOD(NV40TCL_DMA_QUERY, 1);
    p[1] = handle;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_report_location_unsafe(CellGcmContextData *ctx, uint32_t location)
{
    uint32_t handle = (location == GCM_LOCATION_CELL) ? 0xBAD68000 : 0x66626660;
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_DMA_QUERY, 1);
    ctx->current[1] = handle;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe — report (NV40TCL_QUERY_GET count=1, 2 words).
 * Bits 0-23 = byte offset (0x10 * index); bits 24-31 = report type. */
static inline void ps3tc_gcm_state_report(CellGcmContextData *ctx, uint32_t type, uint32_t index)
{
    uint32_t *p = ps3tc_gcm_reserve(ctx, 2);
    if (!p) return;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_METHOD(NV40TCL_QUERY_GET, 1);
    p[1] = ((type << 24) | (index * 0x10u));
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_report_unsafe(CellGcmContextData *ctx, uint32_t type, uint32_t index)
{
    uint32_t *p = ctx->current;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_METHOD(NV40TCL_QUERY_GET, 1);
    p[1] = ((type << 24) | (index * 0x10u));
    ctx->current = p + 2;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, ctx->current - ps3tc_gcm_dbg_start);
}

/* safe — transfer_data_mode (NV_MEMORY_TO_MEMORY_FORMAT_DMA_BUFFER_IN count=2 on subchannel 1, 3 words). */
static inline void ps3tc_gcm_state_transfer_data_mode(CellGcmContextData *ctx, uint8_t mode)
{
    uint32_t *p = ps3tc_gcm_reserve(ctx, 3);
    if (!p) return;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_SUBCHANNEL_METHOD(1, NV_MEMORY_TO_MEMORY_FORMAT_DMA_BUFFER_IN, 2);
    p[1] = (mode & 0x01) ? GCM_DMA_MEMORY_HOST_BUFFER : GCM_DMA_MEMORY_FRAME_BUFFER;
    p[2] = (mode & 0x02) ? GCM_DMA_MEMORY_HOST_BUFFER : GCM_DMA_MEMORY_FRAME_BUFFER;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 3);
}

/* unsafe */
static inline void ps3tc_gcm_state_transfer_data_mode_unsafe(CellGcmContextData *ctx, uint8_t mode)
{
    uint32_t *p = ctx->current;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_SUBCHANNEL_METHOD(1, NV_MEMORY_TO_MEMORY_FORMAT_DMA_BUFFER_IN, 2);
    p[1] = (mode & 0x01) ? GCM_DMA_MEMORY_HOST_BUFFER : GCM_DMA_MEMORY_FRAME_BUFFER;
    p[2] = (mode & 0x02) ? GCM_DMA_MEMORY_HOST_BUFFER : GCM_DMA_MEMORY_FRAME_BUFFER;
    ctx->current = p + 3;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, ctx->current - ps3tc_gcm_dbg_start);
}

/* safe — transfer_data_offset (NV_MEMORY_TO_MEMORY_FORMAT_OFFSET_IN/OUT/BUF_NOTIFY on subchannel 1, 8 words). */
static inline void ps3tc_gcm_state_transfer_data_offset(CellGcmContextData *ctx, uint32_t dst, uint32_t src)
{
    uint32_t *p = ps3tc_gcm_reserve(ctx, 8);
    if (!p) return;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_SUBCHANNEL_METHOD(1, NV_MEMORY_TO_MEMORY_FORMAT_OFFSET_IN, 1);
    p[1] = src;
    p[2] = PS3TC_GCM_SUBCHANNEL_METHOD(1, NV_MEMORY_TO_MEMORY_FORMAT_OFFSET_OUT, 1);
    p[3] = dst;
    p[4] = PS3TC_GCM_SUBCHANNEL_METHOD(1, NV_MEMORY_TO_MEMORY_FORMAT_BUF_NOTIFY, 1);
    p[5] = 0;
    p[6] = PS3TC_GCM_SUBCHANNEL_METHOD(1, NV_MEMORY_TO_MEMORY_FORMAT_OFFSET_OUT, 1);
    p[7] = 0;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 8);
}

/* unsafe */
static inline void ps3tc_gcm_state_transfer_data_offset_unsafe(CellGcmContextData *ctx, uint32_t dst, uint32_t src)
{
    uint32_t *p = ctx->current;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_SUBCHANNEL_METHOD(1, NV_MEMORY_TO_MEMORY_FORMAT_OFFSET_IN, 1);
    p[1] = src;
    p[2] = PS3TC_GCM_SUBCHANNEL_METHOD(1, NV_MEMORY_TO_MEMORY_FORMAT_OFFSET_OUT, 1);
    p[3] = dst;
    p[4] = PS3TC_GCM_SUBCHANNEL_METHOD(1, NV_MEMORY_TO_MEMORY_FORMAT_BUF_NOTIFY, 1);
    p[5] = 0;
    p[6] = PS3TC_GCM_SUBCHANNEL_METHOD(1, NV_MEMORY_TO_MEMORY_FORMAT_OFFSET_OUT, 1);
    p[7] = 0;
    ctx->current = p + 8;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, ctx->current - ps3tc_gcm_dbg_start);
}

/* safe — transfer_data_format (NV_MEMORY_TO_MEMORY_FORMAT_PITCH_IN count=5 on subchannel 1, 6 words). */
static inline void ps3tc_gcm_state_transfer_data_format(CellGcmContextData *ctx,
                                                        int32_t inpitch, int32_t outpitch,
                                                        uint32_t linelength, uint32_t linecount,
                                                        uint8_t inbytes, uint8_t outbytes)
{
    uint32_t *p = ps3tc_gcm_reserve(ctx, 6);
    if (!p) return;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_SUBCHANNEL_METHOD(1, NV_MEMORY_TO_MEMORY_FORMAT_PITCH_IN, 5);
    p[1] = (uint32_t)inpitch;
    p[2] = (uint32_t)outpitch;
    p[3] = linelength;
    p[4] = linecount;
    p[5] = (((uint32_t)outbytes << 8) | (uint32_t)inbytes);
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 6);
}

/* unsafe */
static inline void ps3tc_gcm_state_transfer_data_format_unsafe(CellGcmContextData *ctx,
                                                               int32_t inpitch, int32_t outpitch,
                                                               uint32_t linelength, uint32_t linecount,
                                                               uint8_t inbytes, uint8_t outbytes)
{
    uint32_t *p = ctx->current;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_SUBCHANNEL_METHOD(1, NV_MEMORY_TO_MEMORY_FORMAT_PITCH_IN, 5);
    p[1] = (uint32_t)inpitch;
    p[2] = (uint32_t)outpitch;
    p[3] = linelength;
    p[4] = linecount;
    p[5] = (((uint32_t)outbytes << 8) | (uint32_t)inbytes);
    ctx->current = p + 6;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, ctx->current - ps3tc_gcm_dbg_start);
}

/* safe — transfer_scale_mode (6 words on subchannels 6, 3/4). */
static inline void ps3tc_gcm_state_transfer_scale_mode(CellGcmContextData *ctx, uint8_t mode, uint8_t surface)
{
    uint32_t *p = ps3tc_gcm_reserve(ctx, 6);
    if (!p) return;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_SUBCHANNEL_METHOD(6, NV_MEMORY_TO_MEMORY_FORMAT_DMA_BUFFER_IN, 1);
    p[1] = (mode & 0x01) ? GCM_DMA_MEMORY_HOST_BUFFER : GCM_DMA_MEMORY_FRAME_BUFFER;
    p[2] = (surface == GCM_TRANSFER_SWIZZLE)
        ? PS3TC_GCM_SUBCHANNEL_METHOD(4, NV_MEMORY_TO_MEMORY_FORMAT_DMA_BUFFER_IN, 1)
        : PS3TC_GCM_SUBCHANNEL_METHOD(3, NV_MEMORY_TO_MEMORY_FORMAT_DMA_BUFFER_OUT, 1);
    p[3] = (mode & 0x02) ? GCM_DMA_MEMORY_HOST_BUFFER : GCM_DMA_MEMORY_FRAME_BUFFER;
    p[4] = PS3TC_GCM_SUBCHANNEL_METHOD(6, NV01_IMAGE_FROM_CPU_SURFACE, 1);
    p[5] = (surface == GCM_TRANSFER_SWIZZLE) ? GCM_CONTEXT_SWIZZLE2D : GCM_CONTEXT_SURFACE2D;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 6);
}

/* unsafe */
static inline void ps3tc_gcm_state_transfer_scale_mode_unsafe(CellGcmContextData *ctx, uint8_t mode, uint8_t surface)
{
    uint32_t *p = ctx->current;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_SUBCHANNEL_METHOD(6, NV_MEMORY_TO_MEMORY_FORMAT_DMA_BUFFER_IN, 1);
    p[1] = (mode & 0x01) ? GCM_DMA_MEMORY_HOST_BUFFER : GCM_DMA_MEMORY_FRAME_BUFFER;
    p[2] = (surface == GCM_TRANSFER_SWIZZLE)
        ? PS3TC_GCM_SUBCHANNEL_METHOD(4, NV_MEMORY_TO_MEMORY_FORMAT_DMA_BUFFER_IN, 1)
        : PS3TC_GCM_SUBCHANNEL_METHOD(3, NV_MEMORY_TO_MEMORY_FORMAT_DMA_BUFFER_OUT, 1);
    p[3] = (mode & 0x02) ? GCM_DMA_MEMORY_HOST_BUFFER : GCM_DMA_MEMORY_FRAME_BUFFER;
    p[4] = PS3TC_GCM_SUBCHANNEL_METHOD(6, NV01_IMAGE_FROM_CPU_SURFACE, 1);
    p[5] = (surface == GCM_TRANSFER_SWIZZLE) ? GCM_CONTEXT_SWIZZLE2D : GCM_CONTEXT_SURFACE2D;
    ctx->current = p + 6;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, ctx->current - ps3tc_gcm_dbg_start);
}

/* safe — transfer_scale_surface (20 words). */
static inline void ps3tc_gcm_state_transfer_scale_surface(CellGcmContextData *ctx,
                                                          const gcmTransferScale *scale,
                                                          const gcmTransferSurface *surface)
{
    uint32_t *p = ps3tc_gcm_reserve(ctx, 20);
    if (!p) return;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_SUBCHANNEL_METHOD(3, NV04_CONTEXT_SURFACES_2D_FORMAT, 4);
    p[1] = surface->format;
    p[2] = ((uint32_t)surface->pitch << 16) | 0x40;
    p[3] = 0;
    p[4] = surface->offset;

    p[5] = PS3TC_GCM_SUBCHANNEL_METHOD(6, NV03_STRETCHED_IMAGE_FROM_CPU_OPERATION, 9);
    p[6] = scale->conversion;
    p[7] = scale->format;
    p[8] = scale->operation;
    p[9] = (((uint32_t)(uint16_t)scale->clipY << 16) | (uint16_t)scale->clipX);
    p[10] = (((uint32_t)scale->clipH << 16) | scale->clipW);
    p[11] = (((uint32_t)(uint16_t)scale->outY << 16) | (uint16_t)scale->outX);
    p[12] = (((uint32_t)scale->outH << 16) | scale->outW);
    p[13] = (uint32_t)scale->ratioX;
    p[14] = (uint32_t)scale->ratioY;

    p[15] = PS3TC_GCM_SUBCHANNEL_METHOD(6, NV03_SCALED_IMAGE_FROM_MEMORY_IMAGE_IN_SIZE, 4);
    p[16] = (((uint32_t)scale->inH << 16) | scale->inW);
    p[17] = ((uint32_t)scale->pitch | ((uint32_t)scale->origin << 16) | ((uint32_t)scale->interp << 24));
    p[18] = scale->offset;
    p[19] = (((uint32_t)scale->inY << 16) | scale->inX);
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 20);
}

/* unsafe */
static inline void ps3tc_gcm_state_transfer_scale_surface_unsafe(CellGcmContextData *ctx,
                                                                 const gcmTransferScale *scale,
                                                                 const gcmTransferSurface *surface)
{
    uint32_t *p = ctx->current;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_SUBCHANNEL_METHOD(3, NV04_CONTEXT_SURFACES_2D_FORMAT, 4);
    p[1] = surface->format;
    p[2] = ((uint32_t)surface->pitch << 16) | 0x40;
    p[3] = 0;
    p[4] = surface->offset;

    p[5] = PS3TC_GCM_SUBCHANNEL_METHOD(6, NV03_STRETCHED_IMAGE_FROM_CPU_OPERATION, 9);
    p[6] = scale->conversion;
    p[7] = scale->format;
    p[8] = scale->operation;
    p[9] = (((uint32_t)(uint16_t)scale->clipY << 16) | (uint16_t)scale->clipX);
    p[10] = (((uint32_t)scale->clipH << 16) | scale->clipW);
    p[11] = (((uint32_t)(uint16_t)scale->outY << 16) | (uint16_t)scale->outX);
    p[12] = (((uint32_t)scale->outH << 16) | scale->outW);
    p[13] = (uint32_t)scale->ratioX;
    p[14] = (uint32_t)scale->ratioY;

    p[15] = PS3TC_GCM_SUBCHANNEL_METHOD(6, NV03_SCALED_IMAGE_FROM_MEMORY_IMAGE_IN_SIZE, 4);
    p[16] = (((uint32_t)scale->inH << 16) | scale->inW);
    p[17] = ((uint32_t)scale->pitch | ((uint32_t)scale->origin << 16) | ((uint32_t)scale->interp << 24));
    p[18] = scale->offset;
    p[19] = (((uint32_t)scale->inY << 16) | scale->inX);
    ctx->current = p + 20;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, ctx->current - ps3tc_gcm_dbg_start);
}

/* safe — transfer_scale_swizzle (18 words). */
static inline void ps3tc_gcm_state_transfer_scale_swizzle(CellGcmContextData *ctx,
                                                          const gcmTransferScale *scale,
                                                          const gcmTransferSwizzle *swizzle)
{
    uint32_t *p = ps3tc_gcm_reserve(ctx, 18);
    if (!p) return;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_SUBCHANNEL_METHOD(4, NV04_SWIZZLED_SURFACE_FORMAT, 2);
    p[1] = (((uint32_t)swizzle->height << 24) | ((uint32_t)swizzle->width << 16) | swizzle->format);
    p[2] = swizzle->offset;

    p[3] = PS3TC_GCM_SUBCHANNEL_METHOD(6, NV04_SCALED_IMAGE_FROM_MEMORY_COLOR_CONVERSION, 9);
    p[4] = GCM_TRANSFER_CONVERSION_TRUNCATE;
    p[5] = scale->format;
    p[6] = GCM_TRANSFER_OPERATION_SRCCOPY;
    p[7] = (((uint32_t)(uint16_t)scale->clipY << 16) | (uint16_t)scale->clipX);
    p[8] = (((uint32_t)scale->clipH << 16) | scale->clipW);
    p[9] = (((uint32_t)(uint16_t)scale->outY << 16) | (uint16_t)scale->outX);
    p[10] = (((uint32_t)scale->outH << 16) | scale->outW);
    p[11] = (uint32_t)scale->ratioX;
    p[12] = (uint32_t)scale->ratioY;

    p[13] = PS3TC_GCM_SUBCHANNEL_METHOD(6, NV04_SCALED_IMAGE_FROM_MEMORY_SIZE, 4);
    p[14] = (((uint32_t)scale->inH << 16) | scale->inW);
    p[15] = (((uint32_t)scale->interp << 24) | ((uint32_t)scale->origin << 16) | (uint32_t)scale->pitch);
    p[16] = scale->offset;
    p[17] = (((uint32_t)scale->inY << 16) | scale->inX);
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 18);
}

/* unsafe */
static inline void ps3tc_gcm_state_transfer_scale_swizzle_unsafe(CellGcmContextData *ctx,
                                                                 const gcmTransferScale *scale,
                                                                 const gcmTransferSwizzle *swizzle)
{
    uint32_t *p = ctx->current;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_SUBCHANNEL_METHOD(4, NV04_SWIZZLED_SURFACE_FORMAT, 2);
    p[1] = (((uint32_t)swizzle->height << 24) | ((uint32_t)swizzle->width << 16) | swizzle->format);
    p[2] = swizzle->offset;

    p[3] = PS3TC_GCM_SUBCHANNEL_METHOD(6, NV04_SCALED_IMAGE_FROM_MEMORY_COLOR_CONVERSION, 9);
    p[4] = GCM_TRANSFER_CONVERSION_TRUNCATE;
    p[5] = scale->format;
    p[6] = GCM_TRANSFER_OPERATION_SRCCOPY;
    p[7] = (((uint32_t)(uint16_t)scale->clipY << 16) | (uint16_t)scale->clipX);
    p[8] = (((uint32_t)scale->clipH << 16) | scale->clipW);
    p[9] = (((uint32_t)(uint16_t)scale->outY << 16) | (uint16_t)scale->outX);
    p[10] = (((uint32_t)scale->outH << 16) | scale->outW);
    p[11] = (uint32_t)scale->ratioX;
    p[12] = (uint32_t)scale->ratioY;

    p[13] = PS3TC_GCM_SUBCHANNEL_METHOD(6, NV04_SCALED_IMAGE_FROM_MEMORY_SIZE, 4);
    p[14] = (((uint32_t)scale->inH << 16) | scale->inW);
    p[15] = (((uint32_t)scale->interp << 24) | ((uint32_t)scale->origin << 16) | (uint32_t)scale->pitch);
    p[16] = scale->offset;
    p[17] = (((uint32_t)scale->inY << 16) | scale->inX);
    ctx->current = p + 18;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, ctx->current - ps3tc_gcm_dbg_start);
}

/* safe — transfer_data (3-word setup + 9-word packets + 2-word OFFSET_OUT close). */
static inline void ps3tc_gcm_state_transfer_data_chunks(CellGcmContextData *ctx,
                                                        uint32_t dstOffset, int32_t dstPitch,
                                                        uint32_t srcOffset, int32_t srcPitch,
                                                        uint32_t bytesPerRow, uint32_t rowCount)
{
    const int32_t MIN_PITCH = -32768;
    const int32_t MAX_PITCH =  32767;
    const uint32_t MAX_ROWS = 0x7ff;
    const uint32_t MAX_LINES = 0x3fffff;
    uint32_t colCount, rows, cols, row;
    uint32_t *p;

    if ((uint32_t)srcPitch == bytesPerRow && (uint32_t)dstPitch == bytesPerRow) {
        bytesPerRow *= rowCount;
        rowCount = 1;
        srcPitch = 0;
        dstPitch = 0;
    }

    if (srcPitch < MIN_PITCH || srcPitch > MAX_PITCH || dstPitch < MIN_PITCH || dstPitch > MAX_PITCH) {
        for (row = 0; row < rowCount; row++) {
            for (colCount = bytesPerRow; colCount > 0; colCount -= cols) {
                cols = (colCount > MAX_LINES) ? MAX_LINES : colCount;

                p = ps3tc_gcm_reserve(ctx, 9);
                if (!p) return;
                p[0] = PS3TC_GCM_SUBCHANNEL_METHOD(1, NV_MEMORY_TO_MEMORY_FORMAT_OFFSET_IN, 8);
                p[1] = srcOffset + (bytesPerRow - colCount);
                p[2] = dstOffset + (bytesPerRow - colCount);
                p[3] = 0;
                p[4] = 0;
                p[5] = cols;
                p[6] = 1;
                p[7] = (((uint32_t)1 << 8) | 1);
                p[8] = 0;
                PS3TC_GCM_DEBUG_PACKET(p, 9);
            }
            srcOffset += (uint32_t)srcPitch;
            dstOffset += (uint32_t)dstPitch;
        }
    } else {
        for (; rowCount > 0; rowCount -= rows) {
            rows = (rowCount > MAX_ROWS) ? MAX_ROWS : rowCount;

            for (colCount = bytesPerRow; colCount > 0; colCount -= cols) {
                cols = (colCount > MAX_LINES) ? MAX_LINES : colCount;

                p = ps3tc_gcm_reserve(ctx, 9);
                if (!p) return;
                p[0] = PS3TC_GCM_SUBCHANNEL_METHOD(1, NV_MEMORY_TO_MEMORY_FORMAT_OFFSET_IN, 8);
                p[1] = srcOffset + (bytesPerRow - colCount);
                p[2] = dstOffset + (bytesPerRow - colCount);
                p[3] = (uint32_t)srcPitch;
                p[4] = (uint32_t)dstPitch;
                p[5] = cols;
                p[6] = rows;
                p[7] = (((uint32_t)1 << 8) | 1);
                p[8] = 0;
                PS3TC_GCM_DEBUG_PACKET(p, 9);
            }

            srcOffset += rows * (uint32_t)srcPitch;
            dstOffset += rows * (uint32_t)dstPitch;
        }
    }

    /* Closing word pair, once per transfer: OFFSET_OUT = 0. */
    p = ps3tc_gcm_reserve(ctx, 2);
    if (!p) return;
    p[0] = PS3TC_GCM_SUBCHANNEL_METHOD(1, NV_MEMORY_TO_MEMORY_FORMAT_OFFSET_OUT, 1);
    p[1] = 0;
    PS3TC_GCM_DEBUG_PACKET(p, 2);
}

static inline void ps3tc_gcm_state_transfer_data(CellGcmContextData *ctx,
                                                 uint8_t mode,
                                                 uint32_t dstOffset, int32_t dstPitch,
                                                 uint32_t srcOffset, int32_t srcPitch,
                                                 uint32_t bytesPerRow, uint32_t rowCount)
{
    uint32_t *p = ps3tc_gcm_reserve(ctx, 3);
    if (!p) return;
    p[0] = PS3TC_GCM_SUBCHANNEL_METHOD(1, NV_MEMORY_TO_MEMORY_FORMAT_DMA_BUFFER_IN, 2);
    p[1] = (mode & 0x01) ? GCM_DMA_MEMORY_HOST_BUFFER : GCM_DMA_MEMORY_FRAME_BUFFER;
    p[2] = (mode & 0x02) ? GCM_DMA_MEMORY_HOST_BUFFER : GCM_DMA_MEMORY_FRAME_BUFFER;
    PS3TC_GCM_DEBUG_PACKET(p, 3);

    ps3tc_gcm_state_transfer_data_chunks(ctx, dstOffset, dstPitch, srcOffset, srcPitch, bytesPerRow, rowCount);
}

/* unsafe */
static inline void ps3tc_gcm_state_transfer_data_chunks_unsafe(CellGcmContextData *ctx,
                                                        uint32_t dstOffset, int32_t dstPitch,
                                                        uint32_t srcOffset, int32_t srcPitch,
                                                        uint32_t bytesPerRow, uint32_t rowCount)
{
    const int32_t MIN_PITCH = -32768;
    const int32_t MAX_PITCH =  32767;
    const uint32_t MAX_ROWS = 0x7ff;
    const uint32_t MAX_LINES = 0x3fffff;
    uint32_t colCount, rows, cols, row;
    uint32_t *p = ctx->current;
    PS3TC_GCM_DEBUG_KEEP(p);

    if ((uint32_t)srcPitch == bytesPerRow && (uint32_t)dstPitch == bytesPerRow) {
        bytesPerRow *= rowCount;
        rowCount = 1;
        srcPitch = 0;
        dstPitch = 0;
    }

    if (srcPitch < MIN_PITCH || srcPitch > MAX_PITCH || dstPitch < MIN_PITCH || dstPitch > MAX_PITCH) {
        for (row = 0; row < rowCount; row++) {
            for (colCount = bytesPerRow; colCount > 0; colCount -= cols) {
                cols = (colCount > MAX_LINES) ? MAX_LINES : colCount;

                p[0] = PS3TC_GCM_SUBCHANNEL_METHOD(1, NV_MEMORY_TO_MEMORY_FORMAT_OFFSET_IN, 8);
                p[1] = srcOffset + (bytesPerRow - colCount);
                p[2] = dstOffset + (bytesPerRow - colCount);
                p[3] = 0;
                p[4] = 0;
                p[5] = cols;
                p[6] = 1;
                p[7] = (((uint32_t)1 << 8) | 1);
                p[8] = 0;
                p += 9;
            }
            srcOffset += (uint32_t)srcPitch;
            dstOffset += (uint32_t)dstPitch;
        }
    } else {
        for (; rowCount > 0; rowCount -= rows) {
            rows = (rowCount > MAX_ROWS) ? MAX_ROWS : rowCount;

            for (colCount = bytesPerRow; colCount > 0; colCount -= cols) {
                cols = (colCount > MAX_LINES) ? MAX_LINES : colCount;

                p[0] = PS3TC_GCM_SUBCHANNEL_METHOD(1, NV_MEMORY_TO_MEMORY_FORMAT_OFFSET_IN, 8);
                p[1] = srcOffset + (bytesPerRow - colCount);
                p[2] = dstOffset + (bytesPerRow - colCount);
                p[3] = (uint32_t)srcPitch;
                p[4] = (uint32_t)dstPitch;
                p[5] = cols;
                p[6] = rows;
                p[7] = (((uint32_t)1 << 8) | 1);
                p[8] = 0;
                p += 9;
            }

            srcOffset += rows * (uint32_t)srcPitch;
            dstOffset += rows * (uint32_t)dstPitch;
        }
    }
    p[0] = PS3TC_GCM_SUBCHANNEL_METHOD(1, NV_MEMORY_TO_MEMORY_FORMAT_OFFSET_OUT, 1);
    p[1] = 0;
    p += 2;
    ctx->current = p;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, ctx->current - ps3tc_gcm_dbg_start);
}

static inline void ps3tc_gcm_state_transfer_data_unsafe(CellGcmContextData *ctx,
                                                        uint8_t mode,
                                                        uint32_t dstOffset, int32_t dstPitch,
                                                        uint32_t srcOffset, int32_t srcPitch,
                                                        uint32_t bytesPerRow, uint32_t rowCount)
{
    uint32_t *p = ctx->current;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_SUBCHANNEL_METHOD(1, NV_MEMORY_TO_MEMORY_FORMAT_DMA_BUFFER_IN, 2);
    p[1] = (mode & 0x01) ? GCM_DMA_MEMORY_HOST_BUFFER : GCM_DMA_MEMORY_FRAME_BUFFER;
    p[2] = (mode & 0x02) ? GCM_DMA_MEMORY_HOST_BUFFER : GCM_DMA_MEMORY_FRAME_BUFFER;
    ctx->current = p + 3;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 3);

    ps3tc_gcm_state_transfer_data_chunks_unsafe(ctx, dstOffset, dstPitch, srcOffset, srcPitch, bytesPerRow, rowCount);
}

/* safe — transfer_image (6-word setup + 20-word packets). */
static inline void ps3tc_gcm_state_transfer_image(CellGcmContextData *ctx,
                                                  uint8_t mode,
                                                  uint32_t dstOffset, uint32_t dstPitch,
                                                  uint32_t dstX, uint32_t dstY,
                                                  uint32_t srcOffset, uint32_t srcPitch,
                                                  uint32_t srcX, uint32_t srcY,
                                                  uint32_t width, uint32_t height,
                                                  uint32_t bytesPerPixel)
{
    const uint32_t SURFACE_MAX_DIM = 10;
    const uint32_t BLOCK_SIZE = 1 << SURFACE_MAX_DIM;
    uint32_t finalDstX, finalDstY, x, y;

    uint32_t *p = ps3tc_gcm_reserve(ctx, 6);
    if (!p) return;
    p[0] = PS3TC_GCM_SUBCHANNEL_METHOD(6, NV_MEMORY_TO_MEMORY_FORMAT_DMA_BUFFER_IN, 1);
    p[1] = (mode & 0x01) ? GCM_DMA_MEMORY_HOST_BUFFER : GCM_DMA_MEMORY_FRAME_BUFFER;
    p[2] = PS3TC_GCM_SUBCHANNEL_METHOD(3, NV_MEMORY_TO_MEMORY_FORMAT_DMA_BUFFER_OUT, 1);
    p[3] = (mode & 0x02) ? GCM_DMA_MEMORY_HOST_BUFFER : GCM_DMA_MEMORY_FRAME_BUFFER;
    p[4] = PS3TC_GCM_SUBCHANNEL_METHOD(6, NV01_IMAGE_FROM_CPU_SURFACE, 1);
    p[5] = GCM_CONTEXT_SURFACE2D;
    PS3TC_GCM_DEBUG_PACKET(p, 6);

    finalDstX = dstX + width;
    finalDstY = dstY + height;
    for (y = dstY; y < finalDstY;) {
        uint32_t dstTop = y & ~(BLOCK_SIZE - 1);
        uint32_t dstBot = dstTop + BLOCK_SIZE;
        uint32_t dstBltHeight = ((dstBot < finalDstY) ? dstBot : finalDstY) - y;

        for (x = dstX; x < finalDstX;) {
            uint32_t dstLeft = x & ~(BLOCK_SIZE - 1);
            uint32_t dstRight = dstLeft + BLOCK_SIZE;
            uint32_t dstBltWidth = ((dstRight < finalDstX) ? dstRight : finalDstX) - x;
            uint32_t dstBlockOffset = bytesPerPixel * (dstLeft & ~(BLOCK_SIZE - 1)) + dstPitch * dstTop;
            uint32_t srcBlockOffset = bytesPerPixel * (srcX + x - dstX) + srcPitch * (srcY + y - dstY);
            uint32_t safeDstBltWidth = (dstBltWidth < 16) ? 16 : (dstBltWidth + 1) & ~1;
            uint32_t destinOffset = dstOffset + dstBlockOffset;

            p = ps3tc_gcm_reserve(ctx, 20);
            if (!p) return;
            p[0] = PS3TC_GCM_SUBCHANNEL_METHOD(3, NV04_CONTEXT_SURFACES_2D_OFFSET_DESTIN, 1);
            p[1] = destinOffset;
            p[2] = PS3TC_GCM_SUBCHANNEL_METHOD(3, NV04_CONTEXT_SURFACES_2D_FORMAT, 2);
            p[3] = (bytesPerPixel == 4) ? NV04_CONTEXT_SURFACES_2D_FORMAT_A8R8G8B8 : ((bytesPerPixel == 2) ? NV04_CONTEXT_SURFACES_2D_FORMAT_X1R5G5B5_X1R5G5B5 : 0);
            p[4] = ((dstPitch << 16) | dstPitch);
            p[5] = PS3TC_GCM_SUBCHANNEL_METHOD(6, NV01_IMAGE_FROM_CPU_OPERATION, 9);
            p[6] = GCM_TRANSFER_CONVERSION_TRUNCATE;
            p[7] = (bytesPerPixel == 4) ? NV01_IMAGE_FROM_CPU_COLOR_FORMAT_A8R8G8B8 : ((bytesPerPixel == 2) ? NV01_IMAGE_FROM_CPU_COLOR_FORMAT_A1R5G5B5 : 0);
            p[8] = GCM_TRANSFER_OPERATION_SRCCOPY;
            p[9] = (((y - dstTop) << 16) | (x - dstLeft));
            p[10] = ((dstBltHeight << 16) | dstBltWidth);
            p[11] = (((y - dstTop) << 16) | (x - dstLeft));
            p[12] = ((dstBltHeight << 16) | dstBltWidth);
            p[13] = (1 << 20);
            p[14] = (1 << 20);
            p[15] = PS3TC_GCM_SUBCHANNEL_METHOD(6, NV03_SCALED_IMAGE_FROM_MEMORY_IMAGE_IN_SIZE, 4);
            p[16] = ((dstBltHeight << 16) | safeDstBltWidth);
            p[17] = (srcPitch | (GCM_TRANSFER_ORIGIN_CORNER << 16) | (GCM_TRANSFER_INTERPOLATOR_NEAREST << 24));
            p[18] = srcOffset + srcBlockOffset;
            p[19] = 0;
            PS3TC_GCM_DEBUG_PACKET(p, 20);

            x += dstBltWidth;
        }
        y += dstBltHeight;
    }
}

/* unsafe */
static inline void ps3tc_gcm_state_transfer_image_unsafe(CellGcmContextData *ctx,
                                                        uint8_t mode,
                                                        uint32_t dstOffset, uint32_t dstPitch,
                                                        uint32_t dstX, uint32_t dstY,
                                                        uint32_t srcOffset, uint32_t srcPitch,
                                                        uint32_t srcX, uint32_t srcY,
                                                        uint32_t width, uint32_t height,
                                                        uint32_t bytesPerPixel)
{
    const uint32_t SURFACE_MAX_DIM = 10;
    const uint32_t BLOCK_SIZE = 1 << SURFACE_MAX_DIM;
    uint32_t finalDstX, finalDstY, x, y;

    uint32_t *p = ctx->current;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_SUBCHANNEL_METHOD(6, NV_MEMORY_TO_MEMORY_FORMAT_DMA_BUFFER_IN, 1);
    p[1] = (mode & 0x01) ? GCM_DMA_MEMORY_HOST_BUFFER : GCM_DMA_MEMORY_FRAME_BUFFER;
    p[2] = PS3TC_GCM_SUBCHANNEL_METHOD(3, NV_MEMORY_TO_MEMORY_FORMAT_DMA_BUFFER_OUT, 1);
    p[3] = (mode & 0x02) ? GCM_DMA_MEMORY_HOST_BUFFER : GCM_DMA_MEMORY_FRAME_BUFFER;
    p[4] = PS3TC_GCM_SUBCHANNEL_METHOD(6, NV01_IMAGE_FROM_CPU_SURFACE, 1);
    p[5] = GCM_CONTEXT_SURFACE2D;
    p += 6;

    finalDstX = dstX + width;
    finalDstY = dstY + height;
    for (y = dstY; y < finalDstY;) {
        uint32_t dstTop = y & ~(BLOCK_SIZE - 1);
        uint32_t dstBot = dstTop + BLOCK_SIZE;
        uint32_t dstBltHeight = ((dstBot < finalDstY) ? dstBot : finalDstY) - y;

        for (x = dstX; x < finalDstX;) {
            uint32_t dstLeft = x & ~(BLOCK_SIZE - 1);
            uint32_t dstRight = dstLeft + BLOCK_SIZE;
            uint32_t dstBltWidth = ((dstRight < finalDstX) ? dstRight : finalDstX) - x;
            uint32_t dstBlockOffset = bytesPerPixel * (dstLeft & ~(BLOCK_SIZE - 1)) + dstPitch * dstTop;
            uint32_t srcBlockOffset = bytesPerPixel * (srcX + x - dstX) + srcPitch * (srcY + y - dstY);
            uint32_t safeDstBltWidth = (dstBltWidth < 16) ? 16 : (dstBltWidth + 1) & ~1;
            uint32_t destinOffset = dstOffset + dstBlockOffset;

            p[0] = PS3TC_GCM_SUBCHANNEL_METHOD(3, NV04_CONTEXT_SURFACES_2D_OFFSET_DESTIN, 1);
            p[1] = destinOffset;
            p[2] = PS3TC_GCM_SUBCHANNEL_METHOD(3, NV04_CONTEXT_SURFACES_2D_FORMAT, 2);
            p[3] = (bytesPerPixel == 4) ? NV04_CONTEXT_SURFACES_2D_FORMAT_A8R8G8B8 : ((bytesPerPixel == 2) ? NV04_CONTEXT_SURFACES_2D_FORMAT_X1R5G5B5_X1R5G5B5 : 0);
            p[4] = ((dstPitch << 16) | dstPitch);
            p[5] = PS3TC_GCM_SUBCHANNEL_METHOD(6, NV01_IMAGE_FROM_CPU_OPERATION, 9);
            p[6] = GCM_TRANSFER_CONVERSION_TRUNCATE;
            p[7] = (bytesPerPixel == 4) ? NV01_IMAGE_FROM_CPU_COLOR_FORMAT_A8R8G8B8 : ((bytesPerPixel == 2) ? NV01_IMAGE_FROM_CPU_COLOR_FORMAT_A1R5G5B5 : 0);
            p[8] = GCM_TRANSFER_OPERATION_SRCCOPY;
            p[9] = (((y - dstTop) << 16) | (x - dstLeft));
            p[10] = ((dstBltHeight << 16) | dstBltWidth);
            p[11] = (((y - dstTop) << 16) | (x - dstLeft));
            p[12] = ((dstBltHeight << 16) | dstBltWidth);
            p[13] = (1 << 20);
            p[14] = (1 << 20);
            p[15] = PS3TC_GCM_SUBCHANNEL_METHOD(6, NV03_SCALED_IMAGE_FROM_MEMORY_IMAGE_IN_SIZE, 4);
            p[16] = ((dstBltHeight << 16) | safeDstBltWidth);
            p[17] = (srcPitch | (GCM_TRANSFER_ORIGIN_CORNER << 16) | (GCM_TRANSFER_INTERPOLATOR_NEAREST << 24));
            p[18] = srcOffset + srcBlockOffset;
            p[19] = 0;
            p += 20;

            x += dstBltWidth;
        }
        y += dstBltHeight;
    }
    ctx->current = p;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, ctx->current - ps3tc_gcm_dbg_start);
}

/* ================================================================== *
 * Line, clip, anisotropy and notify state.
 * ================================================================== */

/* The base of the main-memory notify DMA handles: index i selects the
 * handle PS3TC_GCM_CONTEXT_DMA_NOTIFY_MAIN_0 - i, for i < 8. */
#define PS3TC_GCM_CONTEXT_DMA_NOTIFY_MAIN_0  0x6660420Fu
#define PS3TC_GCM_NOTIFY_MAIN_MAX_COUNT      8u

/* safe: LINE_WIDTH, 2 words; the width word passes through unchanged. */
static inline void ps3tc_gcm_state_line_width(CellGcmContextData *ctx, uint32_t width)
{
    uint32_t *w = ps3tc_gcm_reserve(ctx, 2);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_LINE_WIDTH, 1);
    *w   = width;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

static inline void ps3tc_gcm_state_line_width_unsafe(CellGcmContextData *ctx, uint32_t width)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_LINE_WIDTH, 1);
    ctx->current[1] = width;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe: LINE_STIPPLE_ENABLE, 2 words. */
static inline void ps3tc_gcm_state_line_stipple_enable(CellGcmContextData *ctx, uint32_t enable)
{
    uint32_t *w = ps3tc_gcm_reserve(ctx, 2);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_LINE_STIPPLE_ENABLE, 1);
    *w   = enable;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

static inline void ps3tc_gcm_state_line_stipple_enable_unsafe(CellGcmContextData *ctx, uint32_t enable)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_LINE_STIPPLE_ENABLE, 1);
    ctx->current[1] = enable;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe: LINE_STIPPLE_PATTERN, 2 words; the pattern in the high 16 bits,
 * the repeat factor in the low bits. */
static inline void ps3tc_gcm_state_line_stipple_pattern(CellGcmContextData *ctx, uint16_t pattern, uint8_t factor)
{
    uint32_t *w = ps3tc_gcm_reserve(ctx, 2);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_LINE_STIPPLE_PATTERN, 1);
    *w   = ((uint32_t)pattern << 16) | (uint32_t)factor;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

static inline void ps3tc_gcm_state_line_stipple_pattern_unsafe(CellGcmContextData *ctx, uint16_t pattern, uint8_t factor)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_LINE_STIPPLE_PATTERN, 1);
    ctx->current[1] = ((uint32_t)pattern << 16) | (uint32_t)factor;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe: the clip min/max pair (0x394/0x398, NV40TCL_DEPTH_RANGE_NEAR/FAR),
 * 3 words; min and max written as IEEE-32 bit patterns. */
static inline void ps3tc_gcm_state_clip_min_max(CellGcmContextData *ctx, f32 min, f32 max)
{
    ieee32 a, b;
    a.f = min; b.f = max;
    uint32_t *w = ps3tc_gcm_reserve(ctx, 3);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_DEPTH_RANGE_NEAR, 2);
    *w++ = a.u;
    *w   = b.u;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 3);
}

static inline void ps3tc_gcm_state_clip_min_max_unsafe(CellGcmContextData *ctx, f32 min, f32 max)
{
    ieee32 a, b;
    a.f = min; b.f = max;
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_DEPTH_RANGE_NEAR, 2);
    ctx->current[1] = a.u;
    ctx->current[2] = b.u;
    ctx->current   += 3;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 3, 3);
}

/* The anisotropic-spread word for one texture unit: spacing [2:0],
 * reduce [4], hSpacing [10:8], hReduce [12], vSpacing [18:16],
 * vReduce [20]; each field is masked to its width. */
static inline uint32_t ps3tc_gcm_aniso_spread_word(uint8_t reduceSamplesEnable, uint8_t hReduceSamplesEnable,
    uint8_t vReduceSamplesEnable, uint8_t spacingSelect, uint8_t hSpacingSelect, uint8_t vSpacingSelect)
{
    return ((uint32_t)(spacingSelect & 0x7u) << 0)
         | ((uint32_t)(reduceSamplesEnable & 0x1u) << 4)
         | ((uint32_t)(hSpacingSelect & 0x7u) << 8)
         | ((uint32_t)(hReduceSamplesEnable & 0x1u) << 12)
         | ((uint32_t)(vSpacingSelect & 0x7u) << 16)
         | ((uint32_t)(vReduceSamplesEnable & 0x1u) << 20);
}

/* safe: TEX_ANISO_SPREAD(index), 2 words. */
static inline void ps3tc_gcm_state_aniso_spread(CellGcmContextData *ctx, uint8_t index,
    uint8_t reduceSamplesEnable, uint8_t hReduceSamplesEnable, uint8_t vReduceSamplesEnable,
    uint8_t spacingSelect, uint8_t hSpacingSelect, uint8_t vSpacingSelect)
{
    uint32_t *w = ps3tc_gcm_reserve(ctx, 2);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_TEX_ANISO_SPREAD(index), 1);
    *w   = ps3tc_gcm_aniso_spread_word(reduceSamplesEnable, hReduceSamplesEnable, vReduceSamplesEnable,
                                       spacingSelect, hSpacingSelect, vSpacingSelect);
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

static inline void ps3tc_gcm_state_aniso_spread_unsafe(CellGcmContextData *ctx, uint8_t index,
    uint8_t reduceSamplesEnable, uint8_t hReduceSamplesEnable, uint8_t vReduceSamplesEnable,
    uint8_t spacingSelect, uint8_t hSpacingSelect, uint8_t vSpacingSelect)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_TEX_ANISO_SPREAD(index), 1);
    ctx->current[1] = ps3tc_gcm_aniso_spread_word(reduceSamplesEnable, hReduceSamplesEnable, vReduceSamplesEnable,
                                                  spacingSelect, hSpacingSelect, vSpacingSelect);
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe: NOTIFY with type 0, then a NOP; 4 words. */
static inline void ps3tc_gcm_state_notify(CellGcmContextData *ctx)
{
    uint32_t *w = ps3tc_gcm_reserve(ctx, 4);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_NOTIFY, 1);
    *w++ = 0;
    *w++ = PS3TC_GCM_METHOD(NV40TCL_NOP, 1);
    *w   = 0;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 4);
}

static inline void ps3tc_gcm_state_notify_unsafe(CellGcmContextData *ctx)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_NOTIFY, 1);
    ctx->current[1] = 0;
    ctx->current[2] = PS3TC_GCM_METHOD(NV40TCL_NOP, 1);
    ctx->current[3] = 0;
    ctx->current   += 4;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 4, 4);
}

/* safe: select notify slot `index` (< 8) by writing its DMA handle to the
 * notify context-DMA method (0x180); 2 words. */
static inline void ps3tc_gcm_state_notify_index(CellGcmContextData *ctx, uint32_t index)
{
    uint32_t *w = ps3tc_gcm_reserve(ctx, 2);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_DMA_NOTIFY, 1);
    *w   = PS3TC_GCM_CONTEXT_DMA_NOTIFY_MAIN_0 - index;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

static inline void ps3tc_gcm_state_notify_index_unsafe(CellGcmContextData *ctx, uint32_t index)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_DMA_NOTIFY, 1);
    ctx->current[1] = PS3TC_GCM_CONTEXT_DMA_NOTIFY_MAIN_0 - index;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* ==========================================================
 * Inline-array pointer forms.  Each writes one non-incrementing method
 * header for `count` (<= 2047) data words and hands the caller, through
 * *pointer, the address of those words in the command buffer; the caller
 * fills them before the buffer is kicked.  The draw itself (BEGIN_END and
 * the vertex-cache invalidate) is the caller's: these forms only open the
 * data packet.
 *   vertex data     -> VERTEX_DATA (0x1818), one word per 32-bit vertex word
 *   32-bit indices  -> VB_ELEMENT_U32 (0x1810), one index per word
 *   16-bit indices  -> VB_ELEMENT_U16 (0x180c), two indices per word
 * The safe forms reserve count + 1 words; when the ring is full and the
 * callback refuses, nothing is written and *pointer is set to NULL.
 * ========================================================== */
#define PS3TC_GCM_METHOD_NI(m, n) (PS3TC_GCM_METHOD((m), (n)) | 0x40000000u)

static inline void ps3tc_gcm_inline_pointer_unsafe(CellGcmContextData *ctx, uint32_t method,
                                                   uint32_t count, void **pointer)
{
    ctx->current[0] = PS3TC_GCM_METHOD_NI(method, count);
    *pointer        = (void *)(ctx->current + 1);
    ctx->current   += 1u + count;
    PS3TC_GCM_DEBUG_HEADER(ctx->current - (1u + count), 1u + count);   /* payload filled later */
}

static inline void ps3tc_gcm_inline_pointer(CellGcmContextData *ctx, uint32_t method,
                                            uint32_t count, void **pointer)
{
    uint32_t *w = ps3tc_gcm_reserve(ctx, count + 1u);
    if (!w) { *pointer = 0; return; }
    w[0]     = PS3TC_GCM_METHOD_NI(method, count);
    *pointer = (void *)(w + 1);
    PS3TC_GCM_DEBUG_HEADER(w, count + 1u);   /* payload filled later */
}

/* Aligned pointer forms: first pad with 1 to 3 zero (NOP) words so the
 * data words start on a 16-byte boundary, then the pointer form.  `count`
 * should be a multiple of 4.  The safe forms reserve count + 4 words (the
 * most padding plus the header) up front, so they refuse as a whole. */
static inline void ps3tc_gcm_inline_aligned_pointer_unsafe(CellGcmContextData *ctx, uint32_t method,
                                                           uint32_t count, void **pointer)
{
    uint32_t pad = 4u - ((((uint32_t)(uintptr_t)(void *)ctx->current + 4u) & 15u) >> 2);
    if (pad != 4u)
        for (uint32_t i = 0; i < pad; i++)
            *ctx->current++ = 0;
    ps3tc_gcm_inline_pointer_unsafe(ctx, method, count, pointer);
}

static inline void ps3tc_gcm_inline_aligned_pointer(CellGcmContextData *ctx, uint32_t method,
                                                    uint32_t count, void **pointer)
{
    uint32_t *w = ps3tc_gcm_reserve(ctx, count + 4u);
    if (!w) { *pointer = 0; return; }
    ctx->current = w;   /* room is there; emit from the reserved start */
    ps3tc_gcm_inline_aligned_pointer_unsafe(ctx, method, count, pointer);
}

static inline void ps3tc_gcm_state_draw_inline_array_pointer(CellGcmContextData *ctx, uint32_t count, void **pointer)
{ ps3tc_gcm_inline_pointer(ctx, NV40TCL_VERTEX_DATA, count, pointer); }
static inline void ps3tc_gcm_state_draw_inline_array_pointer_unsafe(CellGcmContextData *ctx, uint32_t count, void **pointer)
{ ps3tc_gcm_inline_pointer_unsafe(ctx, NV40TCL_VERTEX_DATA, count, pointer); }
static inline void ps3tc_gcm_state_draw_inline_index_array32_pointer(CellGcmContextData *ctx, uint32_t count, void **pointer)
{ ps3tc_gcm_inline_pointer(ctx, NV40TCL_VB_ELEMENT_U32, count, pointer); }
static inline void ps3tc_gcm_state_draw_inline_index_array32_pointer_unsafe(CellGcmContextData *ctx, uint32_t count, void **pointer)
{ ps3tc_gcm_inline_pointer_unsafe(ctx, NV40TCL_VB_ELEMENT_U32, count, pointer); }
static inline void ps3tc_gcm_state_draw_inline_index_array16_pointer(CellGcmContextData *ctx, uint32_t count, void **pointer)
{ ps3tc_gcm_inline_pointer(ctx, NV40TCL_VB_ELEMENT_U16, count, pointer); }
static inline void ps3tc_gcm_state_draw_inline_index_array16_pointer_unsafe(CellGcmContextData *ctx, uint32_t count, void **pointer)
{ ps3tc_gcm_inline_pointer_unsafe(ctx, NV40TCL_VB_ELEMENT_U16, count, pointer); }

static inline void ps3tc_gcm_state_draw_inline_array_aligned_pointer(CellGcmContextData *ctx, uint32_t count, void **pointer)
{ ps3tc_gcm_inline_aligned_pointer(ctx, NV40TCL_VERTEX_DATA, count, pointer); }
static inline void ps3tc_gcm_state_draw_inline_array_aligned_pointer_unsafe(CellGcmContextData *ctx, uint32_t count, void **pointer)
{ ps3tc_gcm_inline_aligned_pointer_unsafe(ctx, NV40TCL_VERTEX_DATA, count, pointer); }
static inline void ps3tc_gcm_state_draw_inline_index_array32_aligned_pointer(CellGcmContextData *ctx, uint32_t count, void **pointer)
{ ps3tc_gcm_inline_aligned_pointer(ctx, NV40TCL_VB_ELEMENT_U32, count, pointer); }
static inline void ps3tc_gcm_state_draw_inline_index_array32_aligned_pointer_unsafe(CellGcmContextData *ctx, uint32_t count, void **pointer)
{ ps3tc_gcm_inline_aligned_pointer_unsafe(ctx, NV40TCL_VB_ELEMENT_U32, count, pointer); }
static inline void ps3tc_gcm_state_draw_inline_index_array16_aligned_pointer(CellGcmContextData *ctx, uint32_t count, void **pointer)
{ ps3tc_gcm_inline_aligned_pointer(ctx, NV40TCL_VB_ELEMENT_U16, count, pointer); }
static inline void ps3tc_gcm_state_draw_inline_index_array16_aligned_pointer_unsafe(CellGcmContextData *ctx, uint32_t count, void **pointer)
{ ps3tc_gcm_inline_aligned_pointer_unsafe(ctx, NV40TCL_VB_ELEMENT_U16, count, pointer); }

/* ==========================================================
 * Report transfer.  SetTransferReportData copies `count` report entries
 * (16 bytes each) starting at report `index` to main memory at `offset`
 * (an offset in the mapped host buffer), with the memory-to-memory copy
 * engine on subchannel 1, 14 words:
 *   DMA_BUFFER_IN x2: the report context DMA (0x66626660) in, the host
 *     buffer (0xFEED0001) out;
 *   OFFSET_IN x8: in = index * 16, out = offset, pitches 0, line length
 *     count * 16, line count 1, format 1 in / 1 out, no notify;
 *   OFFSET_OUT = 0 (resets the output offset afterwards).
 * The safe form reserves all 14 words at once.
 * ========================================================== */
static inline void ps3tc_gcm_transfer_report_data_words(uint32_t *p, uint32_t offset, uint32_t index, uint32_t count)
{
    p[0]  = PS3TC_GCM_SUBCHANNEL_METHOD(1, NV_MEMORY_TO_MEMORY_FORMAT_DMA_BUFFER_IN, 2);
    p[1]  = 0x66626660u;
    p[2]  = 0xFEED0001u;
    p[3]  = PS3TC_GCM_SUBCHANNEL_METHOD(1, NV_MEMORY_TO_MEMORY_FORMAT_OFFSET_IN, 8);
    p[4]  = index * 16u;
    p[5]  = offset;
    p[6]  = 0;
    p[7]  = 0;
    p[8]  = count * 16u;
    p[9]  = 1;
    p[10] = (1u << 8) | 1u;
    p[11] = 0;
    p[12] = PS3TC_GCM_SUBCHANNEL_METHOD(1, NV_MEMORY_TO_MEMORY_FORMAT_OFFSET_OUT, 1);
    p[13] = 0;
}

static inline void ps3tc_gcm_state_transfer_report_data(CellGcmContextData *ctx, uint32_t offset,
                                                        uint32_t index, uint32_t count)
{
    uint32_t *p = ps3tc_gcm_reserve(ctx, 14);
    if (!p) return;
    PS3TC_GCM_DEBUG_KEEP(p);
    ps3tc_gcm_transfer_report_data_words(p, offset, index, count);
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 14);
}

static inline void ps3tc_gcm_state_transfer_report_data_unsafe(CellGcmContextData *ctx, uint32_t offset,
                                                               uint32_t index, uint32_t count)
{
    ps3tc_gcm_transfer_report_data_words(ctx->current, offset, index, count);
    ctx->current += 14;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 14, 14);
}

/* unsafe time stamp: QUERY_GET with type 1 (time stamp) at byte offset
 * index * 16, 2 words; the safe form is cellGcmSetTimeStamp in
 * <cell/gcm/gcm_command_c.h>. */
static inline void ps3tc_gcm_state_time_stamp_unsafe(CellGcmContextData *ctx, uint32_t index)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_QUERY_GET, 1);
    ctx->current[1] = ((uint32_t)1u << 24) | (index * 0x10u);
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* Performance-monitor trigger: WAIT_FOR_IDLE 0, then PM_TRIGGER 1 (4 words). */
static inline void ps3tc_gcm_state_perf_mon_trigger(CellGcmContextData *ctx)
{
    uint32_t *w = ps3tc_gcm_reserve(ctx, 4);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    w[0] = PS3TC_GCM_METHOD(NV40TCL_WAIT_FOR_IDLE, 1);
    w[1] = 0;
    w[2] = PS3TC_GCM_METHOD(0x00000140u, 1);   /* PM_TRIGGER */
    w[3] = 1;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 4);
}

static inline void ps3tc_gcm_state_perf_mon_trigger_unsafe(CellGcmContextData *ctx)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_WAIT_FOR_IDLE, 1);
    ctx->current[1] = 0;
    ctx->current[2] = PS3TC_GCM_METHOD(0x00000140u, 1);   /* PM_TRIGGER */
    ctx->current[3] = 1;
    ctx->current   += 4;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 4, 4);
}

/* Performance-monitor markers: a non-incrementing NOP packet whose payload
 * the performance tools read.  Marker and push carry a string:
 *   NOP(non-incrementing, count W + 1), tag, then the string in W words
 *   (W = (strlen + 3) / 4, big-endian bytes, the last word zero-padded);
 * pop carries the tag alone (2 words).  Tags: 0x68750001 marker,
 * 0x68750002 push, 0x68750003 pop.  The safe forms reserve W + 2 words. */
static inline uint32_t ps3tc_gcm_pm_strlen(const char *s)
{
    uint32_t n = 0;
    while (s[n]) n++;
    return n;
}

/* Header, tag, then the n string bytes packed big-endian into
 * (n + 3) / 4 words, the bytes after the string zero. */
static inline uint32_t ps3tc_gcm_pm_marker_write(uint32_t *w, uint32_t tag, const char *s, uint32_t n)
{
    const uint32_t words = (n + 3u) / 4u;
    w[0] = PS3TC_GCM_METHOD_NI(NV40TCL_NOP, words + 1u);
    w[1] = tag;
    for (uint32_t i = 0; i < words; i++) w[2u + i] = 0;
    for (uint32_t i = 0; i < n; i++)
        w[2u + i / 4u] |= (uint32_t)(uint8_t)s[i] << (24u - 8u * (i % 4u));
    return words + 2u;
}

static inline void ps3tc_gcm_pm_marker(CellGcmContextData *ctx, uint32_t tag, const char *s)
{
    const uint32_t n = ps3tc_gcm_pm_strlen(s);
    uint32_t *w = ps3tc_gcm_reserve(ctx, (n + 3u) / 4u + 2u);
    if (!w) return;
    ps3tc_gcm_pm_marker_write(w, tag, s, n);
    PS3TC_GCM_DEBUG_PACKET(w, (n + 3u) / 4u + 2u);
}

static inline void ps3tc_gcm_pm_marker_unsafe(CellGcmContextData *ctx, uint32_t tag, const char *s)
{
    PS3TC_GCM_DEBUG_KEEP(ctx->current);
    ctx->current += ps3tc_gcm_pm_marker_write(ctx->current, tag, s, ps3tc_gcm_pm_strlen(s));
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, ctx->current - ps3tc_gcm_dbg_start);
}

static inline void ps3tc_gcm_state_perf_mon_marker(CellGcmContextData *ctx, const char *s)
{ ps3tc_gcm_pm_marker(ctx, 0x68750001u, s); }
static inline void ps3tc_gcm_state_perf_mon_marker_unsafe(CellGcmContextData *ctx, const char *s)
{ ps3tc_gcm_pm_marker_unsafe(ctx, 0x68750001u, s); }
static inline void ps3tc_gcm_state_perf_mon_push_marker(CellGcmContextData *ctx, const char *s)
{ ps3tc_gcm_pm_marker(ctx, 0x68750002u, s); }
static inline void ps3tc_gcm_state_perf_mon_push_marker_unsafe(CellGcmContextData *ctx, const char *s)
{ ps3tc_gcm_pm_marker_unsafe(ctx, 0x68750002u, s); }

static inline void ps3tc_gcm_state_perf_mon_pop_marker(CellGcmContextData *ctx)
{
    uint32_t *w = ps3tc_gcm_reserve(ctx, 2);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    w[0] = PS3TC_GCM_METHOD_NI(NV40TCL_NOP, 1);
    w[1] = 0x68750003u;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

static inline void ps3tc_gcm_state_perf_mon_pop_marker_unsafe(CellGcmContextData *ctx)
{
    ctx->current[0] = PS3TC_GCM_METHOD_NI(NV40TCL_NOP, 1);
    ctx->current[1] = 0x68750003u;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* ---- methods <rsx/nv40.h> does not name, for the writers below ---- */
#define PS3TC_NV40TCL_VERTEX_DATA_BASE_OFFSET        0x00001738u   /* + BASE_INDEX at 0x173c */
#define PS3TC_NV40TCL_VTX_ATTR_1F(i)                 (0x00001e40u + 4u * (uint32_t)(i))
#define PS3TC_NV40TCL_NO_PARANOID_TEXTURE_FETCHES    0x00001fe8u
#define PS3TC_GCM_USER_COMMAND_METHOD                0x00000b00u   /* on subchannel 7 */

static inline uint32_t ps3tc_gcm_float_bits(float f)
{
    union { float f; uint32_t u; } c;
    c.f = f;
    return c.u;
}

/* safe - transfer_location (TRANSFER_LOCATION (DMA_IMAGE_DESTIN on subchannel 3, 2 words)). */
static inline void ps3tc_gcm_state_transfer_location(CellGcmContextData *ctx, uint32_t location)
{
    uint32_t *p = ps3tc_gcm_reserve(ctx, 2);
    if (!p) return;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_SUBCHANNEL_METHOD(3, NV04_CONTEXT_SURFACES_2D_DMA_IMAGE_DESTIN, 1);
    p[1] = GCM_DMA_MEMORY_FRAME_BUFFER + location;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_transfer_location_unsafe(CellGcmContextData *ctx, uint32_t location)
{
    ctx->current[0] = PS3TC_GCM_SUBCHANNEL_METHOD(3, NV04_CONTEXT_SURFACES_2D_DMA_IMAGE_DESTIN, 1);
    ctx->current[1] = GCM_DMA_MEMORY_FRAME_BUFFER + location;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe - vertex_program_register_count (TRANSFORM_TIMEOUT count=1, 2 words: 32 or 48 registers). */
static inline void ps3tc_gcm_state_vertex_program_register_count(CellGcmContextData *ctx, uint32_t registerCount)
{
    uint32_t *p = ps3tc_gcm_reserve(ctx, 2);
    if (!p) return;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_METHOD(NV40TCL_TRANSFORM_TIMEOUT, 1);
    p[1] = (registerCount <= 32u) ? 0x0020ffffu : 0x0030ffffu;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_vertex_program_register_count_unsafe(CellGcmContextData *ctx, uint32_t registerCount)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_TRANSFORM_TIMEOUT, 1);
    ctx->current[1] = (registerCount <= 32u) ? 0x0020ffffu : 0x0030ffffu;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe - vertex_data_base (VERTEX_DATA_BASE_OFFSET/INDEX count=2, 3 words). */
static inline void ps3tc_gcm_state_vertex_data_base(CellGcmContextData *ctx, uint32_t baseOffset, uint32_t baseIndex)
{
    uint32_t *p = ps3tc_gcm_reserve(ctx, 3);
    if (!p) return;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_METHOD(PS3TC_NV40TCL_VERTEX_DATA_BASE_OFFSET, 2);
    p[1] = baseOffset;
    p[2] = baseIndex;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 3);
}

/* unsafe */
static inline void ps3tc_gcm_state_vertex_data_base_unsafe(CellGcmContextData *ctx, uint32_t baseOffset, uint32_t baseIndex)
{
    ctx->current[0] = PS3TC_GCM_METHOD(PS3TC_NV40TCL_VERTEX_DATA_BASE_OFFSET, 2);
    ctx->current[1] = baseOffset;
    ctx->current[2] = baseIndex;
    ctx->current   += 3;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 3, 3);
}

/* safe - user_command (user command on subchannel 7, 2 words). */
static inline void ps3tc_gcm_state_user_command(CellGcmContextData *ctx, uint32_t cause)
{
    uint32_t *p = ps3tc_gcm_reserve(ctx, 2);
    if (!p) return;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_SUBCHANNEL_METHOD(7, PS3TC_GCM_USER_COMMAND_METHOD, 1);
    p[1] = cause;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_user_command_unsafe(CellGcmContextData *ctx, uint32_t cause)
{
    ctx->current[0] = PS3TC_GCM_SUBCHANNEL_METHOD(7, PS3TC_GCM_USER_COMMAND_METHOD, 1);
    ctx->current[1] = cause;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe - write_back_end_label_for_conditional (SEMAPHORE_OFFSET + BACKENDWRITE_RELEASE + WAIT_FOR_IDLE, 6 words). */
static inline void ps3tc_gcm_state_write_back_end_label_for_conditional(CellGcmContextData *ctx, uint8_t index, uint32_t value)
{
    uint32_t *p = ps3tc_gcm_reserve(ctx, 6);
    if (!p) return;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_METHOD(NV40TCL_SEMAPHORE_OFFSET, 1);
    p[1] = (uint32_t)index << 4;
    p[2] = PS3TC_GCM_METHOD(NV40TCL_SEMAPHORE_BACKENDWRITE_RELEASE, 1);
    p[3] = (value & 0xff00ff00u) | ((value >> 16) & 0xffu) | ((value & 0xffu) << 16);
    p[4] = PS3TC_GCM_METHOD(NV40TCL_WAIT_FOR_IDLE, 1);
    p[5] = 0;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 6);
}

/* unsafe */
static inline void ps3tc_gcm_state_write_back_end_label_for_conditional_unsafe(CellGcmContextData *ctx, uint8_t index, uint32_t value)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_SEMAPHORE_OFFSET, 1);
    ctx->current[1] = (uint32_t)index << 4;
    ctx->current[2] = PS3TC_GCM_METHOD(NV40TCL_SEMAPHORE_BACKENDWRITE_RELEASE, 1);
    ctx->current[3] = (value & 0xff00ff00u) | ((value >> 16) & 0xffu) | ((value & 0xffu) << 16);
    ctx->current[4] = PS3TC_GCM_METHOD(NV40TCL_WAIT_FOR_IDLE, 1);
    ctx->current[5] = 0;
    ctx->current   += 6;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 6, 6);
}

/* safe - write_texture_label_for_conditional (SEMAPHORE_OFFSET + TEXTUREREAD_RELEASE + WAIT_FOR_IDLE, 6 words). */
static inline void ps3tc_gcm_state_write_texture_label_for_conditional(CellGcmContextData *ctx, uint8_t index, uint32_t value)
{
    uint32_t *p = ps3tc_gcm_reserve(ctx, 6);
    if (!p) return;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_METHOD(NV40TCL_SEMAPHORE_OFFSET, 1);
    p[1] = (uint32_t)index << 4;
    p[2] = PS3TC_GCM_METHOD(NV40TCL_SEMAPHORE_TEXTUREREAD_RELEASE, 1);
    p[3] = value;
    p[4] = PS3TC_GCM_METHOD(NV40TCL_WAIT_FOR_IDLE, 1);
    p[5] = 0;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 6);
}

/* unsafe */
static inline void ps3tc_gcm_state_write_texture_label_for_conditional_unsafe(CellGcmContextData *ctx, uint8_t index, uint32_t value)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_SEMAPHORE_OFFSET, 1);
    ctx->current[1] = (uint32_t)index << 4;
    ctx->current[2] = PS3TC_GCM_METHOD(NV40TCL_SEMAPHORE_TEXTUREREAD_RELEASE, 1);
    ctx->current[3] = value;
    ctx->current[4] = PS3TC_GCM_METHOD(NV40TCL_WAIT_FOR_IDLE, 1);
    ctx->current[5] = 0;
    ctx->current   += 6;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 6, 6);
}

/* safe - vertex_data_1f (VTX_ATTR_1F(index) count=1, 2 words: X = v (Y, Z, W take 0, 0, 1)). */
static inline void ps3tc_gcm_state_vertex_data_1f(CellGcmContextData *ctx, uint8_t index, float v)
{
    uint32_t *p = ps3tc_gcm_reserve(ctx, 2);
    if (!p) return;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_METHOD(PS3TC_NV40TCL_VTX_ATTR_1F(index), 1);
    p[1] = ps3tc_gcm_float_bits(v);
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_vertex_data_1f_unsafe(CellGcmContextData *ctx, uint8_t index, float v)
{
    ctx->current[0] = PS3TC_GCM_METHOD(PS3TC_NV40TCL_VTX_ATTR_1F(index), 1);
    ctx->current[1] = ps3tc_gcm_float_bits(v);
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* safe - no_paranoid_texture_fetches (NO_PARANOID_TEXTURE_FETCHES count=1, 2 words). */
static inline void ps3tc_gcm_state_no_paranoid_texture_fetches(CellGcmContextData *ctx, uint16_t samplerMask)
{
    uint32_t *p = ps3tc_gcm_reserve(ctx, 2);
    if (!p) return;
    PS3TC_GCM_DEBUG_KEEP(p);
    p[0] = PS3TC_GCM_METHOD(PS3TC_NV40TCL_NO_PARANOID_TEXTURE_FETCHES, 1);
    p[1] = samplerMask;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe */
static inline void ps3tc_gcm_state_no_paranoid_texture_fetches_unsafe(CellGcmContextData *ctx, uint16_t samplerMask)
{
    ctx->current[0] = PS3TC_GCM_METHOD(PS3TC_NV40TCL_NO_PARANOID_TEXTURE_FETCHES, 1);
    ctx->current[1] = samplerMask;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* ---- Pointer / AlignedPointer writers: the header, then a data area the
 * caller fills through the returned pointer (the writer leaves it as is).
 * The AlignedPointer forms first write NOP words (0) so the data area starts
 * on a 16-byte boundary.  Debug checks (CELL_GCM_DEBUG) see the complete
 * packets the writer finished and only the header of the packet whose data
 * the caller fills; the NOP pad is not reported (padding).  A safe form that
 * is refused writes nothing and sets *pointer to NULL. ---- */

/* The 10 header words of an inline transfer of n words to dstOffset; the
 * colour data method takes n rounded up to even. */
static inline void ps3tc_gcm_inline_transfer_header(uint32_t *w, uint32_t dstOffset, uint32_t n)
{
    w[0] = PS3TC_GCM_SUBCHANNEL_METHOD(3, NV04_CONTEXT_SURFACES_2D_OFFSET_DESTIN, 1);
    w[1] = dstOffset & ~0x3fu;
    w[2] = PS3TC_GCM_SUBCHANNEL_METHOD(3, NV04_CONTEXT_SURFACES_2D_FORMAT, 2);
    w[3] = NV04_CONTEXT_SURFACES_2D_FORMAT_Y32;
    w[4] = (0x1000u << 16) | 0x1000u;
    w[5] = PS3TC_GCM_SUBCHANNEL_METHOD(5, NV01_IMAGE_FROM_CPU_POINT, 3);
    w[6] = (dstOffset & 0x3fu) >> 2;
    w[7] = (1u << 16) | n;
    w[8] = (1u << 16) | n;
    w[9] = PS3TC_GCM_SUBCHANNEL_METHOD(5, NV01_IMAGE_FROM_CPU_COLOR(0), (n + 1u) & ~1u);
}

/* NOP words that bring w + lead (lead = header words before the data) to a
 * 16-byte boundary. */
static inline uint32_t ps3tc_gcm_align_pad(const uint32_t *w, uint32_t lead)
{
    return (4u - (((uint32_t)((uintptr_t)w >> 2) + lead) & 3u)) & 3u;
}

/* Reserve pad + total words where pad aligns the data (lead words in).  The
 * pad is chosen for the current position and the reservation asks for that
 * pad + total; if the callback moved current, the pad is chosen again for
 * the new position and the command must fit there (refused otherwise).  This
 * is conservative: a callback that makes room only for the new position's
 * smaller pad + total is refused, because the room asked of it was the
 * original request.  Returns the start, sets *padp and leaves current after
 * the command; NULL when refused (current then where the callback, if any,
 * left it). */
static inline uint32_t *ps3tc_gcm_reserve_aligned(CellGcmContextData *ctx, uint32_t lead, uint32_t total,
                                                  uint32_t *padp)
{
    uint32_t pad = ps3tc_gcm_align_pad(ctx->current, lead);
    uint32_t *p = ps3tc_gcm_reserve(ctx, pad + total);
    if (!p) return 0;
    const uint32_t pad2 = ps3tc_gcm_align_pad(p, lead);
    if (pad2 != pad) {
        if (pad2 > pad && (uint32_t)(ctx->end - p) < pad2 + total) { ctx->current = p; return 0; }
        pad = pad2;
    }
    ctx->current = p + pad + total;
    *padp = pad;
    return p;
}

/* safe - inline_transfer_pointer (10 header words + n rounded up to even). */
static inline void ps3tc_gcm_state_inline_transfer_pointer(CellGcmContextData *ctx, uint32_t offset,
                                                           uint32_t count, void **pointer)
{
    const uint32_t total = 10u + ((count + 1u) & ~1u);
    uint32_t *p = ps3tc_gcm_reserve(ctx, total);
    if (!p) { *pointer = 0; return; }
    ps3tc_gcm_inline_transfer_header(p, offset, count);
    *pointer = p + 10;
    PS3TC_GCM_DEBUG_PACKET(p, 9);                    /* the three complete set-up packets */
    PS3TC_GCM_DEBUG_HEADER(p + 9, total - 9);        /* the colour packet: data filled later */
}

/* unsafe */
static inline void ps3tc_gcm_state_inline_transfer_pointer_unsafe(CellGcmContextData *ctx, uint32_t offset,
                                                                  uint32_t count, void **pointer)
{
    const uint32_t total = 10u + ((count + 1u) & ~1u);
    uint32_t *p = ctx->current;
    ps3tc_gcm_inline_transfer_header(p, offset, count);
    *pointer = p + 10;
    ctx->current += total;
    PS3TC_GCM_DEBUG_PACKET(p, 9);
    PS3TC_GCM_DEBUG_HEADER(p + 9, total - 9);
}

/* safe - inline_transfer_aligned_pointer (0-3 NOPs, then as the Pointer form). */
static inline void ps3tc_gcm_state_inline_transfer_aligned_pointer(CellGcmContextData *ctx, uint32_t offset,
                                                                   uint32_t count, void **pointer)
{
    const uint32_t total = 10u + ((count + 1u) & ~1u);
    uint32_t pad;
    uint32_t *p = ps3tc_gcm_reserve_aligned(ctx, 10u, total, &pad);
    if (!p) { *pointer = 0; return; }
    for (uint32_t i = 0; i < pad; i++) p[i] = 0;
    ps3tc_gcm_inline_transfer_header(p + pad, offset, count);
    *pointer = p + pad + 10;
    PS3TC_GCM_DEBUG_PACKET(p + pad, 9);
    PS3TC_GCM_DEBUG_HEADER(p + pad + 9, total - 9);
}

/* unsafe */
static inline void ps3tc_gcm_state_inline_transfer_aligned_pointer_unsafe(CellGcmContextData *ctx, uint32_t offset,
                                                                          uint32_t count, void **pointer)
{
    const uint32_t total = 10u + ((count + 1u) & ~1u);
    uint32_t *p = ctx->current;
    const uint32_t pad = ps3tc_gcm_align_pad(p, 10u);
    for (uint32_t i = 0; i < pad; i++) p[i] = 0;
    ps3tc_gcm_inline_transfer_header(p + pad, offset, count);
    *pointer = p + pad + 10;
    ctx->current = p + pad + total;
    PS3TC_GCM_DEBUG_PACKET(p + pad, 9);
    PS3TC_GCM_DEBUG_HEADER(p + pad + 9, total - 9);
}

/* safe - set_inline_transfer (the Pointer form, then the words copied in and
 * a zero pad word for an odd count; the destination location is whatever
 * was set last, e.g. by cellGcmSetTransferLocation). */
static inline void ps3tc_gcm_state_set_inline_transfer(CellGcmContextData *ctx, uint32_t dstOffset,
                                                       const void *srcAdr, uint32_t sizeInWords)
{
    const uint32_t total = 10u + ((sizeInWords + 1u) & ~1u);
    uint32_t *p = ps3tc_gcm_reserve(ctx, total);
    if (!p) return;
    ps3tc_gcm_inline_transfer_header(p, dstOffset, sizeInWords);
    const uint32_t *s = (const uint32_t *)srcAdr;
    for (uint32_t i = 0; i < sizeInWords; i++) p[10 + i] = s[i];
    if (sizeInWords & 1u) p[10 + sizeInWords] = 0;
    PS3TC_GCM_DEBUG_PACKET(p, total);                /* the completed span, once */
}

/* unsafe */
static inline void ps3tc_gcm_state_set_inline_transfer_unsafe(CellGcmContextData *ctx, uint32_t dstOffset,
                                                              const void *srcAdr, uint32_t sizeInWords)
{
    const uint32_t total = 10u + ((sizeInWords + 1u) & ~1u);
    uint32_t *p = ctx->current;
    ps3tc_gcm_inline_transfer_header(p, dstOffset, sizeInWords);
    const uint32_t *s = (const uint32_t *)srcAdr;
    for (uint32_t i = 0; i < sizeInWords; i++) p[10 + i] = s[i];
    if (sizeInWords & 1u) p[10 + sizeInWords] = 0;
    ctx->current += total;
    PS3TC_GCM_DEBUG_PACKET(p, total);
}

/* VP_UPLOAD_CONST_ID count = words + 1: the start register, then the words. */
#define PS3TC_GCM_VP_CONST_POINTER_BODY(p, start, words, pointer)          \
    do {                                                                   \
        (p)[0] = PS3TC_GCM_METHOD(NV40TCL_VP_UPLOAD_CONST_ID, (words) + 1u); \
        (p)[1] = (start);                                                  \
        *(pointer) = (p) + 2;                                              \
    } while (0)

/* safe - vertex_program_constants_pointer (count + 2 words, no splitting). */
static inline void ps3tc_gcm_state_vertex_program_constants_pointer(CellGcmContextData *ctx, uint32_t start,
                                                                    uint32_t count, void **pointer)
{
    uint32_t *p = ps3tc_gcm_reserve(ctx, count + 2u);
    if (!p) { *pointer = 0; return; }
    PS3TC_GCM_VP_CONST_POINTER_BODY(p, start, count, pointer);
    PS3TC_GCM_DEBUG_HEADER(p, count + 2u);           /* data filled later */
}

/* unsafe */
static inline void ps3tc_gcm_state_vertex_program_constants_pointer_unsafe(CellGcmContextData *ctx, uint32_t start,
                                                                           uint32_t count, void **pointer)
{
    uint32_t *p = ctx->current;
    PS3TC_GCM_VP_CONST_POINTER_BODY(p, start, count, pointer);
    ctx->current += count + 2u;
    PS3TC_GCM_DEBUG_HEADER(p, count + 2u);
}

/* safe - vertex_program_constants_aligned_pointer (0-3 NOPs, then as above). */
static inline void ps3tc_gcm_state_vertex_program_constants_aligned_pointer(CellGcmContextData *ctx, uint32_t start,
                                                                            uint32_t count, void **pointer)
{
    uint32_t pad;
    uint32_t *p = ps3tc_gcm_reserve_aligned(ctx, 2u, count + 2u, &pad);
    if (!p) { *pointer = 0; return; }
    for (uint32_t i = 0; i < pad; i++) p[i] = 0;
    PS3TC_GCM_VP_CONST_POINTER_BODY(p + pad, start, count, pointer);
    PS3TC_GCM_DEBUG_HEADER(p + pad, count + 2u);
}

/* unsafe */
static inline void ps3tc_gcm_state_vertex_program_constants_aligned_pointer_unsafe(CellGcmContextData *ctx, uint32_t start,
                                                                                   uint32_t count, void **pointer)
{
    uint32_t *p = ctx->current;
    const uint32_t pad = ps3tc_gcm_align_pad(p, 2u);
    for (uint32_t i = 0; i < pad; i++) p[i] = 0;
    PS3TC_GCM_VP_CONST_POINTER_BODY(p + pad, start, count, pointer);
    ctx->current = p + pad + count + 2u;
    PS3TC_GCM_DEBUG_HEADER(p + pad, count + 2u);
}

/* The parameter-block forms: constCount registers of 4 words each. */
static inline void ps3tc_gcm_state_vertex_program_parameter_block_pointer(CellGcmContextData *ctx, uint32_t baseConst,
                                                                          uint32_t constCount, void **pointer)
{
    ps3tc_gcm_state_vertex_program_constants_pointer(ctx, baseConst, constCount * 4u, pointer);
}
static inline void ps3tc_gcm_state_vertex_program_parameter_block_pointer_unsafe(CellGcmContextData *ctx, uint32_t baseConst,
                                                                                 uint32_t constCount, void **pointer)
{
    ps3tc_gcm_state_vertex_program_constants_pointer_unsafe(ctx, baseConst, constCount * 4u, pointer);
}
static inline void ps3tc_gcm_state_vertex_program_parameter_block_aligned_pointer(CellGcmContextData *ctx, uint32_t baseConst,
                                                                                  uint32_t constCount, void **pointer)
{
    ps3tc_gcm_state_vertex_program_constants_aligned_pointer(ctx, baseConst, constCount * 4u, pointer);
}
static inline void ps3tc_gcm_state_vertex_program_parameter_block_aligned_pointer_unsafe(CellGcmContextData *ctx, uint32_t baseConst,
                                                                                         uint32_t constCount, void **pointer)
{
    ps3tc_gcm_state_vertex_program_constants_aligned_pointer_unsafe(ctx, baseConst, constCount * 4u, pointer);
}

#ifdef __cplusplus
}
#endif

#endif /* PS3TC_CELL_GCM_STATE_NATIVE_H */
