/*
 * PS3 Custom Toolchain — <cell/gcm/gcm_tex_bridge.h>
 *
 * Native RSX command emitter for the cellGcmSetTexture /
 * cellGcmSetTextureControl / cellGcmSetTextureFilter /
 * cellGcmSetTextureAddress surface.  Replaces the rsxLoadTexture /
 * rsxTextureControl / rsxTextureFilter / rsxTextureWrapMode forwarders
 * that previously lived in gcm_command_c.h — the bit-packing logic is
 * identical (copied from PSL1GHT commands_impl.h which is already on
 * the wire), we just drop the C function-call layer and its OPD/PRX
 * quirks so the emitters inline into the caller.
 *
 * FIFO reservation + callback invocation is shared with gcm_cg_bridge.h
 * via #include below — ps3tc_gcm_reserve / ps3tc_gcm_invoke_callback /
 * PS3TC_GCM_METHOD all come from there, single source of truth.
 *
 * Trace gated by the same PS3TC_GCM_CG_BRIDGE_TRACE flag as the cg
 * bridge — one Makefile -D enables both wire-level traces when you
 * need to diff FIFO output against the old forwarder version.
 */

#ifndef PS3TC_CELL_GCM_TEX_BRIDGE_H
#define PS3TC_CELL_GCM_TEX_BRIDGE_H

#include <stdint.h>
#include <rsx/gcm_sys.h>   /* gcmTexture / gcmContextData + GCM_LOCATION_* */
#include <rsx/nv40.h>      /* NV40TCL_TEX_* method IDs + field shifts */

/* Pulls in ps3tc_gcm_reserve, ps3tc_gcm_invoke_callback, PS3TC_GCM_METHOD
 * — see the comment block at the top of gcm_cg_bridge.h for why the
 * callback must go through the asm-wrapped noinline helper. */
#include <cell/gcm/gcm_cg_bridge.h>

#ifdef __cplusplus
extern "C" {
#endif

#if PS3TC_GCM_CG_BRIDGE_TRACE
#  define PS3TC_TEX_TRACE(...) do { printf("[tex_bridge] " __VA_ARGS__); fflush(stdout); } while (0)
#else
#  define PS3TC_TEX_TRACE(...) ((void)0)
#endif

/* -------------------------------------------------------------------- *
 * Load texture — emits NV40TCL_TEX_OFFSET / TEX_FORMAT / TEX_SWIZZLE /
 * TEX_SIZE0 / TEX_SIZE1 for the given texture unit.  9 FIFO words
 * total (4 method headers + 5 data).  Bit packing matches PSL1GHT
 * rsxLoadTexture byte-for-byte; the "+ 0x8000" literal in `format`
 * sets the DMA-format-select / no-border bit the hardware requires
 * on all sampler paths.
 * -------------------------------------------------------------------- */
static inline void ps3tc_gcm_load_texture_border(CellGcmContextData *ctx,
                                                 uint8_t index,
                                                 const gcmTexture *texture,
                                                 uint8_t border)
{
    if (!ctx || !texture) return;

    const uint32_t offset  = texture->offset;
    const uint32_t format  = ((uint32_t)(texture->location + 1)
                            | ((uint32_t)texture->cubemap   << 2)
                            | ((uint32_t)texture->dimension << NV40TCL_TEX_FORMAT_DIMS_SHIFT)
                            | ((uint32_t)texture->format    << NV40TCL_TEX_FORMAT_FORMAT_SHIFT)
                            | ((uint32_t)texture->mipmap    << NV40TCL_TEX_FORMAT_MIPMAP_COUNT_SHIFT)
                            | ((uint32_t)(border & 1u) << 3)   /* NV40TCL_TEX_FORMAT_NO_BORDER when 1 */
                            | 0x8000u);
    const uint32_t swizzle = texture->remap;
    const uint32_t size0   = ((uint32_t)texture->width << NV40TCL_TEX_SIZE0_W_SHIFT)
                           | (uint32_t)texture->height;
    const uint32_t size1   = ((uint32_t)texture->depth << NV40TCL_TEX_SIZE1_DEPTH_SHIFT)
                           | (uint32_t)texture->pitch;

    PS3TC_TEX_TRACE("LoadTex idx=%u off=0x%08x fmt=0x%08x swz=0x%08x s0=0x%08x s1=0x%08x\n",
                    (unsigned)index, (unsigned)offset, (unsigned)format,
                    (unsigned)swizzle, (unsigned)size0, (unsigned)size1);

    uint32_t *w = ps3tc_gcm_reserve(ctx, 9);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);

    /* TEX_OFFSET + auto-incremented TEX_FORMAT (count=2). */
    *w++ = PS3TC_GCM_METHOD(NV40TCL_TEX_OFFSET(index), 2);
    *w++ = offset;
    *w++ = format;

    /* TEX_SWIZZLE (single-word). */
    *w++ = PS3TC_GCM_METHOD(NV40TCL_TEX_SWIZZLE(index), 1);
    *w++ = swizzle;

    /* TEX_SIZE0 (width:height). */
    *w++ = PS3TC_GCM_METHOD(NV40TCL_TEX_SIZE0(index), 1);
    *w++ = size0;

    /* TEX_SIZE1 (depth:pitch). */
    *w++ = PS3TC_GCM_METHOD(NV40TCL_TEX_SIZE1(index), 1);
    *w++ = size1;
    PS3TC_GCM_DEBUG_TEXTURE(ps3tc_gcm_dbg_start, texture, border);
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 9);
}

