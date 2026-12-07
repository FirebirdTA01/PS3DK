/*
 * PS3 Custom Toolchain — <cell/gcm/gcm_cg_bridge.h>
 *
 * Native RSX command emitter for the cellGcmSetVertexProgram /
 * cellGcmSetFragmentProgram / cellGcmSetVertexProgramParameter surface.
 * Reads CgBinaryProgram blobs (reference-Cg-compiler output) directly
 * and writes NV40 command words to the current gcm command buffer —
 * no PSL1GHT rsx{Vertex,Fragment}Program intermediate, no rsxLoad*
 * forwarding.
 *
 * Established-compiler output is the source of truth; the hardware
 * register encoding is derived here from the parameter-table semantics
 * and container fields rather than being consumed from PSL1GHT-style
 * struct fields.
 * When PSL1GHT's librsx is eventually replaced wholesale, the only
 * piece of this file that changes is which gcmContextData / NV40
 * method macros we include — the command sequences stay put.
 *
 * RSX command-buffer primer: writes are (method-header, arg0, arg1, …)
 * where the header packs the NV40 method offset with a count of args
 * following.  The method auto-increments by 4 bytes per subsequent
 * arg unless the NO_INCREMENT bit is set, so we can hand it N=count
 * data words and let the hardware fan them out to consecutive methods.
 */

#ifndef PS3TC_CELL_GCM_CG_BRIDGE_H
#define PS3TC_CELL_GCM_CG_BRIDGE_H

#include <stdint.h>
#include <string.h>
#include "gcm_fp_control.h"
#include <Cg/cg.h>
#include <Cg/cgBinary.h>
#include <cell/cgb/cgb_struct.h>
#include <rsx/gcm_sys.h>           /* gcmContextData, GCM_LOCATION_*, GCM_ATTRIB_OUTPUT_MASK_* */
#include <rsx/commands.h>
#include <rsx/nv40.h>              /* NV40TCL_* method IDs */
#include "ps3tc_gcm_spu_room.h"   /* SPU only: the checked reservation rule */
#include <cell/gcm/gcm_debug.h>    /* PS3TC_GCM_DEBUG_PACKET: no-op without CELL_GCM_DEBUG */

/* Build-time diagnostic trace.  Pass `-DPS3TC_GCM_CG_BRIDGE_TRACE=1` to
 * dump every bridge call's inputs + first-word command-buffer output
 * to stdout.  RPCS3 captures stdout in its log; compare against
 * expected values to find field-decode or emit-order bugs.
 * Off (no overhead) by default. */
#ifndef PS3TC_GCM_CG_BRIDGE_TRACE
#define PS3TC_GCM_CG_BRIDGE_TRACE 0
#endif

#if PS3TC_GCM_CG_BRIDGE_TRACE
#  include <stdio.h>
#  define PS3TC_TRACE(...) do { printf("[cg_bridge] " __VA_ARGS__); fflush(stdout); } while (0)
#else
#  define PS3TC_TRACE(...) ((void)0)
#endif

#ifdef __cplusplus
extern "C" {
#endif

#if defined(PS3TC_PROF_AUTO) && !defined(PS3TC_PROF_AUTO_NO_FP_HOOK)
/* PS3_PROF_AUTO observation (libps3dkprof_auto.a): the fragment-program offset just bound on a context. */
void ps3dk_prof__auto_fragment_program(struct _gcmCtxData *context, uint32_t offset);
/* RSX frame capture (PS3_PROF_RSX_FRAME): the program container's ucode bound at that offset (identity only),
 * called only while the capture is active (non-NULL): unselected, the bind costs one load and a branch. */
extern void *ps3dk_prof__rsxf_active;
void ps3dk_prof__rsxf_fp_bind(struct _gcmCtxData *context, const void *ucode, uint32_t bytes, uint32_t offset);
/* The bound program container (kind 1 VP, 2 FP): its uniform names and FP constant blocks, read in the call. */
void ps3dk_prof__rsxf_container_bind(struct _gcmCtxData *context, const void *container, uint32_t kind);
#endif

/* ---- command-buffer primitives ------------------------------------ */
/*
 * Build an RSX method-header word.  The NV40 command-buffer format
 * packs (count << 18) | method_offset; each subsequent data word is
 * written to (method_offset + 4 * i) automatically.
 */
#define PS3TC_GCM_METHOD(m, n)  (((uint32_t)(n) << 18) | (uint32_t)(m))
#define PS3TC_GCM_SUBCHANNEL_METHOD(ch, m, n) \
    (((uint32_t)(n) << 18) | ((uint32_t)(ch) << 13) | (uint32_t)(m))

/* The target compiler implements the compact [entry32, toc32] callback
 * descriptor ABI. Keep this a compiler-visible call so it owns the outgoing
 * argument homes, register clobbers, LR and TOC preservation. A hidden bctrl
 * in inline assembly can overlap compiler saves with the callee's homes.
 */
#ifndef __SPU__ /* PPU only: the SPU calls its native callback directly (ps3tc_gcm_spu_room.h) */
__attribute__((noinline))
static int32_t ps3tc_gcm_invoke_callback(CellGcmContextData *ctx, uint32_t count)
{
#ifdef PS3TC_PROF_AUTO
    extern void ps3dk_prof__fifo_account_check_context(void *);
    ps3dk_prof__fifo_account_check_context(ctx);
#endif
    return ctx->callback(ctx, count);
}
#endif /* !__SPU__ */

/* Reserve count u32 slots. If (current + count) exceeds `end` the caller
 * must supply a relocation callback; one is not supplied here, so the
 * safe path refuses when the ring is full and the callback is NULL or
 * refuses. The unsafe *_unsafe natives bypass this contract by writing
 * unconditionally (documented; consumer-supplied ring is assumed sized).
 *
 * The callback may rewrite `ctx->current`/`ctx->end` (relocation) before
 * reporting success; read both from the struct again after the
 * compiler-visible call.
 */
static inline uint32_t *ps3tc_gcm_reserve(CellGcmContextData *ctx, uint32_t count)
{
#ifdef __SPU__
    /* SPU: never forms current + count; an empty (NULL) context has no room
     * and goes to the callback (ps3tc_gcm_spu_room.h). */
    if (!PS3TC_GCM_SPU_MAKE_ROOM(ctx, count))
        return 0;
    {
        uint32_t *p = ctx->current;
        ctx->current += count;
        return p;
    }
#else
    if (ctx->current + count > ctx->end)
    {
        if (!ctx->callback)
            return 0;
        if (ps3tc_gcm_invoke_callback(ctx, count) != 0)
            return 0;
        /* Re-check: the callback may have relocated current/end, but
         * reported success without making enough room for count.
         * Refuse rather than overrun. */
        if (ctx->current + count > ctx->end)
            return 0;
    }
    uint32_t *p = ctx->current;
    ctx->current += count;
    return p;
#endif
}

/* Header-owned inline transfer for FP embedded constants.  This duplicates
 * the librsx packet deliberately: the bridge is a static-inline API, and
 * t_19ddcbee showed that delegating to an older installed archive silently
 * dropped the per-transfer DMA destination bind even though the source tree
 * had been fixed.  Keep the load-bearing bind with the header-emitted
 * fragment-uniform patch so consumers do not depend on archive vintage. */
static inline void ps3tc_gcm_inline_transfer(CellGcmContextData *ctx,
                                             uint32_t dstOffset,
                                             const uint32_t *src,
                                             uint32_t sizeInWords,
                                             uint8_t location)
{
    const uint32_t alignedVideoOffset = dstOffset & ~0x3fu;
    const uint32_t pixelShift = (dstOffset & 0x3fu) >> 2;
    const uint32_t padSizeInWords = (sizeInWords + 1u) & ~1u;
    uint32_t *w = ps3tc_gcm_reserve(ctx, 12u + padSizeInWords);
    if (!w) return;

    *w++ = PS3TC_GCM_SUBCHANNEL_METHOD(3, NV04_CONTEXT_SURFACES_2D_DMA_IMAGE_DESTIN, 1);
    *w++ = GCM_DMA_MEMORY_FRAME_BUFFER + location;
    *w++ = PS3TC_GCM_SUBCHANNEL_METHOD(3, NV04_CONTEXT_SURFACES_2D_OFFSET_DESTIN, 1);
    *w++ = alignedVideoOffset;
    *w++ = PS3TC_GCM_SUBCHANNEL_METHOD(3, NV04_CONTEXT_SURFACES_2D_FORMAT, 2);
    *w++ = NV04_CONTEXT_SURFACES_2D_FORMAT_Y32;
    *w++ = (0x1000u << 16) | 0x1000u;
    *w++ = PS3TC_GCM_SUBCHANNEL_METHOD(5, NV01_IMAGE_FROM_CPU_POINT, 3);
    *w++ = pixelShift;
    *w++ = (1u << 16) | sizeInWords;
    *w++ = (1u << 16) | sizeInWords;
    *w++ = PS3TC_GCM_SUBCHANNEL_METHOD(5, NV01_IMAGE_FROM_CPU_COLOR(0), padSizeInWords);

    for (uint32_t i = 0; i < sizeInWords; ++i)
        *w++ = src[i];
    if (padSizeInWords != sizeInWords)
        *w++ = 0;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - (12u + padSizeInWords), w - (ctx->current - (12u + padSizeInWords)));
}

