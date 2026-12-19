/* cell/sail/muxer.h — cellSailComposer (user-defined muxer). Independent. */
#ifndef __PS3DK_CELL_SAIL_MUXER_H__
#define __PS3DK_CELL_SAIL_MUXER_H__
#include <stdint.h>
#include <stddef.h>
#include <cell/sail/common.h>
#include <cell/sail/common_rec.h>
#include <cell/sail/profile.h>
#ifdef __PPU__
#include <ppu-types.h>
#else
#ifndef ATTRIBUTE_PRXPTR
#define ATTRIBUTE_PRXPTR
#endif
#endif
#ifdef __cplusplus
extern "C" {
#endif
typedef struct CellSailComposerEsAudioParameter {
    int codecType;
    int flags;
    int reserved0;
    int reserved1;
    int maxBitrate;
    int aveBitrate;
    int sampleScale;
    int reserved2[3];
    CellSailAudioFormat format;
    void *pSpecificInfo ATTRIBUTE_PRXPTR;
} CellSailComposerEsAudioParameter;
typedef struct CellSailComposerEsVideoParameter {
    int codecType;
    int flags;
    int majorMode;
    int minorMode;
    int maxBitrate;
    int aveBitrate;
    int sampleScale;
    int gopDuration;
    int reserved[2];
    CellSailVideoFormat format;
    void *pSpecificInfo ATTRIBUTE_PRXPTR;
} CellSailComposerEsVideoParameter;
typedef struct { uint8_t *pAu ATTRIBUTE_PRXPTR; uint32_t auSize; int64_t pts; uint64_t reserved; uint32_t sessionId; void *specificInfo ATTRIBUTE_PRXPTR; } CellSailComposerAudioAuInfo;
typedef struct CellSailComposerVideoAuInfo {
    uint8_t *pAu ATTRIBUTE_PRXPTR;
    uint32_t auSize;
    int64_t pts[3];
    int64_t dts;
    uint64_t reserved;
    uint32_t sessionId;
    void *specificInfo ATTRIBUTE_PRXPTR;
} CellSailComposerVideoAuInfo;
typedef int  (*CellSailComposerFuncMakeup)(void*);
typedef int  (*CellSailComposerFuncCleanup)(void*);
typedef void (*CellSailComposerFuncOpenStream)(void*,void*,const char*);
typedef void (*CellSailComposerFuncCloseStream)(void*);
typedef void (*CellSailComposerFuncStart)(void*,const char*,uint32_t);
typedef void (*CellSailComposerFuncStop)(void*,int);
typedef void (*CellSailComposerFuncCancel)(void*);
typedef void (*CellSailComposerFuncEsAudioEnabled)(void*,int,const CellSailComposerEsAudioParameter*);
typedef void (*CellSailComposerFuncEsVideoEnabled)(void*,int,const CellSailComposerEsVideoParameter*);
typedef int  (*CellSailComposerFuncEsAudioAuOut)(void*,int,int);
typedef int  (*CellSailComposerFuncEsVideoAuOut)(void*,int,int);
typedef int  (*CellSailComposerFuncEsAudioEos)(void*,int);
typedef int  (*CellSailComposerFuncEsVideoEos)(void*,int);
typedef struct CellSailComposerFuncs {
    CellSailComposerFuncMakeup         pMakeup         ATTRIBUTE_PRXPTR;
    CellSailComposerFuncCleanup        pCleanup        ATTRIBUTE_PRXPTR;
    CellSailComposerFuncOpenStream     pOpenStream     ATTRIBUTE_PRXPTR;
    CellSailComposerFuncCloseStream    pCloseStream    ATTRIBUTE_PRXPTR;
    CellSailComposerFuncStart          pStart          ATTRIBUTE_PRXPTR;
    CellSailComposerFuncStop           pStop           ATTRIBUTE_PRXPTR;
    CellSailComposerFuncCancel         pCancel         ATTRIBUTE_PRXPTR;
    CellSailComposerFuncEsAudioEnabled pEsAudioEnabled ATTRIBUTE_PRXPTR;
    CellSailComposerFuncEsVideoEnabled pEsVideoEnabled ATTRIBUTE_PRXPTR;
    CellSailComposerFuncEsAudioAuOut   pEsAudioAuOut   ATTRIBUTE_PRXPTR;
    CellSailComposerFuncEsVideoAuOut   pEsVideoAuOut   ATTRIBUTE_PRXPTR;
    CellSailComposerFuncEsAudioEos     pEsAudioEos     ATTRIBUTE_PRXPTR;
    CellSailComposerFuncEsVideoEos     pEsVideoEos     ATTRIBUTE_PRXPTR;
    uint32_t                           reserved[4];    /* 32-bit pointers; keep 0 */
} CellSailComposerFuncs;

typedef struct { uint64_t internalData[40]; } CellSailComposer;

int cellSailComposerInitialize(CellSailComposer *pSelf, const CellSailComposerFuncs *pCallbacks,
                               void *callbackArg);
int cellSailComposerFinalize(CellSailComposer *pSelf);
/* index is the stream index of the audio or video elementary stream. */
int cellSailComposerGetEsAudioParameter(CellSailComposer *pSelf, int index,
                                        CellSailComposerEsAudioParameter *pParameter, size_t size);
int cellSailComposerGetEsVideoParameter(CellSailComposer *pSelf, int index,
                                        CellSailComposerEsVideoParameter *pParameter, size_t size);
int cellSailComposerGetEsAudioAu(CellSailComposer*, int, CellSailComposerAudioAuInfo*, int, int*, uint64_t);
int cellSailComposerTryGetEsAudioAu(CellSailComposer*, int, CellSailComposerAudioAuInfo*, int, int*);
int cellSailComposerReleaseEsAudioAu(CellSailComposer*, int, int);
int cellSailComposerGetEsVideoAu(CellSailComposer*, int, CellSailComposerVideoAuInfo*, int, int*, uint64_t);
int cellSailComposerTryGetEsVideoAu(CellSailComposer*, int, CellSailComposerVideoAuInfo*, int, int*);
int cellSailComposerReleaseEsVideoAu(CellSailComposer*, int, int);
void cellSailComposerNotifyCallCompleted(CellSailComposer *pSelf, int result);
void cellSailComposerNotifySessionError(CellSailComposer*, int, int);
#ifdef __cplusplus
}
#endif
#endif
