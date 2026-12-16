/*! \file cell/gcm.h
 \brief the platform ABI-source-compat libgcm system surface.

  Maps the cellGcm* "system function" surface (init /
  address-translation / display-buffer / flip-control / handlers /
  I/O-map management) to PSL1GHT's gcm* equivalents in libgcm_sys.a +
  librsx.

  Scope is intentionally narrow:

  - **Covered**: ~25 system functions used to bring up the RSX, register
    framebuffers, drive the flip controller, manage I/O memory, and
    install handlers.  Plus a CellGcmContextData typedef alias over
    PSL1GHT's gcmContextData (byte-identical layout - both are
    {begin, end, current, callback}).
  - **Deferred**: the entire command-emitter family (cellGcmSetSurface /
    cellGcmSetClearSurface / cellGcmSetClearColor / cellGcmSetTexture /
    cellGcmSetVertexProgram / etc., several hundred functions).  Their
    declarations live in <cell/gcm/gcm_command_c.h>; PSL1GHT's
    equivalents live in <rsx/commands_inc.h> under rsx* names.  These
    are inline command-buffer writers, not SPRX exports - porting them
    is mechanical but voluminous.  Until that lands, samples that need
    the command stream must call rsxFoo directly even if everything
    else is cellGcmFoo.

  Also deferred: cellGcmInit's "global current context" model.  The
  the platform ABI exposes gCellGcmCurrentContext as a global the inline
  command-emitters read; PSL1GHT exposes gGcmContext for the same
  purpose.  We alias the symbol so both names resolve to the same
  address.

  Function-level mapping notes:

  - cellGcmInit(cmd, io, ioAddr) wraps gcmInitBody(&gGcmContext, ...).
    The platform ABI flavour returns int32_t; PSL1GHT's returns s32; same width.
  - cellGcmAddressToOffset / cellGcmIoOffsetToAddress / cellGcmGetConfiguration
    / cellGcmGetTiledPitchSize / cellGcmMapMainMemory /
    cellGcmMapEaIoAddress / cellGcmUnmapIoAddress /
    cellGcmUnmapEaIoAddress / cellGcmMapLocalMemory /
    cellGcmGetMaxIoMapSize / cellGcmReserveIoMapSize /
    cellGcmUnreserveIoMapSize: 1:1 forwarders (PSL1GHT has same
    surface, identical signatures).
  - cellGcmSetDisplayBuffer / cellGcmSetFlipMode / cellGcmGetFlipStatus /
    cellGcmResetFlipStatus / cellGcmGetVBlankCount / cellGcmGetCurrentField:
    1:1 forwarders.
  - cellGcmSet{VBlank,Flip,Graphics,Queue,User,SecondV}Handler: 1:1
    forwarders.
  - cellGcmGetLabelAddress, cellGcmGetReport: 1:1 forwarders.
*/

#ifndef __PSL1GHT_CELL_GCM_H__
#define __PSL1GHT_CELL_GCM_H__
#include <stdio.h>   /* callers use printf/stdout without including it */
#ifndef __SPU__
#include <cell/gcm/gcm_struct.h>
#endif
#define __CELL_GCM_H__

#include <stdint.h>
#include <stddef.h>
#include <malloc.h>        /* existing Cell OS code reaches memalign via this include chain */
#include <assert.h>
#include <ppu-types.h>
#include <rsx/gcm_sys.h>
#include <rsx/rsx.h>
#include <cell/error.h>
#include <Cg/cg.h>
#include <Cg/cgBinary.h>

/* The copy used by programs that write commands themselves. */
#ifndef CELL_GCM_MEMCPY
#define CELL_GCM_MEMCPY __builtin_memcpy
#endif

#ifndef __SPU__ /* PPU only: lv2 types and timers */
#include <sys/lv2_types.h>
#include <sys/timer.h>
#endif /* !__SPU__ */