/* unsafe twin: the same words, no room check (the caller guarantees it) */
static inline void ps3tc_gcm_inline_transfer_unsafe(CellGcmContextData *ctx,
                                             uint32_t dstOffset,
                                             const uint32_t *src,
                                             uint32_t sizeInWords,
                                             uint8_t location)
{
    const uint32_t alignedVideoOffset = dstOffset & ~0x3fu;
    const uint32_t pixelShift = (dstOffset & 0x3fu) >> 2;
    const uint32_t padSizeInWords = (sizeInWords + 1u) & ~1u;
    uint32_t *w = ctx->current;
    ctx->current += (12u + padSizeInWords);

    *w++ = PS3TC_GCM_SUBCHANNEL_METHOD(3, NV04_CONTEXT_SURFACES_2D_DMA_IMAGE_DESTIN, 1);
    *w++ = GCM_DMA_MEMORY_FRAME_BUFFER + location;
    *w++ = PS3TC_GCM_SUBCHANNEL_METHOD(3, NV04_CONTEXT_SURFACES_2D_OFFSET_DESTIN, 1);
    *w++ = alignedVideoOffset;
    *w++ = PS3TC_GCM_SUBCHANNEL_METHOD(3, NV04_CONTEXT_SURFACES_2D_FORMAT, 2);
    *w++ = NV04_CONTEXT_SURFACES_2D_FORMAT_Y32;
    *w++ = (0x1000u << 16) | 0x1000u;
    *w++ = PS3TC_GCM_SUBCHANNEL_METHOD(5, NV01_IMAGE_FROM_CPU_POINT, 3);
    *w++ = pixelShift;
    *w++ = (1u << 16) | sizeInWords;
    *w++ = (1u << 16) | sizeInWords;
    *w++ = PS3TC_GCM_SUBCHANNEL_METHOD(5, NV01_IMAGE_FROM_CPU_COLOR(0), padSizeInWords);

    for (uint32_t i = 0; i < sizeInWords; ++i)
        *w++ = src[i];
    if (padSizeInWords != sizeInWords)
        *w++ = 0;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - (12u + padSizeInWords), w - (ctx->current - (12u + padSizeInWords)));
}

/* ---- VP result-mask synthesis ------------------------------------- */
/*
 * the established compiler writes a compressed / user-visible summary into
 * CgBinaryVertexProgram.attributeOutputMask that doesn't line up bit-
 * for-bit with NV40TCL_VP_RESULT_EN.  We rebuild the hardware mask
 * from the parameter table: walk CgBinaryParameter entries with
 * direction = CG_OUT / CG_INOUT, read each one's semantic string, and
 * flip the NV40 bit that the hardware uses for that output channel.
 *
 * NV40 VP_RESULT_EN bit layout (confirmed by PSL1GHT
 * rsx/gcm_sys.h GCM_ATTRIB_OUTPUT_MASK_*):
 *
 *   bit 0      FRONTDIFFUSE  (COL0 when writing o[1])
 *   bit 1      FRONTSPECULAR (COL1)
 *   bit 2      BACKDIFFUSE   (BFC0 / o[3])
 *   bit 3      BACKSPECULAR  (BFC1)
 *   bit 4      FOG / FOGC
 *   bit 5      PSIZE / PSZ   (unconditionally enabled via
 *                             GCM_ATTRIB_OUTPUT_MASK_POINTSIZE)
 *   bit 6..11  UC0..UC5 (user clip planes)
 *   bit 12     TEX8
 *   bit 13     TEX9
 *   bit 14+n   TEXCOORD<n>    (for n = 0..7)
 *
 * Each channel is a single bit.  Earlier revisions of this routine
 * OR'd in bit (2+idx) for the "back" variant of each colour, which
 * declared BFC0/BFC1 as outputs the VP never actually writes — the
 * interpolator then fed zeros down the COL0 path.  The system
 * basic-triangle sample's black-triangle symptom traced to exactly
 * that.
 */
static inline uint32_t ps3tc_cg_vp_result_en(const CgBinaryProgram *p)
{
    if (!p) return 1u;
    const CgBinaryParameter *params =
        (const CgBinaryParameter *)((const uint8_t *)p + p->parameterArray);

    uint32_t mask = 1u;  /* HPOS always enabled */

    for (uint32_t i = 0; i < p->parameterCount; ++i)
    {
        const CgBinaryParameter *pp = &params[i];
        PS3TC_TRACE("  param[%u] dir=%u var=%u res=%u resIdx=%d sem=\"%s\"\n",
                    (unsigned)i, (unsigned)pp->direction, (unsigned)pp->var,
                    (unsigned)pp->res, (int)pp->resIndex,
                    pp->semantic
                      ? (const char *)((const uint8_t *)p + pp->semantic)
                      : "(null)");
        if (pp->direction != CG_OUT && pp->direction != CG_INOUT) continue;
        if (!pp->semantic) continue;

        const char *sem = (const char *)((const uint8_t *)p + pp->semantic);
        if (!sem || !*sem) continue;

        if (strncmp(sem, "COLOR", 5) == 0 || strncmp(sem, "COL", 3) == 0)
        {
            const int n   = (strncmp(sem, "COLOR", 5) == 0) ? 5 : 3;
            const int idx = (sem[n] >= '0' && sem[n] <= '9') ? (sem[n] - '0') : 0;
            mask |= (1u << idx);  /* front diffuse/specular — single bit */
        }
        else if (strncmp(sem, "BCOL", 4) == 0 || strncmp(sem, "BACKCOLOR", 9) == 0)
        {
            const int n   = (strncmp(sem, "BACKCOLOR", 9) == 0) ? 9 : 4;
            const int idx = (sem[n] >= '0' && sem[n] <= '9') ? (sem[n] - '0') : 0;
            mask |= (4u << idx);  /* back diffuse/specular — bits 2, 3 */
        }
        else if (strncmp(sem, "TEXCOORD", 8) == 0)
        {
            const int idx = (sem[8] >= '0' && sem[8] <= '9') ? (sem[8] - '0') : 0;
            mask |= (0x4000u << idx);
        }
        else if (strncmp(sem, "FOG", 3) == 0)
        {
            mask |= (1u << 4);
        }
        else if (strncmp(sem, "PSIZE", 5) == 0 || strncmp(sem, "PSZ", 3) == 0)
        {
            mask |= (1u << 5);
        }
    }
    return mask;
}

/* -------------------------------------------------------------------- *
 * Vertex-program bind — loads ucode to VP instruction memory and sets
 * the VP_ATTRIB_EN / TRANSFORM_TIMEOUT state that must accompany a new
 * program.  VP_RESULT_EN is owned by fragment-program binding, matching
 * the platform ABI's SetFragmentProgramOffset behavior.
 * -------------------------------------------------------------------- */
