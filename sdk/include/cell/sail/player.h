/* cell/sail/player.h — cellSail player. */
#ifndef __PS3DK_CELL_SAIL_PLAYER_H__
#define __PS3DK_CELL_SAIL_PLAYER_H__
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <cell/fs/cell_fs_file_api.h>   /* CellFsStat */
#include <cell/sail/common.h>
#include <cell/sail/descriptor.h>
/* the component types the cellSailPlayerAdd* calls take */
#include <cell/sail/source.h>
#include <cell/sail/sound_adapter.h>
#include <cell/sail/graphics_adapter.h>
#include <cell/sail/au_receiver.h>
#include <cell/sail/renderer_audio.h>
#include <cell/sail/renderer_video.h>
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
#define CELL_SAIL_MAX_LENGTH_PROTOCOL_NAME_WITH_NULL_TERMINATE 32
#define CELL_SAIL_MAX_NUM_DESCRIPTORS 2
#define CELL_SAIL_PROTOCOL_CELL_FS "x-cell-fs"
typedef void (*CellSailPlayerFuncNotified)(void*,CellSailEvent,uint64_t,uint64_t);
typedef enum { CELL_SAIL_PLAYER_STATE_INITIALIZED=0, CELL_SAIL_PLAYER_STATE_BOOT_TRANSITION=1, CELL_SAIL_PLAYER_STATE_CLOSED=2, CELL_SAIL_PLAYER_STATE_OPEN_TRANSITION=3, CELL_SAIL_PLAYER_STATE_OPENED=4, CELL_SAIL_PLAYER_STATE_START_TRANSITION=5, CELL_SAIL_PLAYER_STATE_RUNNING=6, CELL_SAIL_PLAYER_STATE_STOP_TRANSITION=7, CELL_SAIL_PLAYER_STATE_CLOSE_TRANSITION=8, CELL_SAIL_PLAYER_STATE_LOST=9 } CellSailPlayerStateType;
typedef enum { CELL_SAIL_PLAYER_CALL_NONE=0, CELL_SAIL_PLAYER_CALL_BOOT=1, CELL_SAIL_PLAYER_CALL_OPEN_STREAM=2, CELL_SAIL_PLAYER_CALL_CLOSE_STREAM=3, CELL_SAIL_PLAYER_CALL_OPEN_ES_AUDIO=4, CELL_SAIL_PLAYER_CALL_OPEN_ES_VIDEO=5, CELL_SAIL_PLAYER_CALL_OPEN_ES_USER=6, CELL_SAIL_PLAYER_CALL_CLOSE_ES_AUDIO=7, CELL_SAIL_PLAYER_CALL_CLOSE_ES_VIDEO=8, CELL_SAIL_PLAYER_CALL_CLOSE_ES_USER=9, CELL_SAIL_PLAYER_CALL_START=10, CELL_SAIL_PLAYER_CALL_STOP=11, CELL_SAIL_PLAYER_CALL_NEXT=12, CELL_SAIL_PLAYER_CALL_REOPEN_ES_AUDIO=13, CELL_SAIL_PLAYER_CALL_REOPEN_ES_VIDEO=14, CELL_SAIL_PLAYER_CALL_REOPEN_ES_USER=15 } CellSailPlayerCallType;
typedef enum { CELL_SAIL_PLAYER_PRESET_AV_SYNC=0, CELL_SAIL_PLAYER_PRESET_AS_IS=1, CELL_SAIL_PLAYER_PRESET_AV_SYNC_59_94HZ=2, CELL_SAIL_PLAYER_PRESET_AV_SYNC_29_97HZ=3, CELL_SAIL_PLAYER_PRESET_AV_SYNC_50HZ=4, CELL_SAIL_PLAYER_PRESET_AV_SYNC_25HZ=5, CELL_SAIL_PLAYER_PRESET_AV_SYNC_AUTO_DETECT=6 } CellSailPlayerPresetType;

typedef struct { uint64_t internalData[128]; } CellSailPlayer;

typedef enum {
    CELL_SAIL_REPEAT_ONCE = 0,
    CELL_SAIL_REPEAT_LOOP = 1,
    CELL_SAIL_REPEAT_NEXT = 2,
} CellSailRepeatType;