#ifdef __cplusplus
extern "C" {
#endif

/* CellGcmContextData == gcmContextData (byte-identical: {begin, end,
 * current, callback}).  In C++ the cell headers expose a real struct tag so
 * both `CellGcmContextData *` and `struct CellGcmContextData *` spellings
 * compile, while still converting to the underlying RSX context type. */
#ifndef PS3TC_CELL_GCM_CONTEXT_DATA /* normally defined by <cell/gcm/ps3tc_gcm_flip.h> */
#define PS3TC_CELL_GCM_CONTEXT_DATA
#ifdef __cplusplus
struct CellGcmContextData : public gcmContextData {};
#else
typedef gcmContextData       CellGcmContextData;
#endif
#endif
typedef gcmContextCallback   CellGcmContextCallback;

/* CellGcmConfig is NOT aliased to PSL1GHT's gcmConfiguration -
 * gcmConfiguration's localAddress / ioAddress are `void * __attribute__((mode(SI)))`
 * (32-bit pointers), which GCC sign-extends when loaded into a 64-bit
 * register.  A pointer like 0xc0000000 (top bit set) becomes
 * 0xffffffffc0000000 and crashes on first deref.  Our struct uses
 * full-width 64-bit pointers; our cellGcmGetConfiguration wrapper
 * zero-extends from the raw 24-byte kernel payload (see
 * CellGcmConfigRaw below). */
typedef struct {
    void     *localAddress;
    void     *ioAddress;
    uint32_t  localSize;
    uint32_t  ioSize;
    uint32_t  memoryFrequency;
    uint32_t  coreFrequency;
} CellGcmConfig;

#ifndef __SPU__ /* PPU only: the kernel configuration payload */
/* CellGcmConfigRaw: the kernel-interface view of the gcm config
 * syscall payload.  Empirically 24 bytes (see tests/regression/gcm-config-abi probe
 * and docs/abi/cellos-lv2-abi-spec.md section 4.1), with the two
 * pointer-shaped fields carrying 32-bit effective addresses.
 *
 * This type exists so the widener in cellGcmGetConfiguration (below)
 * can describe the raw layout without leaning on PSL1GHT's
 * gcmConfiguration (which uses `void * mode(SI)`).  Same 24-byte
 * on-the-wire layout; cleaner C-level types. */
typedef struct {
    lv2_ea32_t localAddress_ea;
    lv2_ea32_t ioAddress_ea;
    uint32_t   localSize;
    uint32_t   ioSize;
    uint32_t   memoryFrequency;
    uint32_t   coreFrequency;
} CellGcmConfigRaw;

/* Implemented in sdk/libgcm_sys_legacy/src/gcm_legacy_wrappers.c -
 * a TU that doesn't include this header, so it can reach the nidgen
 * NID stub `cellGcmGetConfiguration` without shadowing from the
 * inline below.  Fills the 24 bytes at `raw`. */
extern void _cellGcmGetConfigurationRaw(CellGcmConfigRaw *raw);
#endif /* !__SPU__ */

/* CellGcmSurface is byte-identical to PSL1GHT's gcmSurface (same 33
 * fields in the same order - verified against the platform ABI's
 * gcm_struct.h); user code that fills a CellGcmSurface and passes it
 * to cellGcmSetSurface gets reinterpreted as gcmSurface * by the
 * cellGcmSetSurface forwarder.
 *
 * Defined here as our own struct (not a typedef of gcmSurface) so we
 * can expose the platform ABI lower-case `.antialias` alongside PSL1GHT's
 * `.antiAlias` via an anonymous union without editing PSL1GHT's
 * header. */
typedef struct _cellGcmSurface {
    uint8_t  type;
    union { uint8_t antiAlias; uint8_t antialias; };
    uint8_t  colorFormat;
    uint8_t  colorTarget;
    uint8_t  colorLocation[4];    /* GCM_MAX_MRT_COUNT == 4 */
    uint32_t colorOffset[4];
    uint32_t colorPitch[4];
    uint8_t  depthFormat;
    uint8_t  depthLocation;
    uint8_t  _pad[2];
    uint32_t depthOffset;
    uint32_t depthPitch;
    uint16_t width;
    uint16_t height;
    uint16_t x;
    uint16_t y;
} CellGcmSurface;

/* CellGcmTexture is layout-compatible with PSL1GHT's gcmTexture, but
 * exposes both the rsx `. _pad` spelling and the platform ABI `. _padding`
 * spelling used by samples/common/gcmutil. */
typedef struct CellGcmTexture {
    uint8_t  format;
    uint8_t  mipmap;
    uint8_t  dimension;
    uint8_t  cubemap;
    uint32_t remap;
    uint16_t width;
    uint16_t height;
    uint16_t depth;
    uint8_t  location;
    union { uint8_t _pad; uint8_t _padding; };
    uint32_t pitch;
    uint32_t offset;
} CellGcmTexture;

/* Debug-checked commands.  An application that defines CELL_GCM_DEBUG and
 * links libgcm_cmddbg.a (in place of libgcm_cmd.a) gets every command packet
 * checked as it is written, once cellGcmDebugCheckEnable(1) has been called.
 * A failed rule calls gCellGcmDebugCheckCallback with the packet's first
 * word, or prints one line when that pointer is null, then returns; the
 * command buffer is never changed.  Assign the two callback pointers only
 * before any thread uses the checker or after all such threads have
 * stopped.  cellGcmDebugCheck(cmd) requires cmd to point at a complete
 * packet the caller owns.  Without CELL_GCM_DEBUG none of this is declared
 * and the macros below expand to nothing. */
#ifdef CELL_GCM_DEBUG
extern void (*gCellGcmDebugCallback)(CellGcmContextData *);
void cellGcmDebugFinish(CellGcmContextData *);

extern void (*gCellGcmDebugCheckCallback)(uint32_t *cmd);
void cellGcmDebugCheck(uint32_t *cmd);
void cellGcmDebugCheckEnable(uint32_t enable);
uint32_t cellGcmIsDebugCheckEnabled(void);
void cellGcmDebugTextureCheck(uint32_t *cmd, const CellGcmTexture *texture, uint8_t border);

#define CELL_GCM_DEBUG_CHECK(cmd) \
	do { if (cellGcmIsDebugCheckEnabled()) cellGcmDebugCheck(cmd); } while (0)
#define CELL_GCM_DEBUG_TEXTURE_CHECK(cmd, texture, border) \
	do { if (cellGcmIsDebugCheckEnabled()) cellGcmDebugTextureCheck((cmd), (texture), (border)); } while (0)
#define CELL_GCM_DEBUG_FINISH(con) cellGcmDebugFinish(con)
#else
#define CELL_GCM_DEBUG_CHECK(cmd) ((void)0)
#define CELL_GCM_DEBUG_TEXTURE_CHECK(cmd, texture, border) ((void)0)
#define CELL_GCM_DEBUG_FINISH(con) ((void)0)
#endif

typedef gcmTransferScale     CellGcmTransferScale;
typedef gcmTransferSurface   CellGcmTransferSurface;
typedef gcmTransferSwizzle   CellGcmTransferSwizzle;

typedef struct CellGcmReportData {
    uint64_t timer;
    uint32_t value;
    uint32_t zero;
} CellGcmReportData;

/* Notify data the RSX writes (cellGcmGetNotifyDataAddress). */
typedef struct CellGcmNotifyData {
    uint64_t timer;
    uint64_t zero;
} CellGcmNotifyData;

/* The address-conversion tables (cellGcmGetOffsetTable): one 16-bit entry per
 * megabyte.  ioAddress[ea >> 20] is the IO megabyte an effective-address
 * megabyte is mapped to, eaAddress[io >> 20] the reverse; 0xFFFF marks an
 * unmapped megabyte.  The record is the platform's: two 32-bit pointers in
 * both PPU data models (8 bytes; pinned below).  SPU code DMAs the eaAddress
 * table into local storage for the cellGcmSpu* address helpers in
 * <cell/gcm_spu.h>. */
typedef struct CellGcmOffsetTable {
    uint16_t *ioAddress ATTRIBUTE_PRXPTR;
    uint16_t *eaAddress ATTRIBUTE_PRXPTR;
} CellGcmOffsetTable;

/* Tile / Zcull descriptors used by cellGcmGetTileInfo / cellGcmGetZcullInfo
 * helpers in samples/common/gcmutil.  Layout-equivalent to the PSL1GHT
 * lower-case aliases. */
typedef gcmTileInfo          CellGcmTileInfo;
typedef struct CellGcmZcullInfo {
    uint32_t region;
    uint32_t size;
    uint32_t start;
    uint32_t offset;
    union { uint32_t stat0; uint32_t status0; };
    union { uint32_t stat1; uint32_t status1; };
} CellGcmZcullInfo;

/* One display buffer registered with cellGcmSetDisplayBuffer. */
typedef struct CellGcmDisplayInfo {
	uint32_t offset;
	uint32_t pitch;
	uint32_t width;
	uint32_t height;
} CellGcmDisplayInfo;

#define PS3TC_GCM_JOIN2(a, b) a##b
#define PS3TC_GCM_JOIN(a, b) PS3TC_GCM_JOIN2(a, b)
#ifdef __cplusplus
#if __cplusplus >= 201103L
#define PS3TC_GCM_STATIC_ASSERT(cond, msg) static_assert(cond, msg);
#else
#define PS3TC_GCM_STATIC_ASSERT(cond, msg) \
    typedef char PS3TC_GCM_JOIN(ps3tc_gcm_static_assert_, __LINE__)[(cond) ? 1 : -1];
#endif
#else
#define PS3TC_GCM_STATIC_ASSERT(cond, msg) _Static_assert(cond, msg);
#endif

PS3TC_GCM_STATIC_ASSERT(sizeof(CellGcmTexture) == sizeof(gcmTexture),
                        "CellGcmTexture layout drift")
PS3TC_GCM_STATIC_ASSERT(offsetof(CellGcmTexture, pitch) == offsetof(gcmTexture, pitch),
                        "CellGcmTexture pitch offset drift")
PS3TC_GCM_STATIC_ASSERT(offsetof(CellGcmTexture, offset) == offsetof(gcmTexture, offset),
                        "CellGcmTexture offset drift")
PS3TC_GCM_STATIC_ASSERT(sizeof(CellGcmZcullInfo) == sizeof(gcmZcullInfo),
                        "CellGcmZcullInfo layout drift")
/* The fixed widths hold on the Cell targets with ppu-types.h's mode(SI) PRX
 * pointers.  Host builds keep native pointers: with -DATTRIBUTE_PRXPTR=, or
 * on x86-64, where GCC ignores mode(SI) on a pointer. */
#if defined(PS3TC_PRXPTR_IS_32BIT) && (defined(__powerpc__) || defined(__SPU__))
PS3TC_GCM_STATIC_ASSERT(sizeof(CellGcmOffsetTable) == 8, "CellGcmOffsetTable is two 32-bit pointers")
PS3TC_GCM_STATIC_ASSERT(offsetof(CellGcmOffsetTable, eaAddress) == 4, "CellGcmOffsetTable.eaAddress at 4")
PS3TC_GCM_STATIC_ASSERT(sizeof(((CellGcmOffsetTable *)0)->ioAddress) == 4 && sizeof(((CellGcmOffsetTable *)0)->eaAddress) == 4,
                        "CellGcmOffsetTable members are 32-bit")
#else
PS3TC_GCM_STATIC_ASSERT(offsetof(CellGcmOffsetTable, eaAddress) == sizeof(((CellGcmOffsetTable *)0)->ioAddress),
                        "CellGcmOffsetTable members in order, unpadded")
#endif
PS3TC_GCM_STATIC_ASSERT(sizeof(CellGcmNotifyData) == 16 && offsetof(CellGcmNotifyData, zero) == 8, "CellGcmNotifyData layout")
PS3TC_GCM_STATIC_ASSERT(offsetof(CellGcmZcullInfo, status0) == offsetof(gcmZcullInfo, stat0),
                        "CellGcmZcullInfo status0 offset drift")
PS3TC_GCM_STATIC_ASSERT(offsetof(CellGcmZcullInfo, status1) == offsetof(gcmZcullInfo, stat1),
                        "CellGcmZcullInfo status1 offset drift")

#undef PS3TC_GCM_STATIC_ASSERT
#undef PS3TC_GCM_JOIN
#undef PS3TC_GCM_JOIN2

/* ============================================================
 * Inline helpers (non-emitter).  No FIFO writes; just math.
 * ============================================================ */

/* cellGcmAlign(a, v): round `v` up to the next multiple of `a`.
 * Matches the system libgcm helper in <cell/gcm/gcm_helper.h>. */
static inline uint32_t cellGcmAlign(uint32_t alignment, uint32_t value)
{
    return (alignment == 0) ? value
         : (value == 0)     ? 0
         : ((((value - 1) / alignment) + 1) * alignment);
}

static inline int32_t cellGcmGetFixedSint32(float value)
{
    return (int32_t)rsxGetFixedSint32(value);
}

static inline uint16_t cellGcmGetFixedUint16(float value)
{
    return (uint16_t)rsxGetFixedUint16(value);
}

/* cellGcmGetFloatToHalf(f): f as a half-precision value (1 sign, 5 exponent,
 * 10 mantissa bits) for the RSX.  The mantissa is truncated toward zero; a
 * magnitude below the smallest normal half (2^-14) gives 0x0000 (a zero
 * result is unsigned); a magnitude above 65504 is clamped to +-65504
 * (0x7bff / 0xfbff).  Inf and NaN are not supported. */
static inline uint16_t cellGcmGetFloatToHalf(const float val)
{
    union { float f; uint32_t u; } in;
    in.f = val;
    const uint32_t sign = (in.u >> 16) & 0x8000u;
    const int32_t exponent = (int32_t)((in.u >> 23) & 0xffu) - 127;
    if (exponent < -14)
        return 0;
    if (exponent > 15)
        return (uint16_t)(sign | 0x7bffu);
    return (uint16_t)(sign | ((uint32_t)(exponent + 15) << 10) | ((in.u >> 13) & 0x3ffu));
}

/* cellGcmGetHalfToFloat(h): the half-precision value h (1 sign, 5 exponent,
 * 10 mantissa bits) as a float, exactly.  Inf and NaN are not supported. */
static inline float cellGcmGetHalfToFloat(const uint16_t val)
{
    const uint32_t sign = (uint32_t)(val & 0x8000u) << 16;
    const uint32_t exponent = (val >> 10) & 0x1fu, mantissa = val & 0x3ffu;
    union { float f; uint32_t u; } out;
    if (exponent == 0) {
        out.f = (float)mantissa * (1.0f / 16777216.0f);   /* zero or subnormal: m * 2^-24 */
        out.u |= sign;
    } else {
        out.u = sign | ((exponent + 112u) << 23) | (mantissa << 13);
    }
    return out.f;
}

/* cellGcmSwap16Float32(f): f with the upper and lower 16 bits of its bit
 * pattern exchanged - the order the RSX expects for fragment-program
 * constants written directly into a program. */
static inline float cellGcmSwap16Float32(const float f)
{
    union { float f; uint32_t u; } v;
    v.f = f;
    v.u = (v.u << 16) | (v.u >> 16);
    return v.f;
}

#ifndef __SPU__ /* PPU only: tile/zcull regions, FIFO mode, the current-context global */
/* Tile region + Zcull - forward to PSL1GHT's libgcm_sys wrappers.
 * These configure the GPU's tile-memory compression and depth-cull
 * hints.  Signatures line up 1:1. */
static inline int32_t cellGcmSetTileInfo(uint8_t index, uint8_t location,
                                         uint32_t offset, uint32_t size, uint32_t pitch,
                                         uint8_t comp, uint16_t base, uint8_t bank)
{
    return (int32_t)gcmSetTileInfo(index, location, offset, size, pitch, comp, base, bank);
}

static inline int32_t cellGcmBindTile(uint8_t index)
{
    return (int32_t)gcmBindTile(index);
}

/* Platform ABI exposes the full tile / zcull tables as
 * read-only arrays.  Forwards to the PSL1GHT lower-case wrappers. */
static inline const CellGcmTileInfo *cellGcmGetTileInfo(void)
{
    return (const CellGcmTileInfo *)gcmGetTileInfo();
}

static inline const CellGcmZcullInfo *cellGcmGetZcullInfo(void)
{
    return (const CellGcmZcullInfo *)gcmGetZcullInfo();
}

/* Maximum number of tile / zcull regions the hardware tracks
 * (sample code uses these as the bound on index<->descriptor maps).
 * Platform ABI values; PSL1GHT doesn't name the constants. */
#define CELL_GCM_MAX_TILE_INDEX        15
#define CELL_GCM_MAX_ZCULL_INDEX        7
#define CELL_GCM_ZCULL_RAM_SIZE_MAX     GCM_ZCULL_RAM_SIZE_MAX

/* Tile / zcull region bind release.  Forwards to PSL1GHT's gcmUnbindTile
 * and gcmUnbindZcull. */
static inline int32_t cellGcmUnbindTile(uint8_t index)
{
    return (int32_t)gcmUnbindTile(index);
}

void cellGcmSetInvalidateTile(const uint8_t index);

#if defined(PS3TC_PROF_AUTO) && !defined(PS3TC_PROF_AUTO_NO_ZCULL_HOOK)
/* RSX frame capture (PS3_PROF_RSX_FRAME): the zcull region table, from the owner thread's binds. Unselected, a bind
 * costs one load and a branch. */
extern void *ps3dk_prof__rsxf_active;
void ps3dk_prof__rsxf_zcull_bind(uint32_t bound, uint32_t index, uint32_t offset, uint32_t width, uint32_t height,
                                 uint32_t cull_start, uint32_t z_format, uint32_t aa_format, uint32_t dir,
                                 uint32_t format, uint32_t s_func, uint32_t s_ref, uint32_t s_mask);
#define PS3TC_GCM_ZCULL_HOOK(...) \
    do { if (__atomic_load_n(&ps3dk_prof__rsxf_active, __ATOMIC_RELAXED)) ps3dk_prof__rsxf_zcull_bind(__VA_ARGS__); } \
    while (0)
#else
#define PS3TC_GCM_ZCULL_HOOK(...) ((void)0)
#endif

static inline int32_t cellGcmUnbindZcull(uint8_t index)
{
    int32_t rc = (int32_t)gcmUnbindZcull(index);
    if (rc == 0)
        PS3TC_GCM_ZCULL_HOOK(0u, index, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u);
    return rc;
}

/* FIFO operating-mode setter - must be called before cellGcmInit.
 * `mode` is one of CELL_GCM_DEFAULT_FIFO_MODE_*. */
static inline int32_t cellGcmInitDefaultFifoMode(int32_t mode)
{
    return (int32_t)gcmInitDefaultFifoMode(mode);
}

uint32_t cellGcmGetDefaultCommandWordSize(void);
uint32_t cellGcmGetDefaultSegmentWordSize(void);
int32_t cellGcmSetDefaultCommandBufferAndSegmentWordSize(const uint32_t bufferSize, const uint32_t segmentSize);
int32_t cellGcmSetDefaultFifoSize(const uint32_t bufferSize, const uint32_t segmentSize);

#define CELL_GCM_DEFAULT_FIFO_MODE_TRADITIONAL  GCM_DEFAULT_FIFO_MODE_TRADITIONAL
#define CELL_GCM_DEFAULT_FIFO_MODE_OPTIMIZE     GCM_DEFAULT_FIFO_MODE_OPTIMIZE
#define CELL_GCM_DEFAULT_FIFO_MODE_CONDITIONAL  GCM_DEFAULT_FIFO_MODE_CONDITIONAL

static inline int32_t cellGcmBindZcull(uint8_t index, uint32_t offset,
                                       uint32_t width, uint32_t height,
                                       uint32_t cullStart, uint32_t zFormat,
                                       uint32_t aaFormat, uint32_t zCullDir,
                                       uint32_t zCullFormat, uint32_t sFunc,
                                       uint32_t sRef, uint32_t sMask)
{
    int32_t rc = (int32_t)gcmBindZcull(index, offset, width, height,
                                       cullStart, zFormat, aaFormat,
                                       zCullDir, zCullFormat, sFunc, sRef, sMask);
    if (rc == 0)
        PS3TC_GCM_ZCULL_HOOK(1u, index, offset, width, height, cullStart, zFormat, aaFormat, zCullDir, zCullFormat,
                             sFunc, sRef, sMask);
    return rc;
}

/* Cell OS names - same call shape as our SetTileInfo / BindZcull. */
static inline int32_t cellGcmSetTile(uint8_t index, uint8_t location,
                                     uint32_t offset, uint32_t size, uint32_t pitch,
                                     uint8_t comp, uint16_t base, uint8_t bank)
{
    return cellGcmSetTileInfo(index, location, offset, size, pitch, comp, base, bank);
}

static inline int32_t cellGcmSetZcull(uint8_t index, uint32_t offset,
                                      uint32_t width, uint32_t height,
                                      uint32_t cullStart, uint32_t zFormat,
                                      uint32_t aaFormat, uint32_t zCullDir,
                                      uint32_t zCullFormat, uint32_t sFunc,
                                      uint32_t sRef, uint32_t sMask)
{
    return cellGcmBindZcull(index, offset, width, height,
                            cullStart, zFormat, aaFormat,
                            zCullDir, zCullFormat, sFunc, sRef, sMask);
}

/* The platform ABI "current context" global.  PSL1GHT exposes gGcmContext
 * under the same semantics; we re-bind via #define so user-side
 * l-value uses (gCellGcmCurrentContext->current = ..., etc.) and
 * rvalue reads both resolve to PSL1GHT's actual storage.  No
 * symbol-aliasing tricks at link time - just identifier substitution
 * at compile. */
#ifdef __cplusplus
#define gCellGcmCurrentContext  ((CellGcmContextData *)gGcmContext)
#else
#define gCellGcmCurrentContext  gGcmContext
#endif

/* CELL_GCM_CURRENT macro the platform ABI source uses to fetch the current
 * context for inline command emitters. */
#define CELL_GCM_CURRENT        gCellGcmCurrentContext

#endif /* !__SPU__ */

#ifndef __SPU__ /* PPU only: init, IO mapping, flip, handlers, cursor, label/report addresses */
/* ============================================================
 * System functions
 * ============================================================ */

/* PSL1GHT declares gGcmContext as a 32-bit PRX pointer
 * (`gcmContextData * ATTRIBUTE_PRXPTR` == `mode(SI)`).  Taking its
 * address yields a `u32 *`, not a true `gcmContextData **`, so we
 * can't hand it to gcmInitBody directly without GCC warning.  Init
 * via a full-width local then mirror-assign with a cast so the platform ABI
 * source that subsequently reads `gCellGcmCurrentContext` (== gGcmContext)
 * finds the same pointer PSL1GHT stored. */
/* Forward declaration: the native FIFO-wrap callback installer lives
 * in libgcm_cmd.  We override the firmware default installed by
 * rsxInit / gcmInitBodyEx because it doesn't advance PUT in the
 * wrap sequence (see <cell/gcm/ps3tc_fifo_wrap.h> for the bug
 * details). */
#include <cell/gcm/ps3tc_fifo_wrap.h>

#ifdef PS3TC_PROF_AUTO
/* Selected together with the observed GCM/runtime providers. A strong symbol
 * makes a missing provider a link failure, rather than silent non-observation.
 * The notification cannot replace the application's initialization result. */
void ps3dk_prof__auto_gcm_init_result(gcmContextData *, uint32_t, uint32_t, const void *, int32_t);
#endif

static inline int32_t cellGcmInit(uint32_t cmdSize, uint32_t ioSize, void *ioAddress)
{
	gcmContextData *tmp = NULL;
	s32 rc = rsxInit(&tmp, cmdSize, ioSize, ioAddress);
	if (rc == 0) {
		rc = ps3tc_fifo_init_extent(tmp, cmdSize, ioSize, ioAddress);
		if (rc != 0) {
#ifdef PS3TC_PROF_AUTO
			ps3dk_prof__auto_gcm_init_result(tmp, cmdSize, ioSize, ioAddress, (int32_t)rc);
#endif
			return (int32_t)rc;
		}
		gGcmContext = (gcmContextData *)(uintptr_t)tmp;
		ps3tc_fifo_wrap_install(tmp);
	}
#ifdef PS3TC_PROF_AUTO
	ps3dk_prof__auto_gcm_init_result(tmp, cmdSize, ioSize, ioAddress, (int32_t)rc);
#endif
	return (int32_t)rc;
}

static inline int32_t cellGcmInitSystemMode(uint64_t mode)
{
	return (int32_t)gcmInitSystemMode(mode);
}

static inline int32_t cellGcmAddressToOffset(const void *address, uint32_t *offset)
{
	return (int32_t)gcmAddressToOffset(address, offset);
}

static inline int32_t cellGcmIoOffsetToAddress(uint32_t offset, void **address)
{
	return (int32_t)gcmIoOffsetToAddress(offset, address);
}

static inline int32_t cellGcmMapMainMemory(const void *address, uint32_t size, uint32_t *offset)
{
	return (int32_t)gcmMapMainMemory(address, size, offset);
}

static inline void cellGcmGetConfiguration(CellGcmConfig *config)
{
	if (!config) return;
	CellGcmConfigRaw raw;
	_cellGcmGetConfigurationRaw(&raw);
	/* Zero-extend the 32-bit EA fields into full 64-bit native
	 * pointers via lv2_ea32_expand - no implicit casts, no
	 * sign-extension risk.  The trailing scalar fields are
	 * straight copies. */
	config->localAddress    = lv2_ea32_expand(raw.localAddress_ea);
	config->ioAddress       = lv2_ea32_expand(raw.ioAddress_ea);
	config->localSize       = raw.localSize;
	config->ioSize          = raw.ioSize;
	config->memoryFrequency = raw.memoryFrequency;
	config->coreFrequency   = raw.coreFrequency;
}

static inline uint32_t cellGcmGetTiledPitchSize(uint32_t size)
{
	return (uint32_t)gcmGetTiledPitchSize(size);
}

static inline int32_t cellGcmMapEaIoAddress(const void *ea, uint32_t io, uint32_t size)
{
	return (int32_t)gcmMapEaIoAddress(ea, io, size);
}

static inline int32_t cellGcmMapEaIoAddressWithFlags(const void *ea, uint32_t io, uint32_t size, uint32_t flags)
{
	return (int32_t)gcmMapEaIoAddressWithFlags(ea, io, size, flags);
}

static inline int32_t cellGcmUnmapIoAddress(uint32_t io)
{
	return (int32_t)gcmUnmapIoAddress(io);
}

static inline int32_t cellGcmUnmapEaIoAddress(const void *ea)
{
	return (int32_t)gcmUnmapEaIoAddress(ea);
}

static inline int32_t cellGcmMapLocalMemory(void **address, uint32_t *size)
{
	return (int32_t)gcmMapLocalMemory(address, size);
}

static inline uint32_t cellGcmGetMaxIoMapSize(void)
{
	return (uint32_t)gcmGetMaxIoMapSize();
}

int32_t cellGcmReserveIoMapSize(const uint32_t size);
int32_t cellGcmUnreserveIoMapSize(const uint32_t size);
int32_t cellGcmSortRemapEaIoAddress(void);

/* ============================================================
 * Display / flip
 * ============================================================ */

static inline int32_t cellGcmSetDisplayBuffer(uint8_t id, uint32_t offset, uint32_t pitch, uint32_t width, uint32_t height)
{
	return (int32_t)gcmSetDisplayBuffer(id, offset, pitch, width, height);
}

static inline const CellGcmDisplayInfo *cellGcmGetDisplayInfo(void)
{
	return (const CellGcmDisplayInfo *)gcmGetDisplayInfo();
}
int32_t cellGcmGetCurrentDisplayBufferId(uint8_t *id);
int32_t cellGcmGetDisplayBufferByFlipIndex(const uint32_t qid);
uint32_t cellGcmGetCurrentField(void);
uint64_t cellGcmGetVBlankCount(void);
void cellGcmSetVBlankFrequency(const uint32_t freq);
void cellGcmSetSecondVFrequency(const uint32_t freq);

static inline void cellGcmSetFlipStatus(void)
{
	gcmSetFlipStatus();
}

/* Time of the last vertical sync counted in the current second (system
 * library, imported through libgcm_sys_stub). */
system_time_t cellGcmGetLastSecondVTime(void);

static inline int64_t cellGcmGetLastFlipTime(void)
{
	return (int64_t)gcmGetLastFlipTime();
}

static inline void cellGcmSetCurrentBuffer(const uint32_t *addr, uint32_t size)
{
	rsxSetCurrentBuffer(NULL, addr, size);
}

static inline void cellGcmSetDefaultCommandBuffer(void)
{
	rsxSetDefaultCommandBuffer(NULL);
}

/* ----------------------------------------------------------------
 * Flip APIs - three flavours.  Pick PrepareFlip + handlers; the
 * other two are advanced/dangerous.  Read this whole block before
 * using any of them.
 *
 * (1) cellGcmSetFlip(ctx, id)  - synchronous, in-stream flip.
 *     Embeds a FLIP_COMMAND directly into the GPU command buffer.
 *     The RSX swaps the displayed buffer when it processes the
 *     command.  No queue, no PPU/GPU handshake.  The platform ABI
 *     documents the API but **does not use it in any sample**, and
 *     PSL1GHT samples don't either.
 *
 *     Observed failure mode (RPCS3, 2026-04-17): using SetFlip
 *     without supporting handlers + buffer-status labels desyncs the
 *     FIFO after the first frame.  Symptoms: GPU reads a 1.0f
 *     vertex/matrix arg as a JUMP command (because 0x3f800000 has
 *     bit-29 set), GET wanders to 0x1f800000 (unmapped), RPCS3 fires
 *     "Dead FIFO commands queue state has been detected" and the
 *     emulator hangs.  RPCS3 may suggest "Driver Wake-Up Delay" /
 *     "RSX FIFO Accuracy = Ordered & Atomic" - that papers over the
 *     symptom, not the protocol problem.  Don't ship code that
 *     relies on those settings.
 *
 *     Use SetFlip only if you (a) understand the underlying RSX
 *     PUT/GET handshake and (b) have a reason the standard
 *     PrepareFlip + handler flow won't fit.
 *
 * (2) cellGcmSetPrepareFlip(ctx, id)  - recommended.  Inserts a
 *     PREPARE_FLIP command; does NOT actually flip.  Returns a
 *     queue id 0..7, or negative when the 8-deep flip queue is
 *     full (use this as PPU back-pressure: while qid<0 sleep+retry).
 *     Pair it with:
 *       - cellGcmSetWriteBackEndLabel writing (bufferIdx<<8)|qid
 *         into a label so the VBlank handler knows which buffer to
 *         flip;
 *       - cellGcmSetVBlankHandler that reads the label and calls
 *         cellGcmSetFlipImmediate;
 *       - cellGcmSetFlipHandler that resets buffer-status labels to
 *         IDLE after the flip completes;
 *       - cellGcmSetWaitLabel + cellGcmSetWriteCommandLabel around
 *         render-target switches so the GPU itself stalls before
 *         reusing a buffer that's still being scanned out.
 *     This is the protocol the system flip_immediate sample uses
 *     end to end, and what samples/hello-ppu-cellgcm-triangle
 *     implements.
 *
 * (3) cellGcmSetFlipImmediate(id)  - CPU-side immediate flip, no
 *     FIFO command.  Only meant to be called from a VBlank handler
 *     after PrepareFlip has signalled a buffer is ready.  Calling
 *     it from anywhere else races against in-flight GPU work and
 *     will glitch the display.
 * ---------------------------------------------------------------- */
/* cellGcmSetFlip, cellGcmSetPrepareFlip and cellGcmSetWaitFlip (with
 * cellGcmGetFlipStatus, cellGcmResetFlipStatus and cellGcmSetFlipMode) are
 * defined over the firmware calls in <cell/gcm/ps3tc_gcm_flip.h>, included
 * through <rsx/gcm_sys.h>; the gcm* spellings are aliases onto them. */

static inline int32_t cellGcmSetFlipImmediate(uint8_t id)
{
	return (int32_t)gcmSetFlipImmediate(id);
}

/* ============================================================
 * Handlers
 * ============================================================ */

static inline void cellGcmSetVBlankHandler(void (*handler)(uint32_t head))
{
	gcmSetVBlankHandler(handler);
}

static inline void cellGcmSetSecondVHandler(void (*handler)(uint32_t head))
{
	gcmSetSecondVHandler(handler);
}

static inline void cellGcmSetFlipHandler(void (*handler)(uint32_t head))
{
	gcmSetFlipHandler(handler);
}

static inline void cellGcmSetGraphicsHandler(void (*handler)(uint32_t val))
{
	gcmSetGraphicsHandler(handler);
}

static inline void cellGcmSetQueueHandler(void (*handler)(uint32_t head))
{
	gcmSetQueueHandler(handler);
}

static inline void cellGcmSetUserHandler(void (*handler)(uint32_t cause))
{
	gcmSetUserHandler(handler);
}

static inline void cellGcmSetDebugOutputLevel(int32_t level)
{
	gcmSetDebugOutputLevel((s32)level);
}

int32_t cellGcmDumpGraphicsError(void);

/* ============================================================
 * Hardware cursor (RSX overlay, no RSX commands needed)
 * ============================================================ */

/* Cursor texture must be 2048-byte aligned in RSX local memory.
 * Texture format is 32x32 BGRA8 = 4096 bytes per image. */
#define CELL_GCM_CURSOR_ALIGN_OFFSET   2048

static inline int32_t cellGcmInitCursor(void)
{
	return (int32_t)gcmInitCursor();
}

static inline int32_t cellGcmSetCursorEnable(void)
{
	return (int32_t)gcmSetCursorEnable();
}

static inline int32_t cellGcmSetCursorDisable(void)
{
	return (int32_t)gcmSetCursorDisable();
}

static inline int32_t cellGcmSetCursorImageOffset(uint32_t offset)
{
	return (int32_t)gcmSetCursorImageOffset(offset);
}

static inline int32_t cellGcmSetCursorPosition(int32_t x, int32_t y)
{
	return (int32_t)gcmSetCursorPosition(x, y);
}

static inline int32_t cellGcmUpdateCursor(void)
{
	return (int32_t)gcmUpdateCursor();
}

/* ============================================================
 * Reports / labels (used by samples for fence-style sync)
 * ============================================================ */

static inline uint32_t *cellGcmGetLabelAddress(uint8_t index)
{
	return gcmGetLabelAddress(index);
}

static inline CellGcmNotifyData *cellGcmGetNotifyDataAddress(uint32_t index)
{
	return (CellGcmNotifyData *)gcmGetNotifyDataAddress(index);
}

static inline void cellGcmGetOffsetTable(CellGcmOffsetTable *table)
{
	if (!table) return;
	gcmOffsetTable t;           /* native pointers: the legacy wrapper widens the kernel pair */
	gcmGetOffsetTable(&t);
	table->ioAddress = t.io;    /* 32-bit effective addresses: no bits lost */
	table->eaAddress = t.ea;
}

static inline CellGcmReportData *cellGcmGetReportDataAddress(uint32_t index)
{
	return (CellGcmReportData *)gcmGetReportDataAddress(index);
}

static inline CellGcmReportData *cellGcmGetReportDataAddressLocation(uint32_t index, uint32_t location)
{
	return (CellGcmReportData *)gcmGetReportDataAddressLocation(index, location);
}

static inline uint32_t cellGcmGetReportDataLocation(uint32_t index, uint32_t location)
{
	return (uint32_t)gcmGetReportDataLocation(index, location);
}

uint32_t cellGcmGetReport(const uint32_t type, const uint32_t index);
uint64_t cellGcmGetTimeStampLocation(const uint32_t index, const uint32_t location);

#endif /* !__SPU__ */

#ifdef __cplusplus
}
#endif