static inline void cellGcmSetVertexProgram(CellGcmContextData *ctx,
                                           CGprogram prog, void *ucode)
{
    if (!ctx || !prog) return;

    const CgBinaryProgram *p = (const CgBinaryProgram *)prog;
    const CgBinaryVertexProgram *vp =
        (const CgBinaryVertexProgram *)((const uint8_t *)p + p->program);
#if defined(PS3TC_PROF_AUTO) && !defined(PS3TC_PROF_AUTO_NO_FP_HOOK)
    /* RSX frame capture: the container's uniform names (one load and a branch unless the capture is active) */
    if (__atomic_load_n(&ps3dk_prof__rsxf_active, __ATOMIC_RELAXED))
        ps3dk_prof__rsxf_container_bind((struct _gcmCtxData *)ctx, p, 1u);
#endif

    const uint32_t inst_count = vp->instructionCount;
    const uint32_t inst_start = vp->instructionSlot;

    /* Platform ABI batches VP instructions into one UPLOAD_INST packet
     * for small programs.  Keep packets below count=32; the observed
     * RPCS3 FIFO desync only appeared with consecutive count=32 packets. */
    const uint32_t packet_count = (inst_count + 6u) / 7u;

    /* Reservation: UPLOAD_FROM_ID hdr + 2 args         = 3 words,
     * UPLOAD_INST hdrs + 4 data words per insn         = packet_count + inst_count*4,
     * VP_ATTRIB_EN hdr + arg                          = 2 words,
     * TRANSFORM_TIMEOUT hdr + arg                     = 2 words. */
    const uint32_t reserve = 3u + packet_count + inst_count * 4u + 2u + 2u;

    if (!ucode || inst_count == 0 || inst_count > 512) return;

    uint32_t *w = ps3tc_gcm_reserve(ctx, reserve);
    if (!w) return;

    const uint32_t *src = (const uint32_t *)ucode;
    PS3TC_TRACE("SetVP ucode=%p inst=%u start=%u regs=%u in=0x%x reserve=%u\n",
                ucode, (unsigned)inst_count, (unsigned)inst_start,
                (unsigned)vp->registerCount, (unsigned)vp->attributeInputMask,
                (unsigned)reserve);
#if PS3TC_GCM_CG_BRIDGE_TRACE
    {
        unsigned total = inst_count * 4u;
        for (unsigned k = 0; k < total; k += 4)
        {
            PS3TC_TRACE("  insn[%u] %08x %08x %08x %08x  lastBit=%u\n",
                        k / 4, src[k], src[k + 1], src[k + 2], src[k + 3],
                        (unsigned)(src[k + 3] & 1u));
        }
    }
#endif

    /* Program the start instruction ID (both args are the start index
     * — the NV40 wants the same value twice). */
    *w++ = PS3TC_GCM_METHOD(NV40TCL_VP_UPLOAD_FROM_ID, 2);
    *w++ = inst_start;
    *w++ = inst_start;

    for (uint32_t i = 0; i < inst_count; )
    {
        const uint32_t batch = ((inst_count - i) > 7u) ? 7u : (inst_count - i);
        *w++ = PS3TC_GCM_METHOD(NV40TCL_VP_UPLOAD_INST(0), batch * 4u);
        memcpy(w, src, batch * 4u * sizeof(uint32_t));
        w += batch * 4u;
        src += batch * 4u;
        i += batch;
    }

    *w++ = PS3TC_GCM_METHOD(NV40TCL_VP_ATTRIB_EN, 1);
    *w++ = vp->attributeInputMask;

    /* Transform-shader timeout watchdog.  Value is a function of
     * temp-register count — programs using 0..32 temps get the short
     * timeout, programs using 33+ get the longer one. */
    *w++ = PS3TC_GCM_METHOD(NV40TCL_TRANSFORM_TIMEOUT, 1);
    *w++ = (vp->registerCount <= 32u) ? 0x0020FFFFu : 0x0030FFFFu;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - (reserve), w - (ctx->current - (reserve)));

    /* Constant registers the program expects preloaded: the compiler's
     * literal pool ("internal-constant-N", var CG_CONSTANT) and uniforms
     * declared with a default (var CG_UNIFORM).  Each such record carries
     * a 16-byte default block and names its register in resIndex (a
     * matrix gives every row its own record).  Binding the program loads
     * them, so a shader such as float4(pos, 1.0) works without an extra
     * call; the application's own parameter writes come after and win. */
    const CgBinaryParameter *params =
        (const CgBinaryParameter *)((const uint8_t *)p + p->parameterArray);
    for (uint32_t i = 0; i < p->parameterCount; ++i)
    {
        const CgBinaryParameter *pp = &params[i];
        if (pp->defaultValue == 0u || pp->resIndex < 0) continue;
        if (pp->var != CG_UNIFORM && pp->var != CG_CONSTANT) continue;

        uint32_t *cw = ps3tc_gcm_reserve(ctx, 6u);
        if (!cw) return;
        cw[0] = PS3TC_GCM_METHOD(NV40TCL_VP_UPLOAD_CONST_ID, 5);
        cw[1] = (uint32_t)pp->resIndex;
        memcpy(&cw[2], (const uint8_t *)p + pp->defaultValue, 16);
        PS3TC_GCM_DEBUG_PACKET(cw, (6u));
    }
}

/* unsafe twin: the same words, no room check (the caller guarantees it) */
static inline void cellGcmSetVertexProgramUnsafe(CellGcmContextData *ctx,
                                           CGprogram prog, void *ucode)
{
    if (!ctx || !prog) return;

    const CgBinaryProgram *p = (const CgBinaryProgram *)prog;
    const CgBinaryVertexProgram *vp =
        (const CgBinaryVertexProgram *)((const uint8_t *)p + p->program);
#if defined(PS3TC_PROF_AUTO) && !defined(PS3TC_PROF_AUTO_NO_FP_HOOK)
    /* RSX frame capture: the container's uniform names (one load and a branch unless the capture is active) */
    if (__atomic_load_n(&ps3dk_prof__rsxf_active, __ATOMIC_RELAXED))
        ps3dk_prof__rsxf_container_bind((struct _gcmCtxData *)ctx, p, 1u);
#endif

    const uint32_t inst_count = vp->instructionCount;
    const uint32_t inst_start = vp->instructionSlot;

    /* Platform ABI batches VP instructions into one UPLOAD_INST packet
     * for small programs.  Keep packets below count=32; the observed
     * RPCS3 FIFO desync only appeared with consecutive count=32 packets. */
    const uint32_t packet_count = (inst_count + 6u) / 7u;

    /* Reservation: UPLOAD_FROM_ID hdr + 2 args         = 3 words,
     * UPLOAD_INST hdrs + 4 data words per insn         = packet_count + inst_count*4,
     * VP_ATTRIB_EN hdr + arg                          = 2 words,
     * TRANSFORM_TIMEOUT hdr + arg                     = 2 words. */
    const uint32_t reserve = 3u + packet_count + inst_count * 4u + 2u + 2u;

    if (!ucode || inst_count == 0 || inst_count > 512) return;

    uint32_t *w = ctx->current;
    ctx->current += (reserve);

    const uint32_t *src = (const uint32_t *)ucode;
    PS3TC_TRACE("SetVP ucode=%p inst=%u start=%u regs=%u in=0x%x reserve=%u\n",
                ucode, (unsigned)inst_count, (unsigned)inst_start,
                (unsigned)vp->registerCount, (unsigned)vp->attributeInputMask,
                (unsigned)reserve);
#if PS3TC_GCM_CG_BRIDGE_TRACE
    {
        unsigned total = inst_count * 4u;
        for (unsigned k = 0; k < total; k += 4)
        {
            PS3TC_TRACE("  insn[%u] %08x %08x %08x %08x  lastBit=%u\n",
                        k / 4, src[k], src[k + 1], src[k + 2], src[k + 3],
                        (unsigned)(src[k + 3] & 1u));
        }
    }
#endif

    /* Program the start instruction ID (both args are the start index
     * — the NV40 wants the same value twice). */
    *w++ = PS3TC_GCM_METHOD(NV40TCL_VP_UPLOAD_FROM_ID, 2);
    *w++ = inst_start;
    *w++ = inst_start;

    for (uint32_t i = 0; i < inst_count; )
    {
        const uint32_t batch = ((inst_count - i) > 7u) ? 7u : (inst_count - i);
        *w++ = PS3TC_GCM_METHOD(NV40TCL_VP_UPLOAD_INST(0), batch * 4u);
        memcpy(w, src, batch * 4u * sizeof(uint32_t));
        w += batch * 4u;
        src += batch * 4u;
        i += batch;
    }

    *w++ = PS3TC_GCM_METHOD(NV40TCL_VP_ATTRIB_EN, 1);
    *w++ = vp->attributeInputMask;

    /* Transform-shader timeout watchdog.  Value is a function of
     * temp-register count — programs using 0..32 temps get the short
     * timeout, programs using 33+ get the longer one. */
    *w++ = PS3TC_GCM_METHOD(NV40TCL_TRANSFORM_TIMEOUT, 1);
    *w++ = (vp->registerCount <= 32u) ? 0x0020FFFFu : 0x0030FFFFu;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - (reserve), w - (ctx->current - (reserve)));

    /* Constant registers the program expects preloaded: the compiler's
     * literal pool ("internal-constant-N", var CG_CONSTANT) and uniforms
     * declared with a default (var CG_UNIFORM).  Each such record carries
     * a 16-byte default block and names its register in resIndex (a
     * matrix gives every row its own record).  Binding the program loads
     * them, so a shader such as float4(pos, 1.0) works without an extra
     * call; the application's own parameter writes come after and win. */
    const CgBinaryParameter *params =
        (const CgBinaryParameter *)((const uint8_t *)p + p->parameterArray);
    for (uint32_t i = 0; i < p->parameterCount; ++i)
    {
        const CgBinaryParameter *pp = &params[i];
        if (pp->defaultValue == 0u || pp->resIndex < 0) continue;
        if (pp->var != CG_UNIFORM && pp->var != CG_CONSTANT) continue;

        uint32_t *cw = ctx->current;
        ctx->current += (6u);
        cw[0] = PS3TC_GCM_METHOD(NV40TCL_VP_UPLOAD_CONST_ID, 5);
        cw[1] = (uint32_t)pp->resIndex;
        memcpy(&cw[2], (const uint8_t *)p + pp->defaultValue, 16);
        PS3TC_GCM_DEBUG_PACKET(cw, (6u));
    }
}

/* -------------------------------------------------------------------- *
 * Upload literal-pool / "internal-constant" entries for a vertex
 * program.  These are vec4 slots the compiler packed at the top of the
 * const bank (c[467] downward) to hold float literals from the source —
 * without this upload, the bound shader reads stale const-bank data and
 * writes garbage (e.g. `out_position = float4(x, y, 0, 1)` reads the
 * 0/1 from a literal-pool slot).
 *
 * cellGcmSetVertexProgram now loads these itself, so this call is only
 * kept for code written against earlier releases; calling it is
 * harmless (the same values are written again).
 *
 * Param-table convention: paramno == 0xFFFFFFFE flags an internal
 * constant; defaultValue offsets a 16-byte float[4] block; resIndex
 * names the absolute const-bank slot the ucode reads.
 * -------------------------------------------------------------------- */
