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
    void     *frontQueue;
    uint32_t  frontQueueSize;
    void     *rearQueue;
    uint32_t  rearQueueSize;
} CellSnd3RequestQueueCtx;

#ifdef __cplusplus
}
#endif

#include <cell/snd3/snd3_internal.h>

#endif /* __PS3DK_CELL_SND3_H__ */