/* Cell OS-style constant spellings (CELL_GCM_*).  Header-only; lives
 * next to the GCM_* originals our runtime layer exposes. */
#include <cell/gcm/gcm_enum.h>

#ifndef __SPU__ /* PPU only: flip wait */
/* Wait for the flip queued last to complete: poll cellGcmGetFlipStatus and
 * sleep between polls (sys_timer_usleep, at most
 * PS3TC_GCM_WAIT_FLIP_POLL_US each) until the status reads done.  max_us
 * bounds the total requested sleep.  CELL_OK when the flip completed,
 * CELL_GCM_ERROR_FAILURE when max_us of sleep passed first (the flip is still
 * pending; nothing is cancelled).  Reset the status with
 * cellGcmResetFlipStatus before queueing the flip, as for a hand-written
 * poll loop.
 *
 * In a PS3_PROF_AUTO build the call is a flip-wait scope: the profiler
 * records its outer elapsed time, including scheduling and polling, as the
 * frame's presentation wait.  That is the evidence a frame needs to read as
 * presentation pacing; a hand-written loop around cellGcmGetFlipStatus is
 * recorded only as polling cadence. */
#ifndef PS3TC_GCM_WAIT_FLIP_POLL_US
#define PS3TC_GCM_WAIT_FLIP_POLL_US 100u
#endif
static inline int32_t cellGcmWaitFlipComplete(uint32_t max_us)
{
	uint32_t slept = 0;
	int32_t rc = 0;
#if defined(PS3TC_PROF_AUTO) && !defined(PS3TC_PROF_AUTO_NO_FLIP_HOOK)
	uint64_t scope = ps3dk_prof__auto_flip_wait_begin();
#endif
	while (cellGcmGetFlipStatus() != 0) {
		uint32_t step = max_us - slept < PS3TC_GCM_WAIT_FLIP_POLL_US ? max_us - slept : PS3TC_GCM_WAIT_FLIP_POLL_US;
		if (slept >= max_us) {
			rc = (int32_t)CELL_GCM_ERROR_FAILURE;
			break;
		}
		sys_timer_usleep(step);
		slept += step;
	}
#if defined(PS3TC_PROF_AUTO) && !defined(PS3TC_PROF_AUTO_NO_FLIP_HOOK)
	ps3dk_prof__auto_flip_wait_end(scope, rc);
#endif
	return rc;
}
#endif /* !__SPU__ */