static inline void cellGcmCgUploadInternalConsts(CellGcmContextData *ctx,
                                                 CGprogram prog)
{
    if (!ctx || !prog) return;

    const CgBinaryProgram *p = (const CgBinaryProgram *)prog;
    const CgBinaryParameter *params =
        (const CgBinaryParameter *)((const uint8_t *)p + p->parameterArray);

    for (uint32_t i = 0; i < p->parameterCount; ++i)
    {
        if (params[i].paramno != (int32_t)0xFFFFFFFEu) continue;
        if (params[i].defaultValue == 0u)            continue;

        const uint32_t *vals =
            (const uint32_t *)((const uint8_t *)p + params[i].defaultValue);

        uint32_t *cw = ps3tc_gcm_reserve(ctx, 6u);
        if (!cw) return;
        cw[0] = PS3TC_GCM_METHOD(NV40TCL_VP_UPLOAD_CONST_ID, 5);
        cw[1] = (uint32_t)params[i].resIndex;
        cw[2] = vals[0];
        cw[3] = vals[1];
        cw[4] = vals[2];
        cw[5] = vals[3];
        PS3TC_GCM_DEBUG_PACKET(cw, (6u));
    }
}

/* -------------------------------------------------------------------- *
 * Fragment-program bind — the ucode itself is already sitting in RSX
 * memory at `offset` (caller's responsibility); we only update the
 * FP_ADDRESS / VP_RESULT_EN / FP_CONTROL / TEX_COORD_CONTROL state.
 * -------------------------------------------------------------------- */
static inline void cellGcmSetFragmentProgram(CellGcmContextData *ctx,
                                             CGprogram prog, uint32_t offset)
{
    if (!ctx || !prog) return;

    const CgBinaryProgram *p = (const CgBinaryProgram *)prog;
    const CgBinaryFragmentProgram *fp =
        (const CgBinaryFragmentProgram *)((const uint8_t *)p + p->program);

    PS3TC_TRACE("SetFP offset=0x%08x inst=%u regs=%u tc_in=0x%04x tc_2d=0x%04x outH0=%u kil=%u\n",
                (unsigned)offset, (unsigned)fp->instructionCount,
                (unsigned)fp->registerCount,
                (unsigned)fp->texCoordsInputMask,
                (unsigned)fp->texCoords2D,
                (unsigned)fp->outputFromH0,
                (unsigned)fp->pixelKill);

    /* Bind the FP ucode address.  The lower 29 bits carry the byte
     * offset within RSX memory; bit 0 of the header-byte carries
     * location (LOCAL vs RSX) — PSL1GHT writes (location+1) | offset
     * which matches the system-runtime convention. */
    {
        uint32_t *w = ps3tc_gcm_reserve(ctx, 2);
        if (!w) return;
        *w++ = PS3TC_GCM_METHOD(NV40TCL_FP_ADDRESS, 1);
        *w++ = ((uint32_t)GCM_LOCATION_RSX + 1u) | (offset & 0x1fffffffu);
        PS3TC_GCM_DEBUG_PACKET(ctx->current - (2), w - (ctx->current - (2)));
#if defined(PS3TC_PROF_AUTO) && !defined(PS3TC_PROF_AUTO_NO_FP_HOOK)
        /* PS3_PROF_AUTO: the automatic profiler records this context's program offset with later operations */
        ps3dk_prof__auto_fragment_program((struct _gcmCtxData *)ctx, offset);
        if (__atomic_load_n(&ps3dk_prof__rsxf_active, __ATOMIC_RELAXED)) {
            ps3dk_prof__rsxf_fp_bind((struct _gcmCtxData *)ctx, (const uint8_t *)p + p->ucode, p->ucodeSize, offset);
            ps3dk_prof__rsxf_container_bind((struct _gcmCtxData *)ctx, p, 2u);
        }
#endif
    }

    /* Reference cellGcmSetFragmentProgramOffset refreshes the VP output
     * mask from the FP's declared inputs after binding FP_ADDRESS.  This
     * keeps raster interpolation state coherent across FP switches. */
    {
        uint32_t *w = ps3tc_gcm_reserve(ctx, 2);
        if (!w) return;
        *w++ = PS3TC_GCM_METHOD(NV40TCL_VP_RESULT_EN, 1);
        *w++ = fp->attributeInputMask | 0x20u;
        PS3TC_GCM_DEBUG_PACKET(ctx->current - (2), w - (ctx->current - (2)));
    }

    /* One TEX_COORD_CONTROL write per texcoord the FP actually reads.
     * CgBinaryFragmentProgram exposes texCoordsInputMask + texCoords2D
     * but not a separate 3D mask; we default 3D to 0 and revisit when
     * cube / volume-texture samples surface the gap. */
    {
        uint32_t texc  = fp->texCoordsInputMask;
        uint32_t tc2d  = fp->texCoords2D;
        for (int i = 0; texc; ++i)
        {
            if (texc & 1u)
            {
                uint32_t *w = ps3tc_gcm_reserve(ctx, 2);
                if (!w) return;
                *w++ = PS3TC_GCM_METHOD(NV40TCL_TEX_COORD_CONTROL(i), 1);
                *w++ = (tc2d & 1u);       /* (tc3d<<4) | tc2d; tc3d = 0 */
                PS3TC_GCM_DEBUG_PACKET(ctx->current - (2), w - (ctx->current - (2)));
            }
            texc >>= 1;
            tc2d >>= 1;
        }
    }

    /* FP_CONTROL:
     *   bits 0-7 : low-byte flags encoding output register mode + KIL.
     *              Matches PSL1GHT cgcomp (compilerfp.cpp):
     *                0x40 = output from R0 (32-bit float)
     *                0x0e = output from H0 (half-precision)
     *                0x80 = shader uses KIL
     *              The CgBinaryFragmentProgram.outputFromH0 flag tells
     *              us which output register the system Cg compiler
     *              used.  Observed: the system basic-triangle FP had
     *              outputFromH0=0 (R0) and rendered solid black because
     *              we weren't setting 0x40
     *              — the HW then had no defined output register.
     *   bit  10  : program valid / enable — must be set for the FP
     *              to actually execute.
     *   bits 24-31: number of temps (register-count, clamped ≥ 2 —
     *              NV40 requires a minimum of 2 allocated temps).
     *
     *   The word itself is built by ps3tc_fp_control_word() in
     *   gcm_fp_control.h - the ONE builder, shared with
     *   cellGcmSetFragmentProgramLoad below and with PSGL.  That header
     *   carries every bit's provenance, including the depth-export bit
     *   (0x0e, measured 2026-09-06) that no copy of this arithmetic had
     *   forwarded, and the unresolved collision with the H0 reading. */
    {
        const uint32_t fpcontrol = ps3tc_fp_control_word(
            fp->outputFromH0, fp->depthReplace, fp->pixelKill,
            fp->registerCount);
        const uint32_t low = fpcontrol & 0xffu;
        const uint32_t num_regs = fpcontrol >> PS3TC_FP_CONTROL_REGS_SHIFT;

        PS3TC_TRACE("SetFP fp_control=0x%08x (low=0x%x num_regs=%u)\n",
                    (unsigned)fpcontrol, (unsigned)low, (unsigned)num_regs);
        /* Read only by the trace, which compiles to nothing by default. */
        (void)low;
        (void)num_regs;

        uint32_t *w = ps3tc_gcm_reserve(ctx, 2);
        if (!w) return;
        *w++ = PS3TC_GCM_METHOD(NV40TCL_FP_CONTROL, 1);
        *w++ = fpcontrol;
        PS3TC_GCM_DEBUG_PACKET(ctx->current - (2), w - (ctx->current - (2)));
    }
}

