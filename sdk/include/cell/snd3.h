/* cell/snd3.h -- libsnd3 public definitions and low-level internals.
 *
 * PPU static archive (libsnd3.a).  This header defines only public constants
 * and structures whose exact values/layouts are published in the platform
 * documentation:
 *   - Error codes CELL_SND3_ERROR_* (0x80310301 .. 0x80310310)
 *   - CellSnd3KeyOnParam
 *   - CellSnd3RequestQueueCtx
 *
 * Intentionally omitted (neither the platform documentation nor public
 * sources publish their numeric values, so defining guessed ABI values would
 * break binary compatibility with code compiled against platform headers):
 *   - CELL_SND3_DATA_CTX_SIZE, CELL_SND3_SMF_CTX_SIZE, CELL_SND3_MAX_CORE
 *     (and therefore CellSnd3DataCtx, CellSnd3SmfCtx, CellSnd3VoiceBitCtx)
 *   - CELL_SND3_OFF, CELL_SND3_ON, CELL_SND3_INFINITY
 *   - CELL_SND3_MEM_INT, CELL_SND3_MEM_EXT
 *   - CELL_SND3_OUTPUT_2CH, CELL_SND3_OUTPUT_4CH
 *   - CELL_SND3_VOICESTATUS_* and CELL_SND3_PLAYSTATUS_*
 */
#ifndef __PS3DK_CELL_SND3_H__
#define __PS3DK_CELL_SND3_H__

#include <stddef.h>
#include <stdint.h>
#include <ppu-types.h>
#include <cellstatus.h>
#include <common/sdhd3.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- Error codes (values from the platform documentation) --------------- */

#define CELL_SND3_ERROR_PARAM          ((int32_t)0x80310301u)
#define CELL_SND3_ERROR_CREATE_MUTEX   ((int32_t)0x80310302u)
#define CELL_SND3_ERROR_SYNTH          ((int32_t)0x80310303u)
#define CELL_SND3_ERROR_ALREADY        ((int32_t)0x80310304u)
#define CELL_SND3_ERROR_NOTINIT        ((int32_t)0x80310305u)
#define CELL_SND3_ERROR_SMFFULL        ((int32_t)0x80310306u)
#define CELL_SND3_ERROR_HD3ID          ((int32_t)0x80310307u)
#define CELL_SND3_ERROR_SMF            ((int32_t)0x80310308u)
#define CELL_SND3_ERROR_SMFCTX         ((int32_t)0x80310309u)
#define CELL_SND3_ERROR_FORMAT         ((int32_t)0x8031030au)
#define CELL_SND3_ERROR_SMFID          ((int32_t)0x8031030bu)
#define CELL_SND3_ERROR_SOUNDDATAFULL  ((int32_t)0x8031030cu)
#define CELL_SND3_ERROR_VOICENUM       ((int32_t)0x8031030du)
#define CELL_SND3_ERROR_RESERVEDVOICE  ((int32_t)0x8031030eu)
#define CELL_SND3_ERROR_REQUESTQUEFULL ((int32_t)0x8031030fu)
#define CELL_SND3_ERROR_OUTPUTMODE     ((int32_t)0x80310310u)

/* ---- Documented public structures (layouts from platform docs) ---------- */

typedef struct CellSnd3KeyOnParam {
    uint8_t vel;
    uint8_t pan;
    uint8_t panEx;
    int32_t addPitch;
} CellSnd3KeyOnParam;

typedef struct CellSnd3RequestQueueCtx {
    void     *frontQueue ATTRIBUTE_PRXPTR;
    uint32_t  frontQueueSize;
    void     *rearQueue ATTRIBUTE_PRXPTR;
    uint32_t  rearQueueSize;
} CellSnd3RequestQueueCtx;

#define PS3TC_SND3_JOIN2(a, b) a##b
#define PS3TC_SND3_JOIN(a, b) PS3TC_SND3_JOIN2(a, b)
#ifdef __cplusplus
#if __cplusplus >= 201103L
#define PS3TC_SND3_STATIC_ASSERT(cond, msg) static_assert(cond, msg);
#else
#define PS3TC_SND3_STATIC_ASSERT(cond, msg) \
    typedef char PS3TC_SND3_JOIN(ps3tc_snd3_static_assert_, __LINE__)[(cond) ? 1 : -1];