/* cellGcmCg* struct-walker API (libgcm_cmd.a in the installed SDK).  Cell OS
 * samples include <cell/gcm.h> and call cellGcmCgInitProgram /
 * cellGcmCgGetUCode / cellGcmCgGetNamedParameter / etc. without a
 * separate include, so we pull gcm_cg_func.h in transitively. */
#include <cell/gcm/gcm_cg_func.h>

/* Cg -> rsx* runtime bridge.  Translates the platform ABI CGprogram /
 * CGparameter handles to PSL1GHT's rsx{Vertex,Fragment}Program-typed
 * commands so cellGcmSetVertexProgram / cellGcmSetFragmentProgram /
 * cellGcmSetVertexProgramParameter resolve against the same runtime
 * PSL1GHT's rsx_program layer already provides. */
#include <cell/gcm/gcm_cg_bridge.h>

/* CPU-side texture swizzle converter (libgcm_cmd.a).  Declared here,
 * not in cell/texture.h: cellGcmConvertSwizzleFormat is the canonical
 * CPU entry point for the linear -> Morton-swizzled copy. */
#include <cell/gcm/gcm_swizzle_func.h>

/* Command-emitter forwarders.  Cell OS source includes the
 * command-emitter family transitively through <cell/gcm.h>; we
 * preserve that. */