/* unsafe twin: the same words, no room check (the caller guarantees it) */
static inline void cellGcmSetFragmentProgramUnsafe(CellGcmContextData *ctx,
                                             CGprogram prog, uint32_t offset)
{
    if (!ctx || !prog) return;

    const CgBinaryProgram *p = (const CgBinaryProgram *)prog;
    const CgBinaryFragmentProgram *fp =
        (const CgBinaryFragmentProgram *)((const uint8_t *)p + p->program);

    PS3TC_TRACE("SetFP offset=0x%08x inst=%u regs=%u tc_in=0x%04x tc_2d=0x%04x outH0=%u kil=%u\n",
                (unsigned)offset, (unsigned)fp->instructionCount,
                (unsigned)fp->registerCount,
                (unsigned)fp->texCoordsInputMask,
                (unsigned)fp->texCoords2D,
                (unsigned)fp->outputFromH0,
                (unsigned)fp->pixelKill);

    /* Bind the FP ucode address.  The lower 29 bits carry the byte
     * offset within RSX memory; bit 0 of the header-byte carries
     * location (LOCAL vs RSX) — PSL1GHT writes (location+1) | offset
     * which matches the system-runtime convention. */
    {
        uint32_t *w = ctx->current;
        ctx->current += (2);
        *w++ = PS3TC_GCM_METHOD(NV40TCL_FP_ADDRESS, 1);
        *w++ = ((uint32_t)GCM_LOCATION_RSX + 1u) | (offset & 0x1fffffffu);
        PS3TC_GCM_DEBUG_PACKET(ctx->current - (2), w - (ctx->current - (2)));
#if defined(PS3TC_PROF_AUTO) && !defined(PS3TC_PROF_AUTO_NO_FP_HOOK)
        /* PS3_PROF_AUTO: the automatic profiler records this context's program offset with later operations */
        ps3dk_prof__auto_fragment_program((struct _gcmCtxData *)ctx, offset);
        if (__atomic_load_n(&ps3dk_prof__rsxf_active, __ATOMIC_RELAXED)) {
            ps3dk_prof__rsxf_fp_bind((struct _gcmCtxData *)ctx, (const uint8_t *)p + p->ucode, p->ucodeSize, offset);
            ps3dk_prof__rsxf_container_bind((struct _gcmCtxData *)ctx, p, 2u);
        }
#endif
    }

    /* Reference cellGcmSetFragmentProgramOffset refreshes the VP output
     * mask from the FP's declared inputs after binding FP_ADDRESS.  This
     * keeps raster interpolation state coherent across FP switches. */
    {
        uint32_t *w = ctx->current;
        ctx->current += (2);
        *w++ = PS3TC_GCM_METHOD(NV40TCL_VP_RESULT_EN, 1);
        *w++ = fp->attributeInputMask | 0x20u;
        PS3TC_GCM_DEBUG_PACKET(ctx->current - (2), w - (ctx->current - (2)));
    }

    /* One TEX_COORD_CONTROL write per texcoord the FP actually reads.
     * CgBinaryFragmentProgram exposes texCoordsInputMask + texCoords2D
     * but not a separate 3D mask; we default 3D to 0 and revisit when
     * cube / volume-texture samples surface the gap. */
    {
        uint32_t texc  = fp->texCoordsInputMask;
        uint32_t tc2d  = fp->texCoords2D;
        for (int i = 0; texc; ++i)
        {
            if (texc & 1u)
            {
                uint32_t *w = ctx->current;
                ctx->current += (2);
                *w++ = PS3TC_GCM_METHOD(NV40TCL_TEX_COORD_CONTROL(i), 1);
                *w++ = (tc2d & 1u);       /* (tc3d<<4) | tc2d; tc3d = 0 */
                PS3TC_GCM_DEBUG_PACKET(ctx->current - (2), w - (ctx->current - (2)));
            }
            texc >>= 1;
            tc2d >>= 1;
        }
    }

    /* FP_CONTROL:
     *   bits 0-7 : low-byte flags encoding output register mode + KIL.
     *              Matches PSL1GHT cgcomp (compilerfp.cpp):
     *                0x40 = output from R0 (32-bit float)
     *                0x0e = output from H0 (half-precision)
     *                0x80 = shader uses KIL
     *              The CgBinaryFragmentProgram.outputFromH0 flag tells
     *              us which output register the system Cg compiler
     *              used.  Observed: the system basic-triangle FP had
     *              outputFromH0=0 (R0) and rendered solid black because
     *              we weren't setting 0x40
     *              — the HW then had no defined output register.
     *   bit  10  : program valid / enable — must be set for the FP
     *              to actually execute.
     *   bits 24-31: number of temps (register-count, clamped ≥ 2 —
     *              NV40 requires a minimum of 2 allocated temps).
     *
     *   The word itself is built by ps3tc_fp_control_word() in
     *   gcm_fp_control.h - the ONE builder, shared with
     *   cellGcmSetFragmentProgramLoad below and with PSGL.  That header
     *   carries every bit's provenance, including the depth-export bit
     *   (0x0e, measured 2026-09-06) that no copy of this arithmetic had
     *   forwarded, and the unresolved collision with the H0 reading. */
    {
        const uint32_t fpcontrol = ps3tc_fp_control_word(
            fp->outputFromH0, fp->depthReplace, fp->pixelKill,
            fp->registerCount);
        const uint32_t low = fpcontrol & 0xffu;
        const uint32_t num_regs = fpcontrol >> PS3TC_FP_CONTROL_REGS_SHIFT;

        PS3TC_TRACE("SetFP fp_control=0x%08x (low=0x%x num_regs=%u)\n",
                    (unsigned)fpcontrol, (unsigned)low, (unsigned)num_regs);
        /* Read only by the trace, which compiles to nothing by default. */
        (void)low;
        (void)num_regs;

        uint32_t *w = ctx->current;
        ctx->current += (2);
        *w++ = PS3TC_GCM_METHOD(NV40TCL_FP_CONTROL, 1);
        *w++ = fpcontrol;
        PS3TC_GCM_DEBUG_PACKET(ctx->current - (2), w - (ctx->current - (2)));
    }
}

static inline uint32_t ps3tc_cgb_fp_control(
    const CellCgbFragmentProgramConfiguration *conf)
{
    /* The CellCgb configuration path.  Until 2026-09-06 this copy read
     * fragmentControl bits 16 and 18 and never 17 (depthReplace), and a
     * fix to the CGprogram path above missed it: one builder now. */
    return ps3tc_fp_control_from_cgb(conf->fragmentControl,
                                     conf->registerCount);
}

/* The CellCgb configuration loads (context forms; the no-context forms are
 * C++ overloads at the end of this header, PPU only). */
static inline void cellGcmSetVertexProgramLoadSlot(CellGcmContextData *thisContext, uint32_t loadSlot,
                                                   uint32_t instCount,
                                                   const void *ucode)
{
    CellGcmContextData *ctx = thisContext;
    const uint32_t *src = (const uint32_t *)ucode;
    if (!ctx || !src || instCount == 0u || instCount > 512u) return;

    const uint32_t packet_count = (instCount + 6u) / 7u;
    const uint32_t reserve = 3u + packet_count + instCount * 4u;
    uint32_t *w = ps3tc_gcm_reserve(ctx, reserve);
    if (!w) return;

    *w++ = PS3TC_GCM_METHOD(NV40TCL_VP_UPLOAD_FROM_ID, 2);
    *w++ = loadSlot;
    *w++ = loadSlot;

    for (uint32_t i = 0u; i < instCount; )
    {
        const uint32_t batch = ((instCount - i) > 7u) ? 7u : (instCount - i);
        *w++ = PS3TC_GCM_METHOD(NV40TCL_VP_UPLOAD_INST(0), batch * 4u);
        memcpy(w, src, batch * 4u * sizeof(uint32_t));
        w += batch * 4u;
        src += batch * 4u;
        i += batch;
    }
    PS3TC_GCM_DEBUG_PACKET(ctx->current - (reserve), w - (ctx->current - (reserve)));
}

static inline void cellGcmSetVertexProgramLoad(CellGcmContextData *thisContext,
    const CellCgbVertexProgramConfiguration *conf,
    const void *ucode)
{
    CellGcmContextData *ctx = thisContext;
    if (!ctx || !conf || !ucode) return;
    if (conf->instructionCount == 0u || conf->instructionCount > 512u) return;

    cellGcmSetVertexProgramLoadSlot(ctx, conf->instructionSlot,
                                    conf->instructionCount,
                                    ucode);

    uint32_t *w = ps3tc_gcm_reserve(ctx, 2u);
    if (!w) return;
    *w++ = PS3TC_GCM_METHOD(NV40TCL_VP_ATTRIB_EN, 1);
    *w++ = conf->attributeInputMask;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - (2u), w - (ctx->current - (2u)));

    w = ps3tc_gcm_reserve(ctx, 2u);
    if (!w) return;
    *w++ = PS3TC_GCM_METHOD(NV40TCL_TRANSFORM_TIMEOUT, 1);
    *w++ = (conf->registerCount <= 32u) ? 0x0020FFFFu : 0x0030FFFFu;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - (2u), w - (ctx->current - (2u)));
}

static inline void cellGcmSetFragmentProgramLoadLocation(CellGcmContextData *thisContext,
    const CellCgbFragmentProgramConfiguration *conf,
    uint32_t location)
{
    CellGcmContextData *ctx = thisContext;
    uint32_t *w;
    if (!ctx || !conf) return;

    w = ps3tc_gcm_reserve(ctx, 2u);
    if (!w) return;
    *w++ = PS3TC_GCM_METHOD(NV40TCL_FP_ADDRESS, 1);
    *w++ = (location + 1u) | (conf->offset & 0x1fffffffu);
    PS3TC_GCM_DEBUG_PACKET(ctx->current - (2u), w - (ctx->current - (2u)));

    w = ps3tc_gcm_reserve(ctx, 2u);
    if (!w) return;
    *w++ = PS3TC_GCM_METHOD(NV40TCL_VP_RESULT_EN, 1);
    *w++ = conf->attributeInputMask | 0x20u;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - (2u), w - (ctx->current - (2u)));

    uint32_t texcoords = conf->texCoordsInputMask;
    uint32_t texcoords_2d = conf->texCoords2D;
    uint32_t texcoords_centroid = conf->texCoordsCentroid;
    for (uint32_t i = 0u; texcoords; ++i)
    {
        if (texcoords & 1u)
        {
            w = ps3tc_gcm_reserve(ctx, 2u);
            if (!w) return;
            *w++ = PS3TC_GCM_METHOD(NV40TCL_TEX_COORD_CONTROL(i), 1);
            *w++ = (texcoords_2d & 1u) |
                   ((texcoords_centroid & 1u) << 4);
                   PS3TC_GCM_DEBUG_PACKET(ctx->current - (2u), w - (ctx->current - (2u)));
        }
        texcoords >>= 1;
        texcoords_2d >>= 1;
        texcoords_centroid >>= 1;
    }

    w = ps3tc_gcm_reserve(ctx, 2u);
    if (!w) return;
    *w++ = PS3TC_GCM_METHOD(NV40TCL_FP_CONTROL, 1);
    *w++ = ps3tc_cgb_fp_control(conf);
    PS3TC_GCM_DEBUG_PACKET(ctx->current - (2u), w - (ctx->current - (2u)));
}

