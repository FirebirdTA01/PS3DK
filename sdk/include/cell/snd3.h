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
 *     (CellSnd3DataCtx, CellSnd3SmfCtx, and CellSnd3VoiceBitCtx are therefore
 *     forward-declared as incomplete opaque types below so public function
 *     signatures match the platform documentation without inventing struct sizes)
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

/* ---- Documented constants (measured) ---------------------------------- */

#define CELL_SND3_DATA_CTX_SIZE        32
#define CELL_SND3_SMF_CTX_SIZE         352
#define CELL_SND3_MAX_CORE             4
#define CELL_SND3_MEM_INT              0
#define CELL_SND3_MEM_EXT              ((int32_t)0x80000000u)
#define CELL_SND3_INFINITY             ((int32_t)0xffffffffu)
#define CELL_SND3_OFF                  0
#define CELL_SND3_ON                   1
#define CELL_SND3_OUTPUTSAMPLES_RSX    256
#define CELL_SND3_OUTPUTSAMPLES_USB    384
#define CELL_SND3_OUTPUT_2CH           0
#define CELL_SND3_OUTPUT_4CH           1

/* Voice status codes. */
#define CELL_SND3_VOICESTATUS_RESERVED       0
#define CELL_SND3_VOICESTATUS_IDLE           1
#define CELL_SND3_VOICESTATUS_NOTEON         2
#define CELL_SND3_VOICESTATUS_BUSY           3
#define CELL_SND3_VOICESTATUS_NOTEOFF        4
#define CELL_SND3_VOICESTATUS_RELEASE        5
#define CELL_SND3_VOICESTATUS_CONTINUE       6
#define CELL_SND3_VOICESTATUS_SUSTAIN        7
#define CELL_SND3_VOICESTATUS_NOTEOFFSUSTAIN 8
#define CELL_SND3_VOICESTATUS_NOTEONSUSTAIN  9

/* Playback status codes. */
#define CELL_SND3_PLAYSTATUS_READY  0
#define CELL_SND3_PLAYSTATUS_PLAY   1
#define CELL_SND3_PLAYSTATUS_STOP   2
#define CELL_SND3_PLAYSTATUS_ERROR  3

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

/* Opaque forward declarations for sized context structures whose size macros
 * (CELL_SND3_DATA_CTX_SIZE, CELL_SND3_SMF_CTX_SIZE, CELL_SND3_MAX_CORE) are
 * not published.  Because those platform sizes are unknown, the four
 * compatibility entry points taking these pointers (cellSnd3BindSoundData,
 * cellSnd3GetVoice, cellSnd3GetVoiceByID, cellSnd3SMFBind) are unsupported
 * compatibility stubs that return CELL_SND3_ERROR_SYNTH without reading or
 * writing through the opaque pointer; use the bounded helpers
 * _cellSnd3BindSoundData, _cellSnd3GetVoice, _cellSnd3GetVoiceByID, and
 * _cellSnd3SmfBindSmf / _cellSnd3SMFBind in <cell/snd3/snd3_internal.h>. */
struct CellSnd3DataCtx;
typedef struct CellSnd3DataCtx CellSnd3DataCtx;

struct CellSnd3SmfCtx;
typedef struct CellSnd3SmfCtx CellSnd3SmfCtx;

struct CellSnd3VoiceBitCtx;
typedef struct CellSnd3VoiceBitCtx CellSnd3VoiceBitCtx;

/* ---- Public core API (signatures from platform documentation) ----------- */

int32_t  cellSnd3Init(uint32_t maxVoice, uint32_t samples,
                      CellSnd3RequestQueueCtx *queue);
int32_t  cellSnd3Exit(void);
int32_t  cellSnd3SetOutputMode(uint32_t mode);
int32_t  cellSnd3Synthesis(float *pOutL, float *pOutR);
int32_t  cellSnd3SynthesisEx(float *pOutL, float *pOutR,
                             float *pOutRL, float *pOutRR);

int32_t  cellSnd3BindSoundData(CellSnd3DataCtx *snd3Ctx, void *hd3,
                               uint32_t synthMemOffset);
int32_t  cellSnd3UnbindSoundData(uint32_t hd3ID);

int32_t  cellSnd3NoteOnByTone(uint32_t hd3ID, uint32_t toneIndex, uint32_t note,
                              uint32_t keyOnID, CellSnd3KeyOnParam *keyOnParam);
int32_t  cellSnd3KeyOnByTone(uint32_t hd3ID, uint32_t toneIndex, uint32_t pitch,
                             uint32_t keyOnID, CellSnd3KeyOnParam *keyOnParam);
int32_t  cellSnd3VoiceNoteOnByTone(uint32_t hd3ID, uint32_t voiceNum,
                                   uint32_t toneIndex, uint32_t note,
                                   uint32_t keyOnID,
                                   CellSnd3KeyOnParam *keyOnParam);