#include <cell/gcm/gcm_command_c.h>
#include <cell/gcm/gcm_command_link.h>

#ifndef __SPU__ /* PPU only: flip commands over the firmware */
/* cellGcmSetFlipUnsafe, cellGcmSetFlipWithWaitLabel (+ Unsafe, Measure,
 * MeasureSize) and cellGcmSetWaitFlipUnsafe.  Not in the platform
 * documentation; behaviour measured.  The flip command words come from the
 * libgcm_sys exports _cellGcmSetFlipCommand and
 * _cellGcmSetFlipCommandWithWaitLabel, which write them at ctx->current.
 *
 * - An id above 7 returns CELL_GCM_ERROR_FAILURE and writes nothing.
 * - The checked WithWaitLabel form needs room for 23 words: without it the
 *   context callback is asked for 23, and a failing callback (or one that
 *   still leaves too little room) returns CELL_GCM_ERROR_FAILURE.  The
 *   Unsafe forms do not check.
 * - The WithWaitLabel forms make the RSX wait until label labelIndex holds
 *   labelValue before the flip.
 * - cellGcmSetWaitFlipUnsafe is cellGcmSetWaitLabelUnsafe(ctx, 1, 0). */
void ps3tc_gcm_sys__SetFlipCommand(struct _gcmCtxData *context, uint8_t id) __asm__("_cellGcmSetFlipCommand");
void ps3tc_gcm_sys__SetFlipCommandWithWaitLabel(struct _gcmCtxData *context, uint8_t id, uint8_t labelIndex,
                                                uint32_t labelValue) __asm__("_cellGcmSetFlipCommandWithWaitLabel");