typedef struct CellSailPlayerAttribute {
    int          playerPreset;       /* CellSailPlayerPresetType */
    unsigned int maxAudioStreamNum;
    unsigned int maxVideoStreamNum;
    unsigned int maxUserStreamNum;
    unsigned int queueDepth;
    uint32_t     reserved0;
    uint32_t     reserved1;
    uint32_t     reserved2;
} CellSailPlayerAttribute;

typedef struct CellSailPlayerResource {
    CellSpurs *pSpurs ATTRIBUTE_PRXPTR;
    uint32_t   reserved0;
    uint32_t   reserved1;
    uint32_t   reserved2;
} CellSailPlayerResource;

/* File access the player can use in place of its own (CELL_SAIL_PARAMETER_FS). */
typedef int (*CellSailFsFuncOpen)(const char*,int,int*,void*,uint64_t);
typedef int (*CellSailFsFuncOpenSecond)(const char*,int,int,void*,uint64_t);
typedef int (*CellSailFsFuncClose)(int);
typedef int (*CellSailFsFuncFstat)(int,CellFsStat*);
typedef int (*CellSailFsFuncRead)(int,void*,uint64_t,uint64_t*);
typedef int (*CellSailFsFuncLseek)(int,int64_t,int,uint64_t*);
typedef int (*CellSailFsFuncCancel)(int);
typedef struct CellSailFsReadFuncs {
    CellSailFsFuncOpen       pOpen       ATTRIBUTE_PRXPTR;
    CellSailFsFuncOpenSecond pOpenSecond ATTRIBUTE_PRXPTR;
    CellSailFsFuncClose      pClose      ATTRIBUTE_PRXPTR;
    CellSailFsFuncFstat      pFstat      ATTRIBUTE_PRXPTR;
    CellSailFsFuncRead       pRead       ATTRIBUTE_PRXPTR;
    CellSailFsFuncLseek      pLseek      ATTRIBUTE_PRXPTR;
    CellSailFsFuncCancel     pCancel     ATTRIBUTE_PRXPTR;
    uint32_t                 reserved[2];
} CellSailFsReadFuncs;
typedef struct CellSailFsRead {
    uint32_t            capability;
    CellSailFsReadFuncs funcs;
} CellSailFsRead;

/* Calls that end in a uint64_t userParam are asynchronous: the result arrives
 * as a CELL_SAIL_EVENT_PLAYER_CALL_COMPLETED event. */
int cellSailPlayerInitialize(CellSailPlayer *pSelf, int playerPreset,
                             CellSailMemAllocator *pAllocator,
                             CellSailPlayerFuncNotified pCallback, void *callbackArg,
                             unsigned int maxAudioStreamNum, unsigned int maxVideoStreamNum,
                             unsigned int maxUserStreamNum, unsigned int queueDepth);
int cellSailPlayerInitialize2(CellSailPlayer *pSelf, CellSailMemAllocator *pAllocator,
                              CellSailPlayerFuncNotified pCallback, void *callbackArg,
                              CellSailPlayerAttribute *pAttribute,
                              CellSailPlayerResource *pResource);
int cellSailPlayerFinalize(CellSailPlayer *pSelf);
int cellSailPlayerReplaceEventHandler(CellSailPlayer *pSelf, CellSailPlayerFuncNotified pCallback,
                                      void *callbackArg, CellSailPlayerFuncNotified *ppOldCallback,
                                      void **pOldCallbackArg);
int cellSailPlayerSubscribeEvent(CellSailPlayer *pSelf, int eventType, uint64_t param);
int cellSailPlayerUnsubscribeEvent(CellSailPlayer *pSelf, int eventType);

int cellSailPlayerSetParameter(CellSailPlayer *pSelf, int parameterType, uint64_t param0, uint64_t param1);
int cellSailPlayerGetParameter(CellSailPlayer *pSelf, int parameterType, uint64_t *pParam0, uint64_t *pParam1);