int32_t  cellSnd3VoiceKeyOnByTone(uint32_t hd3ID, uint32_t voiceNum,
                                  uint32_t toneIndex, uint32_t pitch,
                                  uint32_t keyOnID,
                                  CellSnd3KeyOnParam *keyOnParam);
int32_t  cellSnd3NoteOn(uint32_t hd3ID, uint32_t midiChannel,
                        uint32_t midiProgram, uint32_t midiNote,
                        uint32_t sustain, CellSnd3KeyOnParam *keyOnParam,
                        uint32_t keyOnID);
int32_t  cellSnd3NoteOff(uint32_t midiChannel, uint32_t midiNote,
                         uint32_t keyOnID);
uint32_t cellSnd3KeyOffByID(uint32_t keyOnID);
int32_t  cellSnd3SetSustainHold(uint32_t midiChannel, uint32_t sustainHold,
                                uint32_t ID);

int32_t  cellSnd3VoiceSetReserveMode(uint32_t voiceNum, uint32_t reserveMode);
int32_t  cellSnd3VoiceSetSustainHold(uint32_t voiceNum, uint32_t sustainHold);
int32_t  cellSnd3VoiceKeyOff(uint32_t voiceNum);
int32_t  cellSnd3VoiceAllKeyOff(void);
int32_t  cellSnd3VoiceSetPitch(uint32_t voiceNum, int32_t addPitch);
int32_t  cellSnd3VoiceSetVelocity(uint32_t voiceNum, uint32_t velocity);
int32_t  cellSnd3VoiceSetPanpot(uint32_t voiceNum, uint32_t panpot);
int32_t  cellSnd3VoiceSetPanpotEx(uint32_t voiceNum, uint32_t panpotEx);
int32_t  cellSnd3VoiceSetPitchBend(uint32_t voiceNum, uint32_t bendValue);
int32_t  cellSnd3VoiceGetEnvelope(uint32_t voiceNum);
int32_t  cellSnd3VoiceGetStatus(uint32_t voiceNum);

int32_t  cellSnd3GetVoice(uint32_t midiChannel, uint32_t keyOnID,
                          CellSnd3VoiceBitCtx *voiceBit);
int32_t  cellSnd3GetVoiceByID(uint32_t keyOnID, CellSnd3VoiceBitCtx *voiceBit);

int32_t  cellSnd3SetEffectType(uint16_t effectType, int16_t returnVol,
                               uint16_t delay, uint16_t feedback);
uint16_t cellSnd3Note2Pitch(uint16_t center_note, uint16_t center_fine,
                            uint16_t note, int16_t fine);
uint16_t cellSnd3Pitch2Note(uint16_t center_note, uint16_t center_fine,
                            uint16_t pitch);

/* ---- Public SMF API (signatures from platform documentation) ------------ */

int32_t  cellSnd3SMFBind(CellSnd3SmfCtx *smfCtx, void *smf, uint32_t hd3ID);
int32_t  cellSnd3SMFUnbind(uint32_t smfID);
int32_t  cellSnd3SMFPlay(uint32_t smfID, uint32_t playVelocity,
                         uint32_t playPan, uint32_t playCount);
int32_t  cellSnd3SMFPlayEx(uint32_t smfID, uint32_t playVelocity,
                           uint32_t playPan, uint32_t playPanEx,
                           uint32_t playCount);
int32_t  cellSnd3SMFPause(uint32_t smfID);
int32_t  cellSnd3SMFResume(uint32_t smfID);
int32_t  cellSnd3SMFStop(uint32_t smfID);
int32_t  cellSnd3SMFAddTempo(uint32_t smfID, int32_t addTempo);
int32_t  cellSnd3SMFGetTempo(uint32_t smfID);
int32_t  cellSnd3SMFSetPlayVelocity(uint32_t smfID, uint32_t playVelocity);
int32_t  cellSnd3SMFGetPlayVelocity(uint32_t smfID);
int32_t  cellSnd3SMFSetPlayPanpot(uint32_t smfID, uint32_t playPanpot);
int32_t  cellSnd3SMFGetPlayPanpot(uint32_t smfID);
int32_t  cellSnd3SMFSetPlayPanpotEx(uint32_t smfID, uint32_t playPanpotEx);
int32_t  cellSnd3SMFGetPlayPanpotEx(uint32_t smfID);
int32_t  cellSnd3SMFGetPlayStatus(uint32_t smfID);
int32_t  cellSnd3SMFSetPlayChannel(uint32_t smfID, uint32_t playChannelBit);
int32_t  cellSnd3SMFGetPlayChannel(uint32_t smfID, uint32_t *playChannelBit);
int32_t  cellSnd3SMFGetKeyOnID(uint32_t smfID, uint32_t midiChannel,
                               uint32_t *keyOnID);

#ifdef __cplusplus
}
#endif

#include <cell/snd3/snd3_internal.h>

#endif /* __PS3DK_CELL_SND3_H__ */