static inline void cellGcmSetFragmentProgramLoad(CellGcmContextData *thisContext,
    const CellCgbFragmentProgramConfiguration *conf)
{
    cellGcmSetFragmentProgramLoadLocation(thisContext, conf, GCM_LOCATION_RSX);
}

/* unsafe twins: the same words, no room checks (the caller guarantees them) */
static inline void cellGcmSetVertexProgramLoadSlotUnsafe(CellGcmContextData *thisContext, uint32_t loadSlot,
                                                   uint32_t instCount,
                                                   const void *ucode)
{
    CellGcmContextData *ctx = thisContext;
    const uint32_t *src = (const uint32_t *)ucode;
    if (!ctx || !src || instCount == 0u || instCount > 512u) return;

    const uint32_t packet_count = (instCount + 6u) / 7u;
    const uint32_t reserve = 3u + packet_count + instCount * 4u;
    uint32_t *w = ctx->current;
    ctx->current += (reserve);

    *w++ = PS3TC_GCM_METHOD(NV40TCL_VP_UPLOAD_FROM_ID, 2);
    *w++ = loadSlot;
    *w++ = loadSlot;

    for (uint32_t i = 0u; i < instCount; )
    {
        const uint32_t batch = ((instCount - i) > 7u) ? 7u : (instCount - i);
        *w++ = PS3TC_GCM_METHOD(NV40TCL_VP_UPLOAD_INST(0), batch * 4u);
        memcpy(w, src, batch * 4u * sizeof(uint32_t));
        w += batch * 4u;
        src += batch * 4u;
        i += batch;
    }
    PS3TC_GCM_DEBUG_PACKET(ctx->current - (reserve), w - (ctx->current - (reserve)));
}

static inline void cellGcmSetVertexProgramLoadUnsafe(CellGcmContextData *thisContext,
    const CellCgbVertexProgramConfiguration *conf,
    const void *ucode)
{
    CellGcmContextData *ctx = thisContext;
    if (!ctx || !conf || !ucode) return;
    if (conf->instructionCount == 0u || conf->instructionCount > 512u) return;

    cellGcmSetVertexProgramLoadSlotUnsafe(ctx, conf->instructionSlot,
                                    conf->instructionCount,
                                    ucode);

    uint32_t *w = ctx->current;
    ctx->current += (2u);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_VP_ATTRIB_EN, 1);
    *w++ = conf->attributeInputMask;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - (2u), w - (ctx->current - (2u)));

    w = ctx->current;
    ctx->current += (2u);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_TRANSFORM_TIMEOUT, 1);
    *w++ = (conf->registerCount <= 32u) ? 0x0020FFFFu : 0x0030FFFFu;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - (2u), w - (ctx->current - (2u)));
}

static inline void cellGcmSetFragmentProgramLoadLocationUnsafe(CellGcmContextData *thisContext,
    const CellCgbFragmentProgramConfiguration *conf,
    uint32_t location)
{
    CellGcmContextData *ctx = thisContext;
    uint32_t *w;
    if (!ctx || !conf) return;

    w = ctx->current;
    ctx->current += (2u);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_FP_ADDRESS, 1);
    *w++ = (location + 1u) | (conf->offset & 0x1fffffffu);
    PS3TC_GCM_DEBUG_PACKET(ctx->current - (2u), w - (ctx->current - (2u)));

    w = ctx->current;
    ctx->current += (2u);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_VP_RESULT_EN, 1);
    *w++ = conf->attributeInputMask | 0x20u;
    PS3TC_GCM_DEBUG_PACKET(ctx->current - (2u), w - (ctx->current - (2u)));

    uint32_t texcoords = conf->texCoordsInputMask;
    uint32_t texcoords_2d = conf->texCoords2D;
    uint32_t texcoords_centroid = conf->texCoordsCentroid;
    for (uint32_t i = 0u; texcoords; ++i)
    {
        if (texcoords & 1u)
        {
            w = ctx->current;
            ctx->current += (2u);
            *w++ = PS3TC_GCM_METHOD(NV40TCL_TEX_COORD_CONTROL(i), 1);
            *w++ = (texcoords_2d & 1u) |
                   ((texcoords_centroid & 1u) << 4);
                   PS3TC_GCM_DEBUG_PACKET(ctx->current - (2u), w - (ctx->current - (2u)));
        }
        texcoords >>= 1;
        texcoords_2d >>= 1;
        texcoords_centroid >>= 1;
    }

    w = ctx->current;
    ctx->current += (2u);
    *w++ = PS3TC_GCM_METHOD(NV40TCL_FP_CONTROL, 1);
    *w++ = ps3tc_cgb_fp_control(conf);
    PS3TC_GCM_DEBUG_PACKET(ctx->current - (2u), w - (ctx->current - (2u)));
}

static inline void cellGcmSetFragmentProgramLoadUnsafe(CellGcmContextData *thisContext,
    const CellCgbFragmentProgramConfiguration *conf)
{
    cellGcmSetFragmentProgramLoadLocationUnsafe(thisContext, conf, GCM_LOCATION_RSX);
}


/* -------------------------------------------------------------------- *
 * Uniform upload — writes `rows` four-float rows to the VP constant
 * bank starting at the parameter's resource index.
 * -------------------------------------------------------------------- */
static inline unsigned ps3tc_cg_rows_for_type(uint32_t type)
{
    switch (type)
    {
    case CG_FLOAT4x4: case CG_FLOAT4x3: case CG_FLOAT4x2: case CG_FLOAT4x1:
    case CG_HALF4x4:  case CG_HALF4x3:  case CG_HALF4x2:  case CG_HALF4x1:
    case CG_FIXED4x4: case CG_FIXED4x3: case CG_FIXED4x2: case CG_FIXED4x1:
    case CG_INT4x4:   case CG_INT4x3:   case CG_INT4x2:   case CG_INT4x1:
    case CG_BOOL4x4:  case CG_BOOL4x3:  case CG_BOOL4x2:  case CG_BOOL4x1:
        return 4;
    case CG_FLOAT3x4: case CG_FLOAT3x3: case CG_FLOAT3x2: case CG_FLOAT3x1:
    case CG_HALF3x4:  case CG_HALF3x3:  case CG_HALF3x2:  case CG_HALF3x1:
    case CG_FIXED3x4: case CG_FIXED3x3: case CG_FIXED3x2: case CG_FIXED3x1:
    case CG_INT3x4:   case CG_INT3x3:   case CG_INT3x2:   case CG_INT3x1:
    case CG_BOOL3x4:  case CG_BOOL3x3:  case CG_BOOL3x2:  case CG_BOOL3x1:
        return 3;
    case CG_FLOAT2x4: case CG_FLOAT2x3: case CG_FLOAT2x2: case CG_FLOAT2x1:
    case CG_HALF2x4:  case CG_HALF2x3:  case CG_HALF2x2:  case CG_HALF2x1:
    case CG_FIXED2x4: case CG_FIXED2x3: case CG_FIXED2x2: case CG_FIXED2x1:
    case CG_INT2x4:   case CG_INT2x3:   case CG_INT2x2:   case CG_INT2x1:
    case CG_BOOL2x4:  case CG_BOOL2x3:  case CG_BOOL2x2:  case CG_BOOL2x1:
        return 2;
    default:
        return 1;
    }
}

static inline unsigned ps3tc_cg_cols_for_type(uint32_t type)
{
    switch (type)
    {
    case CG_FLOAT4:   case CG_HALF4:   case CG_FIXED4:   case CG_INT4:   case CG_BOOL4:
    case CG_FLOAT1x4: case CG_FLOAT2x4: case CG_FLOAT3x4: case CG_FLOAT4x4:
    case CG_HALF1x4:  case CG_HALF2x4:  case CG_HALF3x4:  case CG_HALF4x4:
    case CG_FIXED1x4: case CG_FIXED2x4: case CG_FIXED3x4: case CG_FIXED4x4:
    case CG_INT1x4:   case CG_INT2x4:   case CG_INT3x4:   case CG_INT4x4:
    case CG_BOOL1x4:  case CG_BOOL2x4:  case CG_BOOL3x4:  case CG_BOOL4x4:
        return 4;
    case CG_FLOAT3:   case CG_HALF3:   case CG_FIXED3:   case CG_INT3:   case CG_BOOL3:
    case CG_FLOAT1x3: case CG_FLOAT2x3: case CG_FLOAT3x3: case CG_FLOAT4x3:
    case CG_HALF1x3:  case CG_HALF2x3:  case CG_HALF3x3:  case CG_HALF4x3:
    case CG_FIXED1x3: case CG_FIXED2x3: case CG_FIXED3x3: case CG_FIXED4x3:
    case CG_INT1x3:   case CG_INT2x3:   case CG_INT3x3:   case CG_INT4x3:
    case CG_BOOL1x3:  case CG_BOOL2x3:  case CG_BOOL3x3:  case CG_BOOL4x3:
        return 3;
    case CG_FLOAT2:   case CG_HALF2:   case CG_FIXED2:   case CG_INT2:   case CG_BOOL2:
    case CG_FLOAT1x2: case CG_FLOAT2x2: case CG_FLOAT3x2: case CG_FLOAT4x2:
    case CG_HALF1x2:  case CG_HALF2x2:  case CG_HALF3x2:  case CG_HALF4x2:
    case CG_FIXED1x2: case CG_FIXED2x2: case CG_FIXED3x2: case CG_FIXED4x2:
    case CG_INT1x2:   case CG_INT2x2:   case CG_INT3x2:   case CG_INT4x2:
    case CG_BOOL1x2:  case CG_BOOL2x2:  case CG_BOOL3x2:  case CG_BOOL4x2:
        return 2;
    default:
        return 1;
    }
}