/* unsafe twin: the same words, no room check (the caller guarantees it) */
static inline void ps3tc_gcm_load_texture_border_unsafe(CellGcmContextData *ctx,
                                                 uint8_t index,
                                                 const gcmTexture *texture,
                                                 uint8_t border)
{
    if (!ctx || !texture) return;

    const uint32_t offset  = texture->offset;
    const uint32_t format  = ((uint32_t)(texture->location + 1)
                            | ((uint32_t)texture->cubemap   << 2)
                            | ((uint32_t)texture->dimension << NV40TCL_TEX_FORMAT_DIMS_SHIFT)
                            | ((uint32_t)texture->format    << NV40TCL_TEX_FORMAT_FORMAT_SHIFT)
                            | ((uint32_t)texture->mipmap    << NV40TCL_TEX_FORMAT_MIPMAP_COUNT_SHIFT)
                            | ((uint32_t)(border & 1u) << 3)   /* NV40TCL_TEX_FORMAT_NO_BORDER when 1 */
                            | 0x8000u);
    const uint32_t swizzle = texture->remap;
    const uint32_t size0   = ((uint32_t)texture->width << NV40TCL_TEX_SIZE0_W_SHIFT)
                           | (uint32_t)texture->height;
    const uint32_t size1   = ((uint32_t)texture->depth << NV40TCL_TEX_SIZE1_DEPTH_SHIFT)
                           | (uint32_t)texture->pitch;

    PS3TC_TEX_TRACE("LoadTex idx=%u off=0x%08x fmt=0x%08x swz=0x%08x s0=0x%08x s1=0x%08x\n",
                    (unsigned)index, (unsigned)offset, (unsigned)format,
                    (unsigned)swizzle, (unsigned)size0, (unsigned)size1);

    uint32_t *w = ctx->current;
    ctx->current += 9;
    PS3TC_GCM_DEBUG_KEEP(w);   /* the packet start, fixed before any hook runs */

    /* TEX_OFFSET + auto-incremented TEX_FORMAT (count=2). */
    *w++ = PS3TC_GCM_METHOD(NV40TCL_TEX_OFFSET(index), 2);
    *w++ = offset;
    *w++ = format;

    /* TEX_SWIZZLE (single-word). */
    *w++ = PS3TC_GCM_METHOD(NV40TCL_TEX_SWIZZLE(index), 1);
    *w++ = swizzle;

    /* TEX_SIZE0 (width:height). */
    *w++ = PS3TC_GCM_METHOD(NV40TCL_TEX_SIZE0(index), 1);
    *w++ = size0;

    /* TEX_SIZE1 (depth:pitch). */
    *w++ = PS3TC_GCM_METHOD(NV40TCL_TEX_SIZE1(index), 1);
    *w++ = size1;
    PS3TC_GCM_DEBUG_TEXTURE(ps3tc_gcm_dbg_start, texture, border);
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 9);
}