static inline int32_t cellGcmSetFlipUnsafe(CellGcmContextData *thisContext, uint8_t id)
{
	if (id > 7) return (int32_t)CELL_GCM_ERROR_FAILURE;
	ps3tc_gcm_sys__SetFlipCommand((struct _gcmCtxData *)thisContext, id);
#ifdef PS3TC_GCM_FLIP_OBSERVED
	ps3dk_prof__auto_flip((struct _gcmCtxData *)thisContext, 1);
#endif
	return 0;
}

static inline int32_t cellGcmSetFlipWithWaitLabelUnsafe(CellGcmContextData *thisContext, uint8_t id,
                                                        uint8_t labelIndex, uint32_t labelValue)
{
	if (id > 7) return (int32_t)CELL_GCM_ERROR_FAILURE;
	ps3tc_gcm_sys__SetFlipCommandWithWaitLabel((struct _gcmCtxData *)thisContext, id, labelIndex, labelValue);
#ifdef PS3TC_GCM_FLIP_OBSERVED
	ps3dk_prof__auto_flip((struct _gcmCtxData *)thisContext, 1);
#endif
	return 0;
}

static inline int32_t cellGcmSetFlipWithWaitLabel(CellGcmContextData *thisContext, uint8_t id,
                                                  uint8_t labelIndex, uint32_t labelValue)
{
	if (id > 7) return (int32_t)CELL_GCM_ERROR_FAILURE;
	/* Room is compared as remaining words; current + 23 is never formed. */
	if (thisContext->current > thisContext->end || thisContext->end - thisContext->current < 23) {
		if (!thisContext->callback || ps3tc_gcm_invoke_callback(thisContext, 23) != 0
		    || thisContext->current > thisContext->end || thisContext->end - thisContext->current < 23)
			return (int32_t)CELL_GCM_ERROR_FAILURE;
	}
	return cellGcmSetFlipWithWaitLabelUnsafe(thisContext, id, labelIndex, labelValue);
}

static inline void cellGcmSetFlipWithWaitLabelMeasure(CellGcmContextData *thisContext, uint8_t id,
                                                      uint8_t labelIndex, uint32_t labelValue)
{
	(void)id; (void)labelIndex; (void)labelValue;
	thisContext->current += 23;
}

