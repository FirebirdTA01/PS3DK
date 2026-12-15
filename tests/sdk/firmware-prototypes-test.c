/* Declarations of firmware functions pinned parameter by parameter.
 *
 * A wrong parameter list compiles and links, and the firmware then reads
 * whatever is in the registers.  Each PIN fails to compile when the header's
 * declaration differs from the one given here.  Add a row when a declaration
 * is corrected or when a new firmware library is declared.
 * Run by tests/sdk/firmware-prototypes-test.sh.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <cell/codec/libatrac3multi.h>
#include <cell/sail.h>
#include <cell/sail_rec.h>
#include <cell/spurs.h>
#include <cell/vpost.h>
#include <np.h>
#include <sysutil/sysutil_music.h>
#include <sysutil/sysutil_music2.h>

#define PIN(name, ret, ...) \
    _Static_assert(__builtin_types_compatible_p(__typeof__(&name), ret (*)(__VA_ARGS__)), \
                   #name ": the header declares other parameters")

PIN(cellVpostExec, int32_t, CellVpostHandle, const void *, const CellVpostCtrlParam *,
    void *, CellVpostPictureInfo *);

PIN(cellAtracMultiSetDataAndGetMemSize, int32_t, CellAtracMultiHandle *, uint8_t *,
    uint32_t, uint32_t, uint32_t, int32_t *, uint32_t *);
PIN(cellAtracMultiResetPlayPosition, int32_t, CellAtracMultiHandle *, uint32_t,
    uint32_t, int32_t *);
PIN(cellAtracMultiGetTrackArray, int32_t, CellAtracMultiHandle *, int32_t *);

PIN(cellMusicInitialize, int, int, sys_memory_container_t, int, CellMusicCallback, void *);
PIN(cellMusicInitialize2, int, int, int, CellMusic2Callback, void *);
PIN(cellMusicInitialize2SystemWorkload, int, int, CellMusic2Callback, void *, CellSpurs *,
    const uint8_t *, const CellSpursSystemWorkloadAttribute *);
PIN(cellMusicSetSelectionContext2, int, CellMusicSelectionContext *);
PIN(cellMusicGetSelectionContext2, int, CellMusicSelectionContext *);

PIN(sceNpClansInit, int, const SceNpCommunicationId *, const SceNpCommunicationPassphrase *,
    void *, size_t, uint32_t);
PIN(sceNpUtilGetPlatformType, SceNpPlatformType, const SceNpId *);
PIN(sceNpUtilSetPlatformType, int, SceNpId *, SceNpPlatformType);

/* libsail */
PIN(cellSailAviMovieGetHeader, int, CellSailAviMovie *, CellSailAviMainHeader *,
    CellSailAviExtendedHeader *);
PIN(cellSailAviMovieGetStreamByIndex, int, CellSailAviMovie *, uint32_t, CellSailAviStream *);
PIN(cellSailAviMovieGetStreamByTypeAndIndex, int, CellSailAviMovie *, CellSailAviMediaType *,
    uint32_t, CellSailAviStream *);
PIN(cellSailAviStreamGetHeader, int, CellSailAviStream *, CellSailAviStreamHeader *, void *,
    size_t);
PIN(cellSailAviStreamGetMediaType, int, CellSailAviStream *, CellSailAviMediaType *);
PIN(cellSailComposerGetEsAudioAu, int, CellSailComposer *, int, CellSailComposerAudioAuInfo *,
    int, int *, uint64_t);
PIN(cellSailComposerGetEsAudioParameter, int, CellSailComposer *, int,
    CellSailComposerEsAudioParameter *, size_t);
PIN(cellSailComposerGetEsVideoAu, int, CellSailComposer *, int, CellSailComposerVideoAuInfo *,
    int, int *, uint64_t);
PIN(cellSailComposerGetEsVideoParameter, int, CellSailComposer *, int,
    CellSailComposerEsVideoParameter *, size_t);
PIN(cellSailComposerInitialize, int, CellSailComposer *, const CellSailComposerFuncs *, void *);
PIN(cellSailComposerNotifyCallCompleted, void, CellSailComposer *, int);
PIN(cellSailComposerNotifySessionError, void, CellSailComposer *, int, int);
PIN(cellSailComposerReleaseEsAudioAu, int, CellSailComposer *, int, int);
PIN(cellSailComposerReleaseEsVideoAu, int, CellSailComposer *, int, int);
PIN(cellSailComposerTryGetEsAudioAu, int, CellSailComposer *, int, CellSailComposerAudioAuInfo
    *, int, int *);