static inline uint32_t ps3tc_cg_swap_f32_16(float v)
{
    union {
        float f;
        uint32_t u;
    } d;
    d.f = v;
    return ((d.u >> 16) & 0xffffu) | ((d.u & 0xffffu) << 16);
}

static inline void cellGcmSetVertexProgramParameter(CellGcmContextData *ctx,
                                                    CGparameter param,
                                                    const float *values)
{
    if (!ctx || !param || !values) return;

    const CgBinaryParameter *pp = (const CgBinaryParameter *)param;
    if (pp->resIndex < 0) return;

    const unsigned rows  = ps3tc_cg_rows_for_type(pp->type);
    const unsigned words = rows * 4u;

    PS3TC_TRACE("SetVPParam resIndex=%d type=%u rows=%u first=[%g %g %g %g]\n",
                (int)pp->resIndex, (unsigned)pp->type, rows,
                values[0], values[1], values[2], values[3]);

    /* NV40TCL_VP_UPLOAD_CONST_ID sits at 0x1efc, UPLOAD_CONST_X(0) at
     * 0x1f00 — i.e. exactly 4 bytes further.  One method header with
     * count = (1 + words) has the hardware write the ID first, then
     * auto-increment to 0x1f00 and stream the float payload through
     * CONST_X(0) / Y(0) / Z(0) / W(0) / X(1) / … in one atomic command.
     * Issuing UPLOAD_CONST_ID and UPLOAD_CONST_X(0) as two separate
     * commands doesn't behave the same — the hardware appears to
     * reset the upload state between them and the subsequent draw
     * takes stale / undefined constant values. */
    uint32_t *w = ps3tc_gcm_reserve(ctx, 2u + words);
    if (!w) return;

    *w++ = PS3TC_GCM_METHOD(NV40TCL_VP_UPLOAD_CONST_ID, words + 1u);
    *w++ = (uint32_t)pp->resIndex;
    memcpy(w, values, words * sizeof(uint32_t));   /* fills the rest of the reservation */
    PS3TC_GCM_DEBUG_PACKET(ctx->current - (2u + words), 2u + words);
}

/* unsafe twin: the same words, no room check (the caller guarantees it) */
static inline void cellGcmSetVertexProgramParameterUnsafe(CellGcmContextData *ctx,
                                                    CGparameter param,
                                                    const float *values)
{
    if (!ctx || !param || !values) return;

    const CgBinaryParameter *pp = (const CgBinaryParameter *)param;
    if (pp->resIndex < 0) return;

    const unsigned rows  = ps3tc_cg_rows_for_type(pp->type);
    const unsigned words = rows * 4u;

    PS3TC_TRACE("SetVPParam resIndex=%d type=%u rows=%u first=[%g %g %g %g]\n",
                (int)pp->resIndex, (unsigned)pp->type, rows,
                values[0], values[1], values[2], values[3]);

    /* NV40TCL_VP_UPLOAD_CONST_ID sits at 0x1efc, UPLOAD_CONST_X(0) at
     * 0x1f00 — i.e. exactly 4 bytes further.  One method header with
     * count = (1 + words) has the hardware write the ID first, then
     * auto-increment to 0x1f00 and stream the float payload through
     * CONST_X(0) / Y(0) / Z(0) / W(0) / X(1) / … in one atomic command.
     * Issuing UPLOAD_CONST_ID and UPLOAD_CONST_X(0) as two separate
     * commands doesn't behave the same — the hardware appears to
     * reset the upload state between them and the subsequent draw
     * takes stale / undefined constant values. */
    uint32_t *w = ctx->current;
    ctx->current += (2u + words);

    *w++ = PS3TC_GCM_METHOD(NV40TCL_VP_UPLOAD_CONST_ID, words + 1u);
    *w++ = (uint32_t)pp->resIndex;
    memcpy(w, values, words * sizeof(uint32_t));   /* fills the rest of the reservation */
    PS3TC_GCM_DEBUG_PACKET(ctx->current - (2u + words), 2u + words);
}

/* Multi-register VP constant write — single packet, count*4 floats.
 * Used by skinning paths to bind joint-matrix arrays.  Forwards to
 * PSL1GHT's rsxLoadVertexProgramParameterBlock since the encoding is
 * the same auto-incrementing UPLOAD_CONST_ID stream as our single-
 * register variant above. */
static inline void cellGcmSetVertexProgramParameterBlock(CellGcmContextData *ctx,
                                                         uint32_t baseConst,
                                                         uint32_t constCount,
                                                         const float *values)
{
    if (!ctx || constCount == 0u || !values) return;
    rsxLoadVertexProgramParameterBlock(ctx, baseConst, constCount, values);
}

/* Patch a fragment-program embedded constant in RSX local memory at
 * addrOffset.  The platform ABI emits the patch through the FIFO's
 * inline-transfer path, which keeps RSX-side program/cache state in
 * lockstep with the command stream. */
static inline void cellGcmSetFragmentProgramParameter(CellGcmContextData *ctx,
                                                      CGprogram prog,
                                                      CGparameter param,
                                                      const float *values,
                                                      uint32_t addrOffset)
{
    if (!prog || !param || !values || !addrOffset) return;

    const CgBinaryParameter *pp = (const CgBinaryParameter *)param;

    /* Matrix-uniform detection: the established compiler emits row leaves pp+1..pp+N
     * for float4x4 and half4x4 uniforms.  The parent has embeddedConst=0
     * (no direct slots); the row leaves carry the actual ucode patch
     * points.  We must gate on resource type to avoid matching varyings,
     * output colors, and function entries that also fall in the matrix
     * type range. */
    const uint32_t type = (uint32_t)pp->type;
    const uint32_t is_matrix =
        (((type >= 1049u && type <= 1064u) || (type >= 1029u && type <= 1044u))
         && pp->res == 0x0CB8u);

    if (!is_matrix) {
        /* Non-matrix uniform: patch only the active scalar/vector words. */
        if (!pp->embeddedConst) return;

        const uint32_t *embed =
            (const uint32_t *)((const uint8_t *)prog + pp->embeddedConst);

        if (!embed) return;

        const uint32_t words = ps3tc_cg_cols_for_type(pp->type);
        const uint32_t cnt = embed[0];
        for (uint32_t i = 1; i <= cnt; ++i) {
            uint32_t off = embed[i];
            uint32_t params[4] = { 0, 0, 0, 0 };
            for (uint32_t j = 0; j < words; ++j)
                params[j] = ps3tc_cg_swap_f32_16(values[j]);
            ps3tc_gcm_inline_transfer(ctx, addrOffset + off, params, words,
                                      GCM_LOCATION_RSX);
        }
        return;
    }

    /* Matrix uniform: walk row leaves pp+1..pp+N.  Each leaf is a
     * float4 parameter whose embeddedConst list points into the ucode
     * slots that need the row values.  A per-leaf var gate (0x1006 =
     * CG_UNIFORM per the established compiler encoding) stops the walk if we overrun
     * the row-leave sequence into unrelated parameters. */
    {
        const unsigned rows = ps3tc_cg_rows_for_type(pp->type);

        const CgBinaryParameter *leaf = pp + 1;
        for (unsigned r = 0; r < rows; ++r, ++leaf) {
            if (leaf->var != 0x1006u) break;  /* safety: stop at non-uniform */
            if (!leaf->embeddedConst) continue; /* row unreferenced (dead code) */

            const uint32_t *embed =
                (const uint32_t *)((const uint8_t *)prog + leaf->embeddedConst);
            if (!embed) continue;

            const uint32_t cnt = embed[0];
            for (uint32_t i = 1; i <= cnt; ++i) {
                uint32_t off = embed[i];
                uint32_t params[4] = {
                    ps3tc_cg_swap_f32_16(values[r * 4 + 0]),
                    ps3tc_cg_swap_f32_16(values[r * 4 + 1]),
                    ps3tc_cg_swap_f32_16(values[r * 4 + 2]),
                    ps3tc_cg_swap_f32_16(values[r * 4 + 3]),
                };
                ps3tc_gcm_inline_transfer(ctx, addrOffset + off, params, 4,
                                          GCM_LOCATION_RSX);
            }
        }
    }
}