static inline uint32_t cellGcmSetFlipWithWaitLabelMeasureSize(uint32_t size, uint8_t id,
                                                              uint8_t labelIndex, uint32_t labelValue)
{
	(void)id; (void)labelIndex; (void)labelValue;
	return size + 23u;
}

static inline void cellGcmSetWaitFlipUnsafe(CellGcmContextData *thisContext)
{
	cellGcmSetWaitLabelUnsafe(thisContext, 1, 0);
}
#endif /* !__SPU__ */

/* The platform ABI wraps the public libgcm API in the cell::Gcm C++
 * namespace; our C-side surface already lives at global scope, so an
 * empty namespace is enough to let `using namespace cell::Gcm;`
 * compile without affecting name lookup.
 *
 * Some SDK samples additionally use cell::Gcm::Inline (the system
 * SDK nests Inline helpers there).  We provide a similarly empty
 * Inline sub-namespace so `using namespace cell::Gcm::Inline;` also
 * compiles without errors. */
#ifdef __cplusplus
namespace cell { namespace Gcm {
    namespace Inline {}
} }
#endif

/* Cell OS-convention no-context command-emitter overloads (C++ only).
 *
 * Cell OS style inline emitters read the current context from the
 * global gCellGcmCurrentContext rather than taking an explicit first
 * arg.  We ship the explicit-ctx variants via gcm_command_c.h; the
 * overloads in gcm_cmd_overloads.h let the same function names compile
 * when called the platform ABI-style - they forward to the ctx variants,
 * pulling the current context from the global.
 *
 * C mode cannot overload by arity, so these stay C++-only.  C callers
 * continue to use the explicit-ctx forms.
 */
#ifndef __SPU__ /* PPU only: current-context overloads */
#include <cell/gcm/gcm_cmd_overloads.h>

/* SetFlip / SetPrepareFlip are declared in this file (not gcm_command_c.h);
 * hand-roll their no-context overloads to match. */
#ifdef __cplusplus
static inline int32_t cellGcmSetFlip(uint8_t id)
{ return cellGcmSetFlip(gCellGcmCurrentContext, id); }

static inline uint32_t cellGcmSetPrepareFlip(uint8_t id)
{ return cellGcmSetPrepareFlip(gCellGcmCurrentContext, id); }

static inline void cellGcmSetWaitFlip(void)
{ cellGcmSetWaitFlip(gCellGcmCurrentContext); }

static inline int32_t cellGcmSetFlipWithWaitLabel(uint8_t id, uint8_t labelIndex, uint32_t labelValue)
{ return cellGcmSetFlipWithWaitLabel(gCellGcmCurrentContext, id, labelIndex, labelValue); }
#endif
#endif /* !__SPU__ */

/* The platform ABI declares the gcm functions inside namespace cell::Gcm
 * as well, and samples call them qualified (cell::Gcm::cellGcmSetFlip,
 * cell::Gcm::cellGcmSetVertexProgram ...).  A using-declaration brings in
 * the overloads visible at its point, so this block stays after every
 * declaration and overload above (with and without the context argument). */