PIN(cellSailComposerTryGetEsVideoAu, int, CellSailComposer *, int, CellSailComposerVideoAuInfo
    *, int, int *);
PIN(cellSailDescriptorCreateDatabase, int, CellSailDescriptor *, void *, size_t, uint64_t);
PIN(cellSailDescriptorSetParameter, int, CellSailDescriptor *, int, uint64_t, uint64_t);
PIN(cellSailPlayerBoot, int, CellSailPlayer *, uint64_t);
PIN(cellSailPlayerCancel, int, CellSailPlayer *);
PIN(cellSailPlayerCloseEsAudio, int, CellSailPlayer *, int, uint64_t);
PIN(cellSailPlayerCloseEsUser, int, CellSailPlayer *, int, uint64_t);
PIN(cellSailPlayerCloseEsVideo, int, CellSailPlayer *, int, uint64_t);
PIN(cellSailPlayerCloseStream, int, CellSailPlayer *, uint64_t);
PIN(cellSailPlayerCreateDescriptor, int, CellSailPlayer *, int, void *, const char *,
    CellSailDescriptor **);
PIN(cellSailPlayerDestroyDescriptor, int, CellSailPlayer *, CellSailDescriptor *);
PIN(cellSailPlayerGetCurrentDescriptor, CellSailDescriptor *, CellSailPlayer *);
PIN(cellSailPlayerGetDescriptorCount, int, CellSailPlayer *);
PIN(cellSailPlayerGetParameter, int, CellSailPlayer *, int, uint64_t *, uint64_t *);
PIN(cellSailPlayerGetRegisteredProtocols, int, CellSailPlayer *, char **, unsigned int *);
PIN(cellSailPlayerGetRepeatMode, int, CellSailPlayer *, CellSailStartCommand *);
PIN(cellSailPlayerInitialize, int, CellSailPlayer *, int, CellSailMemAllocator *,
    CellSailPlayerFuncNotified, void *, unsigned int, unsigned int, unsigned int, unsigned int);
PIN(cellSailPlayerInitialize2, int, CellSailPlayer *, CellSailMemAllocator *,
    CellSailPlayerFuncNotified, void *, CellSailPlayerAttribute *, CellSailPlayerResource *);
PIN(cellSailPlayerIsEsAudioMuted, int, CellSailPlayer *, int);
PIN(cellSailPlayerIsEsVideoMuted, int, CellSailPlayer *, int);
PIN(cellSailPlayerIsPaused, int, CellSailPlayer *);
PIN(cellSailPlayerNext, int, CellSailPlayer *, CellSailStartCommand *, uint64_t);
PIN(cellSailPlayerOpenEsAudio, int, CellSailPlayer *, int, void *, bool, uint64_t);
PIN(cellSailPlayerOpenEsUser, int, CellSailPlayer *, int, void *, bool, uint64_t);
PIN(cellSailPlayerOpenEsVideo, int, CellSailPlayer *, int, void *, bool, uint64_t);
PIN(cellSailPlayerOpenStream, int, CellSailPlayer *, uint64_t);
PIN(cellSailPlayerRegisterSource, int, CellSailPlayer *, const char *, CellSailSource *);
PIN(cellSailPlayerRemoveDescriptor, int, CellSailPlayer *, CellSailDescriptor **);
PIN(cellSailPlayerReopenEsAudio, int, CellSailPlayer *, int, void *, bool, uint64_t);
PIN(cellSailPlayerReopenEsUser, int, CellSailPlayer *, int, void *, bool, uint64_t);
PIN(cellSailPlayerReopenEsVideo, int, CellSailPlayer *, int, void *, bool, uint64_t);
PIN(cellSailPlayerReplaceEventHandler, int, CellSailPlayer *, CellSailPlayerFuncNotified, void
    *, CellSailPlayerFuncNotified *, void **);