/* unsafe twin: the same words, no room check (the caller guarantees it) */
static inline void cellGcmSetFragmentProgramParameterUnsafe(CellGcmContextData *ctx,
                                                      CGprogram prog,
                                                      CGparameter param,
                                                      const float *values,
                                                      uint32_t addrOffset)
{
    if (!prog || !param || !values || !addrOffset) return;

    const CgBinaryParameter *pp = (const CgBinaryParameter *)param;

    /* Matrix-uniform detection: the established compiler emits row leaves pp+1..pp+N
     * for float4x4 and half4x4 uniforms.  The parent has embeddedConst=0
     * (no direct slots); the row leaves carry the actual ucode patch
     * points.  We must gate on resource type to avoid matching varyings,
     * output colors, and function entries that also fall in the matrix
     * type range. */
    const uint32_t type = (uint32_t)pp->type;
    const uint32_t is_matrix =
        (((type >= 1049u && type <= 1064u) || (type >= 1029u && type <= 1044u))
         && pp->res == 0x0CB8u);

    if (!is_matrix) {
        /* Non-matrix uniform: patch only the active scalar/vector words. */
        if (!pp->embeddedConst) return;

        const uint32_t *embed =
            (const uint32_t *)((const uint8_t *)prog + pp->embeddedConst);

        if (!embed) return;

        const uint32_t words = ps3tc_cg_cols_for_type(pp->type);
        const uint32_t cnt = embed[0];
        for (uint32_t i = 1; i <= cnt; ++i) {
            uint32_t off = embed[i];
            uint32_t params[4] = { 0, 0, 0, 0 };
            for (uint32_t j = 0; j < words; ++j)
                params[j] = ps3tc_cg_swap_f32_16(values[j]);
            ps3tc_gcm_inline_transfer_unsafe(ctx, addrOffset + off, params, words,
                                      GCM_LOCATION_RSX);
        }
        return;
    }

    /* Matrix uniform: walk row leaves pp+1..pp+N.  Each leaf is a
     * float4 parameter whose embeddedConst list points into the ucode
     * slots that need the row values.  A per-leaf var gate (0x1006 =
     * CG_UNIFORM per the established compiler encoding) stops the walk if we overrun
     * the row-leave sequence into unrelated parameters. */
    {
        const unsigned rows = ps3tc_cg_rows_for_type(pp->type);

        const CgBinaryParameter *leaf = pp + 1;
        for (unsigned r = 0; r < rows; ++r, ++leaf) {
            if (leaf->var != 0x1006u) break;  /* safety: stop at non-uniform */
            if (!leaf->embeddedConst) continue; /* row unreferenced (dead code) */

            const uint32_t *embed =
                (const uint32_t *)((const uint8_t *)prog + leaf->embeddedConst);
            if (!embed) continue;

            const uint32_t cnt = embed[0];
            for (uint32_t i = 1; i <= cnt; ++i) {
                uint32_t off = embed[i];
                uint32_t params[4] = {
                    ps3tc_cg_swap_f32_16(values[r * 4 + 0]),
                    ps3tc_cg_swap_f32_16(values[r * 4 + 1]),
                    ps3tc_cg_swap_f32_16(values[r * 4 + 2]),
                    ps3tc_cg_swap_f32_16(values[r * 4 + 3]),
                };
                ps3tc_gcm_inline_transfer_unsafe(ctx, addrOffset + off, params, 4,
                                          GCM_LOCATION_RSX);
            }
        }
    }
}

/* cellGcmSetFragmentProgramControl — the platform-ABI command emitter
 * that sets the NV40TCL_FP_CONTROL word from a loaded Cg program.
 *
 * Derives the control word through the ONE builder
 * ps3tc_fp_control_word() (outputFromH0 / depthReplace / pixelKill /
 * registerCount).  The controlTxp bit (bit 15) matches the
 * "allowTex" bit the rsx* emitter uses for the SAME command
 * (commands_impl.h:718, rsxSetFragmentProgramControl).
 * reserved0 / reserved1 are accepted to match the canonical parameter
 * list; neither is used by the command itself.
 *
 * Safe:   ps3tc_gcm_reserve (callback on FIFO overflow)
 * Unsafe: writes directly to ctx->current, assumes space pre-allocated */
static inline void cellGcmSetFragmentProgramControl(CellGcmContextData *thisContext,
                                                    CGprogram prog,
                                                    uint8_t controlTxp,
                                                    uint8_t reserved0,
                                                    uint8_t reserved1)
{
    if (!thisContext || !prog) return;
    (void)reserved0;
    (void)reserved1;
    const CgBinaryProgram *p = (const CgBinaryProgram *)prog;
    const CgBinaryFragmentProgram *fp =
        (const CgBinaryFragmentProgram *)((const uint8_t *)p + p->program);
    const uint32_t fpcontrol = ps3tc_fp_control_word(
        fp->outputFromH0, fp->depthReplace, fp->pixelKill,
        fp->registerCount);
    const uint32_t word = fpcontrol | ((uint32_t)controlTxp << 15u);
    uint32_t *w = ps3tc_gcm_reserve(thisContext, 2);
    if (!w) return;
    *w++ = PS3TC_GCM_METHOD(NV40TCL_FP_CONTROL, 1);
    *w++ = word;
    PS3TC_GCM_DEBUG_PACKET(thisContext->current - (2), w - (thisContext->current - (2)));
}

static inline void cellGcmSetFragmentProgramControlUnsafe(CellGcmContextData *thisContext,
                                                          CGprogram prog,
                                                          uint8_t controlTxp,
                                                          uint8_t reserved0,
                                                          uint8_t reserved1)
{
    if (!thisContext || !prog) return;
    (void)reserved0;
    (void)reserved1;
    const CgBinaryProgram *p = (const CgBinaryProgram *)prog;
    const CgBinaryFragmentProgram *fp =
        (const CgBinaryFragmentProgram *)((const uint8_t *)p + p->program);
    const uint32_t fpcontrol = ps3tc_fp_control_word(
        fp->outputFromH0, fp->depthReplace, fp->pixelKill,
        fp->registerCount);
    const uint32_t word = fpcontrol | ((uint32_t)controlTxp << 15u);
    uint32_t *w = thisContext->current;
    thisContext->current += 2;
    *w++ = PS3TC_GCM_METHOD(NV40TCL_FP_CONTROL, 1);
    *w++ = word;
    PS3TC_GCM_DEBUG_PACKET(thisContext->current - 2, 2);
}

#ifdef __cplusplus
}
#endif

/* Cell OS-convention no-context C++ overloads — forward through the
 * gCellGcmCurrentContext global.  PPU only: the SPU has no current context. */
#if defined(__cplusplus) && !defined(__SPU__)

static inline void cellGcmSetVertexProgram(CGprogram prog, void *ucode)
{ cellGcmSetVertexProgram(gCellGcmCurrentContext, prog, ucode); }

static inline void cellGcmSetFragmentProgram(CGprogram prog, uint32_t offset)
{ cellGcmSetFragmentProgram(gCellGcmCurrentContext, prog, offset); }

static inline void cellGcmSetVertexProgramParameter(CGparameter param,
                                                    const float *values)
{ cellGcmSetVertexProgramParameter(gCellGcmCurrentContext, param, values); }

static inline void cellGcmSetVertexProgramParameterBlock(uint32_t baseConst,
                                                         uint32_t constCount,
                                                         const float *values)
{ cellGcmSetVertexProgramParameterBlock(gCellGcmCurrentContext, baseConst,
                                        constCount, values); }

static inline void cellGcmSetFragmentProgramParameter(CGprogram prog,
                                                      CGparameter param,
                                                      const float *values,
                                                      uint32_t addrOffset)
{ cellGcmSetFragmentProgramParameter(gCellGcmCurrentContext, prog, param,
                                     values, addrOffset); }

static inline void cellGcmSetVertexProgramLoadSlot(uint32_t loadSlot, uint32_t instCount, const void *ucode)
{ cellGcmSetVertexProgramLoadSlot(gCellGcmCurrentContext, loadSlot, instCount, ucode); }

static inline void cellGcmSetVertexProgramLoad(const CellCgbVertexProgramConfiguration *conf, const void *ucode)
{ cellGcmSetVertexProgramLoad(gCellGcmCurrentContext, conf, ucode); }

static inline void cellGcmSetFragmentProgramLoadLocation(const CellCgbFragmentProgramConfiguration *conf, uint32_t location)
{ cellGcmSetFragmentProgramLoadLocation(gCellGcmCurrentContext, conf, location); }

static inline void cellGcmSetFragmentProgramLoad(const CellCgbFragmentProgramConfiguration *conf)
{ cellGcmSetFragmentProgramLoad(gCellGcmCurrentContext, conf); }

static inline void cellGcmSetFragmentProgramControl(CGprogram prog,
                                                    uint8_t controlTxp,
                                                    uint8_t reserved0,
                                                    uint8_t reserved1)
{ cellGcmSetFragmentProgramControl(gCellGcmCurrentContext, prog,
                                   controlTxp, reserved0, reserved1); }

static inline void cellGcmCgUploadInternalConsts(CGprogram prog)
{ cellGcmCgUploadInternalConsts(gCellGcmCurrentContext, prog); }

#endif  /* __cplusplus */

#endif  /* PS3TC_CELL_GCM_CG_BRIDGE_H */
