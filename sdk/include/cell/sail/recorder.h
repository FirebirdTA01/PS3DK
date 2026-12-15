/* cell/sail/recorder.h — cellSailRecorder. Independent. */
#ifndef __PS3DK_CELL_SAIL_RECORDER_H__
#define __PS3DK_CELL_SAIL_RECORDER_H__
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <cell/sail/common.h>
#include <cell/sail/common_rec.h>
#include <cell/sail/muxer.h>
#include <cell/sail/source.h>
#include <cell/sail/descriptor.h>
#include <cell/sail/profile.h>
#include <cell/sail/converter.h>
#include <cell/sail/feeder_audio.h>
#include <cell/sail/feeder_video.h>
#ifdef __PPU__
#include <ppu-types.h>
typedef struct CellSpurs CellSpurs;
#else
#ifndef ATTRIBUTE_PRXPTR
#define ATTRIBUTE_PRXPTR
#endif
#endif
#ifdef __cplusplus
extern "C" {
#endif
typedef void (*CellSailRecorderFuncNotified)(void*,CellSailEvent,uint64_t,uint64_t);
typedef enum { CELL_SAIL_RECORDER_STATE_INITIALIZED=0, CELL_SAIL_RECORDER_STATE_BOOT_TRANSITION=1, CELL_SAIL_RECORDER_STATE_CLOSED=2, CELL_SAIL_RECORDER_STATE_OPEN_TRANSITION=3, CELL_SAIL_RECORDER_STATE_OPENED=4, CELL_SAIL_RECORDER_STATE_START_TRANSITION=5, CELL_SAIL_RECORDER_STATE_RUNNING=6, CELL_SAIL_RECORDER_STATE_STOP_TRANSITION=7, CELL_SAIL_RECORDER_STATE_CLOSE_TRANSITION=8, CELL_SAIL_RECORDER_STATE_LOST=9 } CellSailRecorderStateType;
enum {
    CELL_SAIL_RECORDER_PRESET_AV_SYNC = 0,
    CELL_SAIL_RECORDER_PRESET_AS_IS   = 1,
};
typedef enum {
    CELL_SAIL_RECORDER_CALL_NONE         = 0,
    CELL_SAIL_RECORDER_CALL_BOOT         = 32,
    CELL_SAIL_RECORDER_CALL_OPEN_STREAM  = 33,
    CELL_SAIL_RECORDER_CALL_CLOSE_STREAM = 34,
    CELL_SAIL_RECORDER_CALL_START        = 41,
    CELL_SAIL_RECORDER_CALL_STOP         = 42,
} CellSailRecorderCallType;
typedef struct __attribute__((aligned(128))) CellSailRecorder { uint64_t internalData[1024]; } CellSailRecorder;

/* Set thisSize to sizeof of the structure. */
typedef struct CellSailRecorderAttribute {
    uint32_t thisSize;
    uint32_t preset;                 /* CELL_SAIL_RECORDER_PRESET_* */
    uint32_t maxAudioStreamNum;
    uint32_t maxVideoStreamNum;
    uint32_t maxUserStreamNum;
    uint32_t queueDepth;
    uint32_t timeScale;
} CellSailRecorderAttribute;
typedef struct CellSailRecorderResource {
    uint32_t   thisSize;
    CellSpurs *pSpurs    ATTRIBUTE_PRXPTR;
    void      *pReserved ATTRIBUTE_PRXPTR;
} CellSailRecorderResource;
typedef struct CellSailRecorderStartCommand {
    uint32_t thisSize;
    int      startType;
    uint64_t startTimeStamp;
    uint64_t duration;
} CellSailRecorderStartCommand;
typedef struct CellSailRecorderStopCommand {
    uint32_t thisSize;
    int      stopType;
    uint64_t stopTimeStamp;
} CellSailRecorderStopCommand;
typedef int (*CellSailRecorderFuncEnumerateFormat)(void*,int,int,int,void*,int);

/* Calls that end in a uint64_t userParam are asynchronous: the result arrives
 * as a CELL_SAIL_EVENT_RECORDER_CALL_COMPLETED event. */
int cellSailRecorderInitialize(CellSailRecorder *pSelf, CellSailMemAllocator *pAllocator,
                               CellSailRecorderFuncNotified pCallback, void *callbackArg,
                               CellSailRecorderAttribute *pAttribute,
                               CellSailRecorderResource *pResource);
int cellSailRecorderFinalize(CellSailRecorder *pSelf);
int cellSailRecorderReplaceEventHandler(CellSailRecorder *pSelf, CellSailRecorderFuncNotified pCallback,
                                        void *callbackArg, CellSailRecorderFuncNotified *ppOldCallback,
                                        void **pOldCallbackArg);
int cellSailRecorderSubscribeEvent(CellSailRecorder *pSelf, int eventType, uint64_t param);
int cellSailRecorderUnsubscribeEvent(CellSailRecorder *pSelf, int eventType);
int cellSailRecorderSetParameter(CellSailRecorder *pSelf, int parameterType, uint64_t param0, uint64_t param1);
int cellSailRecorderGetParameter(CellSailRecorder *pSelf, int parameterType, uint64_t *pParam0, uint64_t *pParam1);
int cellSailRecorderSetFeederAudio(CellSailRecorder *pSelf, int index, CellSailFeederAudio *pFeeder);
int cellSailRecorderSetFeederVideo(CellSailRecorder *pSelf, int index, CellSailFeederVideo *pFeeder);
int cellSailRecorderRegisterComposer(CellSailRecorder *pSelf, int streamType, CellSailComposer *pComposer);
int cellSailRecorderUnregisterComposer(CellSailRecorder *pSelf, int streamType, CellSailComposer **ppComposer);
int cellSailRecorderBoot(CellSailRecorder *pSelf, uint64_t userParam);
int cellSailRecorderCreateProfile(CellSailRecorder *pSelf, int streamType, CellSailProfile **ppProfile);
int cellSailRecorderDestroyProfile(CellSailRecorder *pSelf, CellSailProfile *pProfile);
int cellSailRecorderCreateVideoConverter(CellSailRecorder*, uint32_t, CellSailVideoFormat*,
                                         CellSailVideoFormat*, void*,
                                         CellSailVideoConverterFuncProcessDone, void*,
                                         CellSailVideoConverter**);
int cellSailRecorderDestroyVideoConverter(CellSailRecorder *pSelf, CellSailVideoConverter *pConverter);
int cellSailRecorderOpenStream(CellSailRecorder*, CellSailProfile*, int, const char*, void*,
                               CellSailRecorderFuncEnumerateFormat, uint64_t);
int cellSailRecorderCloseStream(CellSailRecorder *pSelf, uint64_t userParam);
int cellSailRecorderStart(CellSailRecorder *pSelf, CellSailRecorderStartCommand *pCommand,
                          const char *pPath, uint64_t userParam);
int cellSailRecorderStop(CellSailRecorder *pSelf, CellSailRecorderStopCommand *pCommand, uint64_t userParam);
int cellSailRecorderCancel(CellSailRecorder *pSelf);
#ifdef __cplusplus
}
#endif
#endif