/* The texture load used by cellGcmSetTexture: border bit 1. */
static inline void ps3tc_gcm_load_texture(CellGcmContextData *ctx, uint8_t index,
                                          const gcmTexture *texture)
{
    ps3tc_gcm_load_texture_border(ctx, index, texture, 1);
}

static inline void ps3tc_gcm_load_texture_unsafe(CellGcmContextData *ctx, uint8_t index,
                                          const gcmTexture *texture)
{
    ps3tc_gcm_load_texture_border_unsafe(ctx, index, texture, 1);
}

/* The component remap word alone (TEX_SWIZZLE, the remap slot of the load). */
static inline void ps3tc_gcm_tex_remap(CellGcmContextData *ctx, uint8_t index, uint32_t remap)
{
    if (!ctx) return;
    uint32_t *w = ps3tc_gcm_reserve(ctx, 2);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_TEX_SWIZZLE(index), 1);
    *w   = remap;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe twin: the same words, no room check (the caller guarantees it) */
static inline void ps3tc_gcm_tex_remap_unsafe(CellGcmContextData *ctx, uint8_t index, uint32_t remap)
{
    if (!ctx) return;
    uint32_t *w = ctx->current;
    ctx->current += 2;
    PS3TC_GCM_DEBUG_KEEP(w);   /* the packet start, fixed before any hook runs */
    *w++ = PS3TC_GCM_METHOD(NV40TCL_TEX_SWIZZLE(index), 1);
    *w   = remap;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* -------------------------------------------------------------------- *
 * Sampler control — emits NV40TCL_TEX_ENABLE for the given unit.
 * Packs enable/minlod/maxlod/maxaniso into one 32-bit register.
 * -------------------------------------------------------------------- */
static inline void ps3tc_gcm_tex_control_alpha_kill(CellGcmContextData *ctx,
                                                    uint8_t  index,
                                                    uint32_t enable,
                                                    uint16_t minlod,
                                                    uint16_t maxlod,
                                                    uint8_t  maxaniso,
                                                    uint8_t  alphakill)
{
    if (!ctx) return;

    /* alpha-kill [3:2], maxaniso [6:4], maxlod [18:7], minlod [30:19], enable [31] */
    const uint32_t val = ((uint32_t)enable   << NV40TCL_TEX_ENABLE_SHIFT)
                       | ((uint32_t)minlod   << NV40TCL_TEX_MINLOD_SHIFT)
                       | ((uint32_t)maxlod   << NV40TCL_TEX_MAXLOD_SHIFT)
                       | ((uint32_t)maxaniso << NV40TCL_TEX_MAXANISO_SHIFT)
                       | ((uint32_t)alphakill << 2);

    PS3TC_TEX_TRACE("TexCtl idx=%u val=0x%08x (en=%u min=%u max=%u aniso=%u)\n",
                    (unsigned)index, (unsigned)val,
                    (unsigned)enable, (unsigned)minlod,
                    (unsigned)maxlod, (unsigned)maxaniso);

    uint32_t *w = ps3tc_gcm_reserve(ctx, 2);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_TEX_ENABLE(index), 1);
    *w++ = val;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe twin: the same words, no room check (the caller guarantees it) */
static inline void ps3tc_gcm_tex_control_alpha_kill_unsafe(CellGcmContextData *ctx,
                                                    uint8_t  index,
                                                    uint32_t enable,
                                                    uint16_t minlod,
                                                    uint16_t maxlod,
                                                    uint8_t  maxaniso,
                                                    uint8_t  alphakill)
{
    if (!ctx) return;

    /* alpha-kill [3:2], maxaniso [6:4], maxlod [18:7], minlod [30:19], enable [31] */
    const uint32_t val = ((uint32_t)enable   << NV40TCL_TEX_ENABLE_SHIFT)
                       | ((uint32_t)minlod   << NV40TCL_TEX_MINLOD_SHIFT)
                       | ((uint32_t)maxlod   << NV40TCL_TEX_MAXLOD_SHIFT)
                       | ((uint32_t)maxaniso << NV40TCL_TEX_MAXANISO_SHIFT)
                       | ((uint32_t)alphakill << 2);

    PS3TC_TEX_TRACE("TexCtl idx=%u val=0x%08x (en=%u min=%u max=%u aniso=%u)\n",
                    (unsigned)index, (unsigned)val,
                    (unsigned)enable, (unsigned)minlod,
                    (unsigned)maxlod, (unsigned)maxaniso);

    uint32_t *w = ctx->current;
    ctx->current += 2;
    PS3TC_GCM_DEBUG_KEEP(w);   /* the packet start, fixed before any hook runs */
    *w++ = PS3TC_GCM_METHOD(NV40TCL_TEX_ENABLE(index), 1);
    *w++ = val;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* The control word without alpha-kill (alpha-kill 0). */
static inline void ps3tc_gcm_tex_control(CellGcmContextData *ctx, uint8_t index, uint32_t enable,
                                         uint16_t minlod, uint16_t maxlod, uint8_t maxaniso)
{
    ps3tc_gcm_tex_control_alpha_kill(ctx, index, enable, minlod, maxlod, maxaniso, 0);
}

static inline void ps3tc_gcm_tex_control_unsafe(CellGcmContextData *ctx, uint8_t index, uint32_t enable,
                                         uint16_t minlod, uint16_t maxlod, uint8_t maxaniso)
{
    ps3tc_gcm_tex_control_alpha_kill_unsafe(ctx, index, enable, minlod, maxlod, maxaniso, 0);
}

/* -------------------------------------------------------------------- *
 * Sampler filter — emits NV40TCL_TEX_FILTER for the given unit.
 * The LOD-bias lives in the low 13 bits; MIN/MAG/CONV are at higher
 * nibbles — see nv40.h NV40TCL_TEX_FILTER_* shifts.
 * -------------------------------------------------------------------- */
static inline void ps3tc_gcm_tex_filter_signed(CellGcmContextData *ctx,
                                               uint8_t  index,
                                               uint16_t bias,
                                               uint8_t  min,
                                               uint8_t  mag,
                                               uint8_t  conv,
                                               uint8_t  as,
                                               uint8_t  rs,
                                               uint8_t  gs,
                                               uint8_t  bs)
{
    if (!ctx) return;

    /* the signed-component switches sit above MAG: A [28], R [29], G [30], B [31] */
    const uint32_t val = ((uint32_t)mag  << NV40TCL_TEX_FILTER_MAG_SHIFT)
                       | ((uint32_t)min  << NV40TCL_TEX_FILTER_MIN_SHIFT)
                       | ((uint32_t)conv << NV40TCL_TEX_FILTER_CONV_SHIFT)
                       | ((uint32_t)bias & 0x1fffu)
                       | ((uint32_t)as << 28) | ((uint32_t)rs << 29)
                       | ((uint32_t)gs << 30) | ((uint32_t)bs << 31);

    PS3TC_TEX_TRACE("TexFlt idx=%u val=0x%08x (mag=%u min=%u conv=%u bias=%u)\n",
                    (unsigned)index, (unsigned)val,
                    (unsigned)mag, (unsigned)min,
                    (unsigned)conv, (unsigned)bias);

    uint32_t *w = ps3tc_gcm_reserve(ctx, 2);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_TEX_FILTER(index), 1);
    *w++ = val;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe twin: the same words, no room check (the caller guarantees it) */
static inline void ps3tc_gcm_tex_filter_signed_unsafe(CellGcmContextData *ctx,
                                               uint8_t  index,
                                               uint16_t bias,
                                               uint8_t  min,
                                               uint8_t  mag,
                                               uint8_t  conv,
                                               uint8_t  as,
                                               uint8_t  rs,
                                               uint8_t  gs,
                                               uint8_t  bs)
{
    if (!ctx) return;

    /* the signed-component switches sit above MAG: A [28], R [29], G [30], B [31] */
    const uint32_t val = ((uint32_t)mag  << NV40TCL_TEX_FILTER_MAG_SHIFT)
                       | ((uint32_t)min  << NV40TCL_TEX_FILTER_MIN_SHIFT)
                       | ((uint32_t)conv << NV40TCL_TEX_FILTER_CONV_SHIFT)
                       | ((uint32_t)bias & 0x1fffu)
                       | ((uint32_t)as << 28) | ((uint32_t)rs << 29)
                       | ((uint32_t)gs << 30) | ((uint32_t)bs << 31);

    PS3TC_TEX_TRACE("TexFlt idx=%u val=0x%08x (mag=%u min=%u conv=%u bias=%u)\n",
                    (unsigned)index, (unsigned)val,
                    (unsigned)mag, (unsigned)min,
                    (unsigned)conv, (unsigned)bias);

    uint32_t *w = ctx->current;
    ctx->current += 2;
    PS3TC_GCM_DEBUG_KEEP(w);   /* the packet start, fixed before any hook runs */
    *w++ = PS3TC_GCM_METHOD(NV40TCL_TEX_FILTER(index), 1);
    *w++ = val;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* The filter word with every component unsigned. */
static inline void ps3tc_gcm_tex_filter(CellGcmContextData *ctx, uint8_t index, uint16_t bias,
                                        uint8_t min, uint8_t mag, uint8_t conv)
{
    ps3tc_gcm_tex_filter_signed(ctx, index, bias, min, mag, conv, 0, 0, 0, 0);
}

static inline void ps3tc_gcm_tex_filter_unsafe(CellGcmContextData *ctx, uint8_t index, uint16_t bias,
                                        uint8_t min, uint8_t mag, uint8_t conv)
{
    ps3tc_gcm_tex_filter_signed_unsafe(ctx, index, bias, min, mag, conv, 0, 0, 0, 0);
}

/* -------------------------------------------------------------------- *
 * Sampler wrap/addressing — emits NV40TCL_TEX_WRAP for the given unit.
 * Packs S/T/R wrap modes, unsigned-remap bit, sRGB gamma bit, and
 * the shadow-compare zfunc into one register.
 * -------------------------------------------------------------------- */
static inline void ps3tc_gcm_tex_wrap_mode(CellGcmContextData *ctx,
                                           uint8_t index,
                                           uint8_t wraps,
                                           uint8_t wrapt,
                                           uint8_t wrapr,
                                           uint8_t unsignedRemap,
                                           uint8_t zfunc,
                                           uint8_t gamma)
{
    if (!ctx) return;

    const uint32_t val = ((uint32_t)wraps         << NV40TCL_TEX_WRAP_S_SHIFT)
                       | ((uint32_t)wrapt         << NV40TCL_TEX_WRAP_T_SHIFT)
                       | ((uint32_t)wrapr         << NV40TCL_TEX_WRAP_R_SHIFT)
                       | ((uint32_t)unsignedRemap << NV40TCL_TEX_UREMAP_SHIFT)
                       | ((uint32_t)gamma         << NV40TCL_TEX_GAMMA_SHIFT)
                       | ((uint32_t)zfunc         << NV40TCL_TEX_ZFUNC_SHIFT);

    PS3TC_TEX_TRACE("TexWrap idx=%u val=0x%08x (s=%u t=%u r=%u urem=%u z=%u gam=%u)\n",
                    (unsigned)index, (unsigned)val,
                    (unsigned)wraps, (unsigned)wrapt, (unsigned)wrapr,
                    (unsigned)unsignedRemap, (unsigned)zfunc, (unsigned)gamma);

    uint32_t *w = ps3tc_gcm_reserve(ctx, 2);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_TEX_WRAP(index), 1);
    *w++ = val;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe twin: the same words, no room check (the caller guarantees it) */
static inline void ps3tc_gcm_tex_wrap_mode_unsafe(CellGcmContextData *ctx,
                                           uint8_t index,
                                           uint8_t wraps,
                                           uint8_t wrapt,
                                           uint8_t wrapr,
                                           uint8_t unsignedRemap,
                                           uint8_t zfunc,
                                           uint8_t gamma)
{
    if (!ctx) return;

    const uint32_t val = ((uint32_t)wraps         << NV40TCL_TEX_WRAP_S_SHIFT)
                       | ((uint32_t)wrapt         << NV40TCL_TEX_WRAP_T_SHIFT)
                       | ((uint32_t)wrapr         << NV40TCL_TEX_WRAP_R_SHIFT)
                       | ((uint32_t)unsignedRemap << NV40TCL_TEX_UREMAP_SHIFT)
                       | ((uint32_t)gamma         << NV40TCL_TEX_GAMMA_SHIFT)
                       | ((uint32_t)zfunc         << NV40TCL_TEX_ZFUNC_SHIFT);

    PS3TC_TEX_TRACE("TexWrap idx=%u val=0x%08x (s=%u t=%u r=%u urem=%u z=%u gam=%u)\n",
                    (unsigned)index, (unsigned)val,
                    (unsigned)wraps, (unsigned)wrapt, (unsigned)wrapr,
                    (unsigned)unsignedRemap, (unsigned)zfunc, (unsigned)gamma);

    uint32_t *w = ctx->current;
    ctx->current += 2;
    PS3TC_GCM_DEBUG_KEEP(w);   /* the packet start, fixed before any hook runs */
    *w++ = PS3TC_GCM_METHOD(NV40TCL_TEX_WRAP(index), 1);
    *w++ = val;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* NV4097 texture methods the NV40 table above does not name. */
#define PS3TC_GCM_TEXTURE_CONTROL2(i)           (0x0b00u + 4u * (i))
#define PS3TC_GCM_VERTEX_TEXTURE_OFFSET(i)      (0x0900u + 32u * (i))  /* offset, format */
#define PS3TC_GCM_VERTEX_TEXTURE_CONTROL3(i)    (0x0910u + 32u * (i))  /* pitch */
#define PS3TC_GCM_VERTEX_TEXTURE_IMAGE_RECT(i)  (0x0918u + 32u * (i))  /* height | width << 16 */

/* Texture address word with the anisotropic-filter bias in bits 4-7 and the
 * signed remap in bits 24-27. */
static inline void ps3tc_gcm_tex_wrap_mode_aniso_bias_remap(CellGcmContextData *ctx, uint8_t index,
                                                            uint8_t wraps, uint8_t wrapt, uint8_t wrapr,
                                                            uint8_t unsignedRemap, uint8_t zfunc,
                                                            uint8_t gamma, uint8_t anisoBias,
                                                            uint8_t signedRemap)
{
    if (!ctx) return;
    uint32_t *w = ps3tc_gcm_reserve(ctx, 2);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_TEX_WRAP(index), 1);
    *w++ = (uint32_t)wraps | ((uint32_t)anisoBias << 4) | ((uint32_t)wrapt << 8)
         | ((uint32_t)unsignedRemap << 12) | ((uint32_t)wrapr << 16)
         | ((uint32_t)gamma << 20) | ((uint32_t)signedRemap << 24) | ((uint32_t)zfunc << 28);
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe twin: the same words, no room check (the caller guarantees it) */
static inline void ps3tc_gcm_tex_wrap_mode_aniso_bias_remap_unsafe(CellGcmContextData *ctx, uint8_t index,
                                                            uint8_t wraps, uint8_t wrapt, uint8_t wrapr,
                                                            uint8_t unsignedRemap, uint8_t zfunc,
                                                            uint8_t gamma, uint8_t anisoBias,
                                                            uint8_t signedRemap)
{
    if (!ctx) return;
    uint32_t *w = ctx->current;
    ctx->current += 2;
    PS3TC_GCM_DEBUG_KEEP(w);   /* the packet start, fixed before any hook runs */
    *w++ = PS3TC_GCM_METHOD(NV40TCL_TEX_WRAP(index), 1);
    *w++ = (uint32_t)wraps | ((uint32_t)anisoBias << 4) | ((uint32_t)wrapt << 8)
         | ((uint32_t)unsignedRemap << 12) | ((uint32_t)wrapr << 16)
         | ((uint32_t)gamma << 20) | ((uint32_t)signedRemap << 24) | ((uint32_t)zfunc << 28);
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* The address word without a signed remap (signed remap 0). */
static inline void ps3tc_gcm_tex_wrap_mode_aniso_bias(CellGcmContextData *ctx, uint8_t index,
                                                      uint8_t wraps, uint8_t wrapt, uint8_t wrapr,
                                                      uint8_t unsignedRemap, uint8_t zfunc,
                                                      uint8_t gamma, uint8_t anisoBias)
{
    ps3tc_gcm_tex_wrap_mode_aniso_bias_remap(ctx, index, wraps, wrapt, wrapr, unsignedRemap,
                                             zfunc, gamma, anisoBias, 0);
}

static inline void ps3tc_gcm_tex_wrap_mode_aniso_bias_unsafe(CellGcmContextData *ctx, uint8_t index,
                                                      uint8_t wraps, uint8_t wrapt, uint8_t wrapr,
                                                      uint8_t unsignedRemap, uint8_t zfunc,
                                                      uint8_t gamma, uint8_t anisoBias)
{
    ps3tc_gcm_tex_wrap_mode_aniso_bias_remap_unsafe(ctx, index, wraps, wrapt, wrapr, unsignedRemap,
                                             zfunc, gamma, anisoBias, 0);
}

/* Filtering optimisations: slope (bits 0-5), iso and aniso switches. */
static inline void ps3tc_gcm_tex_optimization(CellGcmContextData *ctx, uint8_t index,
                                              uint8_t slope, uint8_t iso, uint8_t aniso)
{
    if (!ctx) return;
    uint32_t *w = ps3tc_gcm_reserve(ctx, 2);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(PS3TC_GCM_TEXTURE_CONTROL2(index), 1);
    *w++ = (uint32_t)slope | ((uint32_t)iso << 6) | ((uint32_t)aniso << 7) | (0x2du << 8);
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* unsafe twin: the same words, no room check (the caller guarantees it) */
static inline void ps3tc_gcm_tex_optimization_unsafe(CellGcmContextData *ctx, uint8_t index,
                                              uint8_t slope, uint8_t iso, uint8_t aniso)
{
    if (!ctx) return;
    uint32_t *w = ctx->current;
    ctx->current += 2;
    PS3TC_GCM_DEBUG_KEEP(w);   /* the packet start, fixed before any hook runs */
    *w++ = PS3TC_GCM_METHOD(PS3TC_GCM_TEXTURE_CONTROL2(index), 1);
    *w++ = (uint32_t)slope | ((uint32_t)iso << 6) | ((uint32_t)aniso << 7) | (0x2du << 8);
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

/* A vertex-program texture (linear, normalized, X32 or W32Z32Y32X32 float):
 * offset and format, pitch, size. */
static inline void ps3tc_gcm_vertex_texture(CellGcmContextData *ctx, uint8_t index,
                                            const gcmTexture *tex)
{
    if (!ctx || !tex) return;
    uint32_t *w = ps3tc_gcm_reserve(ctx, 7);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(PS3TC_GCM_VERTEX_TEXTURE_OFFSET(index), 2);
    *w++ = tex->offset;
    *w++ = ((uint32_t)tex->location + 1u) | ((uint32_t)tex->dimension << 4)
         | ((uint32_t)tex->format << 8) | ((uint32_t)tex->mipmap << 16);
    *w++ = PS3TC_GCM_METHOD(PS3TC_GCM_VERTEX_TEXTURE_CONTROL3(index), 1);
    *w++ = tex->pitch;
    *w++ = PS3TC_GCM_METHOD(PS3TC_GCM_VERTEX_TEXTURE_IMAGE_RECT(index), 1);
    *w++ = (uint32_t)tex->height | ((uint32_t)tex->width << 16);
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 7);
}

/* unsafe twin: the same words, no room check (the caller guarantees it) */
static inline void ps3tc_gcm_vertex_texture_unsafe(CellGcmContextData *ctx, uint8_t index,
                                            const gcmTexture *tex)
{
    if (!ctx || !tex) return;
    uint32_t *w = ctx->current;
    ctx->current += 7;
    PS3TC_GCM_DEBUG_KEEP(w);   /* the packet start, fixed before any hook runs */
    *w++ = PS3TC_GCM_METHOD(PS3TC_GCM_VERTEX_TEXTURE_OFFSET(index), 2);
    *w++ = tex->offset;
    *w++ = ((uint32_t)tex->location + 1u) | ((uint32_t)tex->dimension << 4)
         | ((uint32_t)tex->format << 8) | ((uint32_t)tex->mipmap << 16);
    *w++ = PS3TC_GCM_METHOD(PS3TC_GCM_VERTEX_TEXTURE_CONTROL3(index), 1);
    *w++ = tex->pitch;
    *w++ = PS3TC_GCM_METHOD(PS3TC_GCM_VERTEX_TEXTURE_IMAGE_RECT(index), 1);
    *w++ = (uint32_t)tex->height | ((uint32_t)tex->width << 16);
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 7);
}

/* ---- Vertex-program texture sampler state: safe and unsafe pairs. ---- */

/* address: wrap S [7:0], wrap T [15:8] */
static inline void ps3tc_gcm_vertex_texture_address(CellGcmContextData *ctx, uint8_t index,
                                                    uint8_t wraps, uint8_t wrapt)
{
    if (!ctx) return;
    uint32_t *w = ps3tc_gcm_reserve(ctx, 2);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_VP_TEXTURE_ADDRESS(index), 1);
    *w   = (uint32_t)wraps | ((uint32_t)wrapt << 8);
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

static inline void ps3tc_gcm_vertex_texture_address_unsafe(CellGcmContextData *ctx, uint8_t index,
                                                           uint8_t wraps, uint8_t wrapt)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_VP_TEXTURE_ADDRESS(index), 1);
    ctx->current[1] = (uint32_t)wraps | ((uint32_t)wrapt << 8);
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* filter: the LOD bias word */
static inline void ps3tc_gcm_vertex_texture_filter(CellGcmContextData *ctx, uint8_t index, uint16_t bias)
{
    if (!ctx) return;
    uint32_t *w = ps3tc_gcm_reserve(ctx, 2);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_VP_TEXTURE_FILTER(index), 1);
    *w   = bias;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

static inline void ps3tc_gcm_vertex_texture_filter_unsafe(CellGcmContextData *ctx, uint8_t index, uint16_t bias)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_VP_TEXTURE_FILTER(index), 1);
    ctx->current[1] = bias;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* control: maxlod [18:7], minlod [30:19] (each masked to 12 bits), enable [31] */
static inline uint32_t ps3tc_gcm_vertex_texture_control_word(uint32_t enable, uint16_t minlod, uint16_t maxlod)
{
    return (enable << NV40TCL_TEX_ENABLE_SHIFT) | (((uint32_t)minlod & 0xfffu) << NV40TCL_TEX_MINLOD_SHIFT)
         | (((uint32_t)maxlod & 0xfffu) << NV40TCL_TEX_MAXLOD_SHIFT);
}

static inline void ps3tc_gcm_vertex_texture_control(CellGcmContextData *ctx, uint8_t index, uint32_t enable,
                                                    uint16_t minlod, uint16_t maxlod)
{
    if (!ctx) return;
    uint32_t *w = ps3tc_gcm_reserve(ctx, 2);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_VP_TEXTURE_CONTROL0(index), 1);
    *w   = ps3tc_gcm_vertex_texture_control_word(enable, minlod, maxlod);
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

static inline void ps3tc_gcm_vertex_texture_control_unsafe(CellGcmContextData *ctx, uint8_t index, uint32_t enable,
                                                           uint16_t minlod, uint16_t maxlod)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_VP_TEXTURE_CONTROL0(index), 1);
    ctx->current[1] = ps3tc_gcm_vertex_texture_control_word(enable, minlod, maxlod);
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

/* border colour word */
static inline void ps3tc_gcm_vertex_texture_border_color(CellGcmContextData *ctx, uint8_t index, uint32_t color)
{
    if (!ctx) return;
    uint32_t *w = ps3tc_gcm_reserve(ctx, 2);
    if (!w) return;
    PS3TC_GCM_DEBUG_KEEP(w);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_VP_TEXTURE_BORDER_COLOR(index), 1);
    *w   = color;
    PS3TC_GCM_DEBUG_PACKET(ps3tc_gcm_dbg_start, 2);
}

static inline void ps3tc_gcm_vertex_texture_border_color_unsafe(CellGcmContextData *ctx, uint8_t index, uint32_t color)
{
    ctx->current[0] = PS3TC_GCM_METHOD(NV40TCL_VP_TEXTURE_BORDER_COLOR(index), 1);
    ctx->current[1] = color;
    ctx->current   += 2;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - 2, 2);
}

#ifdef __cplusplus
}
#endif

#endif  /* PS3TC_CELL_GCM_TEX_BRIDGE_H */