#ifdef __cplusplus
namespace cell { namespace Gcm {
    using ::cellGcmAlign;
    using ::cellGcmCgUploadInternalConsts;
    using ::cellGcmGetFixedSint32;
    using ::cellGcmGetFixedUint16;
    using ::cellGcmSetAlphaFunc;
    using ::cellGcmSetAlphaTestEnable;
    using ::cellGcmSetAnisoSpread;
    using ::cellGcmSetAntiAliasingControl;
    using ::cellGcmSetBackPolygonMode;
    using ::cellGcmSetBackStencilFunc;
    using ::cellGcmSetBackStencilMask;
    using ::cellGcmSetBackStencilOp;
    using ::cellGcmSetBlendColor;
    using ::cellGcmSetBlendEnable;
    using ::cellGcmSetBlendEquation;
    using ::cellGcmSetBlendFunc;
    using ::cellGcmSetCallCommand;
    using ::cellGcmSetClearColor;
    using ::cellGcmSetClearDepthStencil;
    using ::cellGcmSetClearReport;
    using ::cellGcmSetClearSurface;
    using ::cellGcmSetClearZcullSurface;
    using ::cellGcmSetClipMinMax;
    using ::cellGcmSetColorMask;
    using ::cellGcmSetColorMaskMrt;
    using ::cellGcmSetCullFace;
    using ::cellGcmSetCullFaceEnable;
    using ::cellGcmSetDepthBounds;
    using ::cellGcmSetDepthBoundsTestEnable;
    using ::cellGcmSetDepthFunc;
    using ::cellGcmSetDepthMask;
    using ::cellGcmSetDepthTestEnable;
    using ::cellGcmSetDitherEnable;
    using ::cellGcmSetDrawArrays;
    using ::cellGcmSetDrawBegin;
    using ::cellGcmSetDrawEnd;
    using ::cellGcmSetDrawIndexArray;
    using ::cellGcmSetFogMode;
    using ::cellGcmSetFogParams;
    using ::cellGcmSetFragmentProgram;
    using ::cellGcmSetFragmentProgramGammaEnable;
    using ::cellGcmSetFragmentProgramParameter;
    using ::cellGcmSetFrequencyDividerOperation;
    using ::cellGcmSetFrontFace;
    using ::cellGcmSetFrontPolygonMode;
    using ::cellGcmSetInvalidateTextureCache;
    using ::cellGcmSetInvalidateVertexCache;
    using ::cellGcmSetInvalidateZcull;
    using ::cellGcmSetJumpCommand;
    using ::cellGcmSetLineStippleEnable;
    using ::cellGcmSetLineStipplePattern;
    using ::cellGcmSetLineWidth;
    using ::cellGcmSetLogicOp;
    using ::cellGcmSetLogicOpEnable;
    using ::cellGcmSetNopCommand;
    using ::cellGcmSetNotify;
    using ::cellGcmSetNotifyIndex;
    using ::cellGcmSetPolySmoothEnable;
    using ::cellGcmSetLineSmoothEnable;
    using ::cellGcmReserveMethodSize;
    using ::cellGcmSetTextureAddressAnisoBias;
    using ::cellGcmSetTextureAddressAnisoBiasRemap;
    using ::cellGcmSetTextureBorder;
    using ::cellGcmSetTextureControlAlphaKill;
    using ::cellGcmSetTextureFilterSigned;
    using ::cellGcmSetTextureOptimization;
    using ::cellGcmSetTextureRemap;
    using ::cellGcmSetVertexTexture;
    using ::cellGcmSetDrawInlineArray;
    using ::cellGcmSetDrawInlineIndexArray32;
    using ::cellGcmSetDrawInlineIndexArray16;
    using ::cellGcmSetDrawInlineArrayPointer;
    using ::cellGcmSetDrawInlineIndexArray32Pointer;
    using ::cellGcmSetDrawInlineIndexArray16Pointer;
    using ::cellGcmSetDrawInlineArrayAlignedPointer;
    using ::cellGcmSetDrawInlineIndexArray32AlignedPointer;
    using ::cellGcmSetDrawInlineIndexArray16AlignedPointer;
    using ::cellGcmSetPolygonOffset;
    using ::cellGcmSetPolygonOffsetFillEnable;
    using ::cellGcmSetReferenceCommand;
    using ::cellGcmSetRenderEnable;
    using ::cellGcmSetReport;
    using ::cellGcmSetReportLocation;
    using ::cellGcmSetTransferReportData;
    using ::cellGcmSetPerfMonTrigger;
    using ::cellGcmSetPerfMonMarker;
    using ::cellGcmSetPerfMonPushMarker;
    using ::cellGcmSetPerfMonPopMarker;
    using ::cellGcmSetReturnCommand;
    using ::cellGcmSetScissor;
    using ::cellGcmSetScullControl;
    using ::cellGcmSetShadeMode;
    using ::cellGcmSetShadeModel;
    using ::cellGcmSetStencilFunc;
    using ::cellGcmSetStencilMask;
    using ::cellGcmSetStencilOp;
    using ::cellGcmSetStencilTestEnable;
    using ::cellGcmSetSurface;
    using ::cellGcmSetSurfaceWindow;
    using ::cellGcmSetTexture;
    using ::cellGcmSetTextureAddress;
    using ::cellGcmSetTextureBorderColor;
    using ::cellGcmSetTextureControl;
    using ::cellGcmSetTextureFilter;
    using ::cellGcmSetTimeStamp;
    using ::cellGcmSetTransferData;
    using ::cellGcmSetTransferDataFormat;
    using ::cellGcmSetTransferDataMode;
    using ::cellGcmSetTransferDataOffset;
    using ::cellGcmSetTransferImage;
    using ::cellGcmSetTransferScaleMode;
    using ::cellGcmSetTransferScaleSurface;
    using ::cellGcmSetTransferScaleSwizzle;
    using ::cellGcmSetTwoSidedStencilTestEnable;
    using ::cellGcmSetUpdateFragmentProgramParameter;
    using ::cellGcmSetUserClipPlaneControl;
    using ::cellGcmSetVertexAttribInputMask;
    using ::cellGcmSetVertexAttribOutputMask;
    using ::cellGcmSetVertexData4f;
    using ::cellGcmSetVertexDataArray;
    using ::cellGcmSetVertexProgram;
    using ::cellGcmSetVertexProgramConstants;
    using ::cellGcmSetVertexProgramParameter;
    using ::cellGcmSetVertexProgramParameterBlock;
    using ::cellGcmSetVertexTextureAddress;
    using ::cellGcmSetVertexTextureBorderColor;
    using ::cellGcmSetVertexTextureControl;
    using ::cellGcmSetVertexTextureFilter;
    using ::cellGcmSetViewport;
    using ::cellGcmSetWaitLabel;
    using ::cellGcmSetWriteBackEndLabel;
    using ::cellGcmSetWriteCommandLabel;
    using ::cellGcmSetWriteTextureLabel;
    using ::cellGcmSetZMinMaxControl;
    using ::cellGcmSetZcullControl;
    using ::cellGcmSetZcullEnable;
    using ::cellGcmSetZcullLimit;
    using ::cellGcmSetZcullStatsEnable;
    using ::cellGcmSetZpassPixelCountEnable;
#ifndef __SPU__ /* PPU only: names declared only on the PPU */
    using ::cellGcmFinish;
    using ::cellGcmFinishUnsafe;
    using ::cellGcmFlush;
    using ::cellGcmFlushUnsafe;
    using ::cellGcmGetControlRegister;
    using ::cellGcmGetFlipStatus;
    using ::cellGcmGetTimeStamp;
    using ::cellGcmResetFlipStatus;
    using ::cellGcmSetFlip;
    using ::cellGcmSetFlipMode;
    using ::cellGcmSetPrepareFlip;
    using ::cellGcmSetWaitFlip;
    using ::cellGcmSetWaitFlipUnsafe;
    using ::cellGcmSetFlipUnsafe;
    using ::cellGcmSetFlipWithWaitLabel;
    using ::cellGcmSetFlipWithWaitLabelUnsafe;
    using ::cellGcmSetFlipWithWaitLabelMeasure;
    using ::cellGcmSetFlipWithWaitLabelMeasureSize;
    using ::cellGcmSetFragmentProgramLoad;
    using ::cellGcmSetFragmentProgramLoadLocation;
    using ::cellGcmSetVertexProgramLoad;
    using ::cellGcmSetVertexProgramLoadSlot;
    using ::cellGcmAddressToOffset;
    using ::cellGcmBindTile;
    using ::cellGcmBindZcull;
    using ::cellGcmDumpGraphicsError;
    using ::cellGcmGetConfiguration;
    using ::cellGcmGetCurrentDisplayBufferId;
    using ::cellGcmGetCurrentField;
    using ::cellGcmGetDefaultCommandWordSize;
    using ::cellGcmGetDefaultSegmentWordSize;
    using ::cellGcmGetDisplayBufferByFlipIndex;
    using ::cellGcmGetDisplayInfo;
    using ::cellGcmGetLabelAddress;
    using ::cellGcmGetLastFlipTime;
    using ::cellGcmGetLastSecondVTime;
    using ::cellGcmGetMaxIoMapSize;
    using ::cellGcmGetReport;
    using ::cellGcmGetReportDataAddress;
    using ::cellGcmGetReportDataAddressLocation;
    using ::cellGcmGetNotifyDataAddress;
    using ::cellGcmGetOffsetTable;
    using ::cellGcmGetReportDataLocation;
    using ::cellGcmGetTileInfo;
    using ::cellGcmGetTiledPitchSize;
    using ::cellGcmGetTimeStampLocation;
    using ::cellGcmGetVBlankCount;
    using ::cellGcmGetZcullInfo;
    using ::cellGcmInit;
    using ::cellGcmInitCursor;
    using ::cellGcmInitDefaultFifoMode;
    using ::cellGcmInitSystemMode;
    using ::cellGcmIoOffsetToAddress;
    using ::cellGcmMapEaIoAddress;
    using ::cellGcmMapEaIoAddressWithFlags;
    using ::cellGcmMapLocalMemory;
    using ::cellGcmMapMainMemory;
    using ::cellGcmReserveIoMapSize;
    using ::cellGcmSetCurrentBuffer;
    using ::cellGcmSetCursorDisable;
    using ::cellGcmSetCursorEnable;
    using ::cellGcmSetCursorImageOffset;
    using ::cellGcmSetCursorPosition;
    using ::cellGcmSetDebugOutputLevel;
    using ::cellGcmSetDefaultCommandBuffer;
    using ::cellGcmSetDefaultCommandBufferAndSegmentWordSize;
    using ::cellGcmSetDefaultFifoSize;
    using ::cellGcmSetDisplayBuffer;
    using ::cellGcmSetFlipHandler;
    using ::cellGcmSetFlipImmediate;
    using ::cellGcmSetFlipStatus;
    using ::cellGcmSetGraphicsHandler;
    using ::cellGcmSetInvalidateTile;
    using ::cellGcmSetQueueHandler;
    using ::cellGcmSetSecondVFrequency;
    using ::cellGcmSetSecondVHandler;
    using ::cellGcmSetTile;
    using ::cellGcmSetTileInfo;
    using ::cellGcmSetUserHandler;
    using ::cellGcmSetVBlankFrequency;
    using ::cellGcmSetVBlankHandler;
    using ::cellGcmSetZcull;
    using ::cellGcmSortRemapEaIoAddress;
    using ::cellGcmUnbindTile;
    using ::cellGcmUnbindZcull;
    using ::cellGcmUnmapEaIoAddress;
    using ::cellGcmUnmapIoAddress;
    using ::cellGcmUnreserveIoMapSize;
    using ::cellGcmUpdateCursor;
#endif /* !__SPU__ */
} }
#endif

/* cell::Gcm::CellGcmContext: the C++ command context (generated). */
#include <cell/gcm/gcm_command_cpp_explicit.h>

/* The Inline / UnsafeInline spellings: cellGcm<X>Inline, cellGcm<X>UnsafeInline,
 * cell::Gcm::Inline and cell::Gcm::UnsafeInline (generated). */
#include <cell/gcm/gcm_command_inline.h>

/* RSX label/report reservations and the non-blocking label query (cellGcmIsLabelPassed). */
#include <cell/gcm/ps3tc_gcm_labels.h>

#ifndef __SPU__
/* cellGcm<X>Measure / cellGcm<X>MeasureSize: command sizes without writing (generated). */
#include <cell/gcm/gcm_measure.h>
/* The same for the commands whose size depends on their arguments. */
#include <cell/gcm/gcm_measure_variable.h>
#endif

#endif /* __PSL1GHT_CELL_GCM_H__ */