#endif
#elif defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
#define PS3TC_SND3_STATIC_ASSERT(cond, msg) _Static_assert(cond, msg);
#else
#define PS3TC_SND3_STATIC_ASSERT(cond, msg) \
    typedef char PS3TC_SND3_JOIN(ps3tc_snd3_static_assert_, __LINE__)[(cond) ? 1 : -1];
#endif

PS3TC_SND3_STATIC_ASSERT(sizeof(CellSnd3KeyOnParam) == 8,
                         "CellSnd3KeyOnParam size must be 8")
PS3TC_SND3_STATIC_ASSERT(offsetof(CellSnd3KeyOnParam, vel) == 0
                         && offsetof(CellSnd3KeyOnParam, pan) == 1
                         && offsetof(CellSnd3KeyOnParam, panEx) == 2
                         && offsetof(CellSnd3KeyOnParam, addPitch) == 4,
                         "CellSnd3KeyOnParam field offsets")

/* Fixed 32-bit PRX pointer ABI on Cell targets (both ILP32 and LP64).
 * Host builds may opt out via -DATTRIBUTE_PRXPTR= and keep native pointers. */
#if defined(PS3TC_PRXPTR_IS_32BIT) && (defined(__powerpc__) || defined(__SPU__))
PS3TC_SND3_STATIC_ASSERT(sizeof(CellSnd3RequestQueueCtx) == 16,
                         "CellSnd3RequestQueueCtx size must be 16")
PS3TC_SND3_STATIC_ASSERT(sizeof(((CellSnd3RequestQueueCtx *)0)->frontQueue) == 4
                         && sizeof(((CellSnd3RequestQueueCtx *)0)->rearQueue) == 4,
                         "CellSnd3RequestQueueCtx pointer width must be 4")
PS3TC_SND3_STATIC_ASSERT(offsetof(CellSnd3RequestQueueCtx, frontQueue) == 0,
                         "CellSnd3RequestQueueCtx.frontQueue offset must be 0")
PS3TC_SND3_STATIC_ASSERT(offsetof(CellSnd3RequestQueueCtx, frontQueueSize) == 4,
                         "CellSnd3RequestQueueCtx.frontQueueSize offset must be 4")
PS3TC_SND3_STATIC_ASSERT(offsetof(CellSnd3RequestQueueCtx, rearQueue) == 8,
                         "CellSnd3RequestQueueCtx.rearQueue offset must be 8")
PS3TC_SND3_STATIC_ASSERT(offsetof(CellSnd3RequestQueueCtx, rearQueueSize) == 12,
                         "CellSnd3RequestQueueCtx.rearQueueSize offset must be 12")
#else
PS3TC_SND3_STATIC_ASSERT(offsetof(CellSnd3RequestQueueCtx, frontQueue) == 0
                         && offsetof(CellSnd3RequestQueueCtx, frontQueueSize)
                            == sizeof(((CellSnd3RequestQueueCtx *)0)->frontQueue)
                         && offsetof(CellSnd3RequestQueueCtx, rearQueue)
                            > offsetof(CellSnd3RequestQueueCtx, frontQueueSize)
                         && offsetof(CellSnd3RequestQueueCtx, rearQueueSize)
                            == offsetof(CellSnd3RequestQueueCtx, rearQueue)
                               + sizeof(((CellSnd3RequestQueueCtx *)0)->rearQueue),
                         "CellSnd3RequestQueueCtx host member order")
#endif

#undef PS3TC_SND3_STATIC_ASSERT
#undef PS3TC_SND3_JOIN
#undef PS3TC_SND3_JOIN2

#ifdef __cplusplus
}
#endif

#include <cell/snd3/snd3_internal.h>

#endif /* __PS3DK_CELL_SND3_H__ */