PIN(cellSailPlayerSetAuReceiver, int, CellSailPlayer *, int, CellSailAuReceiver *);
PIN(cellSailPlayerSetEsAudioMuted, int, CellSailPlayer *, int, bool);
PIN(cellSailPlayerSetEsVideoMuted, int, CellSailPlayer *, int, bool);
PIN(cellSailPlayerSetGraphicsAdapter, int, CellSailPlayer *, int, CellSailGraphicsAdapter *);
PIN(cellSailPlayerSetParameter, int, CellSailPlayer *, int, uint64_t, uint64_t);
PIN(cellSailPlayerSetPaused, int, CellSailPlayer *, bool);
PIN(cellSailPlayerSetRendererAudio, int, CellSailPlayer *, int, CellSailRendererAudio *);
PIN(cellSailPlayerSetRendererVideo, int, CellSailPlayer *, int, CellSailRendererVideo *);
PIN(cellSailPlayerSetRepeatMode, int, CellSailPlayer *, int, CellSailStartCommand *);
PIN(cellSailPlayerSetSoundAdapter, int, CellSailPlayer *, int, CellSailSoundAdapter *);
PIN(cellSailPlayerStart, int, CellSailPlayer *, CellSailStartCommand *, uint64_t);
PIN(cellSailPlayerStop, int, CellSailPlayer *, uint64_t);
PIN(cellSailPlayerSubscribeEvent, int, CellSailPlayer *, int, uint64_t);
PIN(cellSailPlayerUnsubscribeEvent, int, CellSailPlayer *, int);
PIN(cellSailRecorderBoot, int, CellSailRecorder *, uint64_t);
PIN(cellSailRecorderCancel, int, CellSailRecorder *);
PIN(cellSailRecorderCloseStream, int, CellSailRecorder *, uint64_t);
PIN(cellSailRecorderCreateProfile, int, CellSailRecorder *, int, CellSailProfile **);
PIN(cellSailRecorderCreateVideoConverter, int, CellSailRecorder *, uint32_t, CellSailVideoFormat
    *, CellSailVideoFormat *, void *, CellSailVideoConverterFuncProcessDone, void *,
    CellSailVideoConverter **);
PIN(cellSailRecorderDestroyProfile, int, CellSailRecorder *, CellSailProfile *);
PIN(cellSailRecorderDestroyVideoConverter, int, CellSailRecorder *, CellSailVideoConverter *);
PIN(cellSailRecorderGetParameter, int, CellSailRecorder *, int, uint64_t *, uint64_t *);
PIN(cellSailRecorderInitialize, int, CellSailRecorder *, CellSailMemAllocator *,
    CellSailRecorderFuncNotified, void *, CellSailRecorderAttribute *, CellSailRecorderResource
    *);
PIN(cellSailRecorderOpenStream, int, CellSailRecorder *, CellSailProfile *, int, const char *,
    void *, CellSailRecorderFuncEnumerateFormat, uint64_t);
PIN(cellSailRecorderRegisterComposer, int, CellSailRecorder *, int, CellSailComposer *);
PIN(cellSailRecorderReplaceEventHandler, int, CellSailRecorder *, CellSailRecorderFuncNotified,
    void *, CellSailRecorderFuncNotified *, void **);
PIN(cellSailRecorderSetFeederAudio, int, CellSailRecorder *, int, CellSailFeederAudio *);
PIN(cellSailRecorderSetFeederVideo, int, CellSailRecorder *, int, CellSailFeederVideo *);
PIN(cellSailRecorderSetParameter, int, CellSailRecorder *, int, uint64_t, uint64_t);
PIN(cellSailRecorderStart, int, CellSailRecorder *, CellSailRecorderStartCommand *, const char
    *, uint64_t);
PIN(cellSailRecorderStop, int, CellSailRecorder *, CellSailRecorderStopCommand *, uint64_t);
PIN(cellSailRecorderSubscribeEvent, int, CellSailRecorder *, int, uint64_t);
PIN(cellSailRecorderUnregisterComposer, int, CellSailRecorder *, int, CellSailComposer **);
PIN(cellSailRecorderUnsubscribeEvent, int, CellSailRecorder *, int);

#ifdef SELF_CHECK   /* must not compile: one parameter short */
PIN(cellAtracMultiGetTrackArray, int32_t, CellAtracMultiHandle *);
#endif