int cellSailPlayerRegisterSource(CellSailPlayer *pSelf, const char *pProtocolName, CellSailSource *pSource);
int cellSailPlayerGetRegisteredProtocols(CellSailPlayer *pSelf, char **ppProtocolNames, unsigned int *pNum);
int cellSailPlayerSetSoundAdapter(CellSailPlayer *pSelf, int index, CellSailSoundAdapter *pAdapter);
int cellSailPlayerSetGraphicsAdapter(CellSailPlayer *pSelf, int index, CellSailGraphicsAdapter *pAdapter);
int cellSailPlayerSetAuReceiver(CellSailPlayer *pSelf, int index, CellSailAuReceiver *pAuReceiver);
int cellSailPlayerSetRendererAudio(CellSailPlayer *pSelf, int index, CellSailRendererAudio *pRenderer);
int cellSailPlayerSetRendererVideo(CellSailPlayer *pSelf, int index, CellSailRendererVideo *pRenderer);

int cellSailPlayerBoot(CellSailPlayer *pSelf, uint64_t userParam);

int cellSailPlayerCreateDescriptor(CellSailPlayer *pSelf, int streamType, void *pMediaInfo,
                                   const char *pUri, CellSailDescriptor **ppDescriptor);
int cellSailPlayerDestroyDescriptor(CellSailPlayer *pSelf, CellSailDescriptor *pDescriptor);
int cellSailPlayerAddDescriptor(CellSailPlayer *pSelf, CellSailDescriptor *pDescriptor);
int cellSailPlayerRemoveDescriptor(CellSailPlayer *pSelf, CellSailDescriptor **ppDescriptor);
int cellSailPlayerGetDescriptorCount(CellSailPlayer *pSelf);
CellSailDescriptor *cellSailPlayerGetCurrentDescriptor(CellSailPlayer *pSelf);

int cellSailPlayerOpenStream(CellSailPlayer *pSelf, uint64_t userParam);
int cellSailPlayerCloseStream(CellSailPlayer *pSelf, uint64_t userParam);
/* The elementary stream calls take the stream index first. */
int cellSailPlayerOpenEsAudio(CellSailPlayer*, int, void*, bool, uint64_t);
int cellSailPlayerOpenEsVideo(CellSailPlayer*, int, void*, bool, uint64_t);
int cellSailPlayerOpenEsUser(CellSailPlayer*, int, void*, bool, uint64_t);
int cellSailPlayerReopenEsAudio(CellSailPlayer*, int, void*, bool, uint64_t);
int cellSailPlayerReopenEsVideo(CellSailPlayer*, int, void*, bool, uint64_t);
int cellSailPlayerReopenEsUser(CellSailPlayer*, int, void*, bool, uint64_t);
int cellSailPlayerCloseEsAudio(CellSailPlayer*, int, uint64_t);
int cellSailPlayerCloseEsVideo(CellSailPlayer*, int, uint64_t);
int cellSailPlayerCloseEsUser(CellSailPlayer*, int, uint64_t);

int cellSailPlayerStart(CellSailPlayer *pSelf, CellSailStartCommand *pCommand, uint64_t userParam);
int cellSailPlayerStop(CellSailPlayer *pSelf, uint64_t userParam);
int cellSailPlayerNext(CellSailPlayer *pSelf, CellSailStartCommand *pCommand, uint64_t userParam);
int cellSailPlayerCancel(CellSailPlayer *pSelf);
int cellSailPlayerSetPaused(CellSailPlayer *pSelf, bool paused);
int cellSailPlayerIsPaused(CellSailPlayer *pSelf);
int cellSailPlayerSetRepeatMode(CellSailPlayer *pSelf, int repeatMode, CellSailStartCommand *pCommand);
int cellSailPlayerGetRepeatMode(CellSailPlayer *pSelf, CellSailStartCommand *pCommand);
int cellSailPlayerSetEsAudioMuted(CellSailPlayer *pSelf, int index, bool muted);
int cellSailPlayerSetEsVideoMuted(CellSailPlayer *pSelf, int index, bool muted);
int cellSailPlayerIsEsAudioMuted(CellSailPlayer *pSelf, int index);
int cellSailPlayerIsEsVideoMuted(CellSailPlayer *pSelf, int index);
#ifdef __cplusplus
}
#endif
#endif
