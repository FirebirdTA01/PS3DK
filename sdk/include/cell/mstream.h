/* cell/mstream.h - MultiStream: a software audio mixer that plays many
 * streams through one cellAudio port, with per-stream routing and volumes.
 *
 * The library owns a block of caller-provided memory (sized by
 * cellMSSystemGetNeededMemorySize), mixes on SPU threads or SPURS, and asks
 * the application for more data through callbacks raised on the PPU by
 * cellMSSystemGenerateCallbacks.  Streams are numbered 0..channelCount-1;
 * cellMSStreamOpen hands out a free one.
 *
 * An out-of-range system configuration is a programming error: the library
 * reports it and stops, it does not return an error code.
 *
 * libmstream (PPU). */
#ifndef PS3TC_CELL_MSTREAM_H
#define PS3TC_CELL_MSTREAM_H

#include <stdint.h>
#include <cell/audio.h>
#include <cell/spurs.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- limits and flags ------------------------------------------------ */

#define CELL_MS_MAX_STREAMS            (512)   /* most streams one system can hold */
#define CELL_MS_MAX_CHANNEL            (7)     /* highest channel index (8 channels) */
#define CELL_MS_EQ_MAX_BANDS           (512)
#define CELL_MS_BUS_FLAG               (0x80000)

#define CELL_MS_NOFLAGS                (0)
#define CELL_MS_STREAM_NOFLAGS         (0)
#define CELL_MS_DEBUG_FLAG             (1)     /* CellMSSystemConfig.flags */
#define CELL_MS_ROUTABLE_STREAMS_FLAG  (2)     /* CellMSSystemConfig.flags */

/* ---- buses ---------------------------------------------------------------
 * Bus numbers carry CELL_MS_BUS_FLAG; 0 is the master bus.  A stream joins a bus
 * through CellMSInfo.SubBusGroup. */
#define CELL_MS_MASTER_BUS             (CELL_MS_BUS_FLAG | 0)
#define CELL_MS_SUBBUS_1              (CELL_MS_BUS_FLAG | 1)
#define CELL_MS_SUBBUS_2              (CELL_MS_BUS_FLAG | 2)
#define CELL_MS_SUBBUS_3              (CELL_MS_BUS_FLAG | 3)
#define CELL_MS_SUBBUS_4              (CELL_MS_BUS_FLAG | 4)
#define CELL_MS_SUBBUS_5              (CELL_MS_BUS_FLAG | 5)
#define CELL_MS_SUBBUS_6              (CELL_MS_BUS_FLAG | 6)
#define CELL_MS_SUBBUS_7              (CELL_MS_BUS_FLAG | 7)
#define CELL_MS_SUBBUS_8              (CELL_MS_BUS_FLAG | 8)
#define CELL_MS_SUBBUS_9              (CELL_MS_BUS_FLAG | 9)
#define CELL_MS_SUBBUS_10             (CELL_MS_BUS_FLAG | 10)
#define CELL_MS_SUBBUS_11             (CELL_MS_BUS_FLAG | 11)
#define CELL_MS_SUBBUS_12             (CELL_MS_BUS_FLAG | 12)
#define CELL_MS_SUBBUS_13             (CELL_MS_BUS_FLAG | 13)
#define CELL_MS_SUBBUS_14             (CELL_MS_BUS_FLAG | 14)
#define CELL_MS_SUBBUS_15             (CELL_MS_BUS_FLAG | 15)
#define CELL_MS_SUBBUS_16             (CELL_MS_BUS_FLAG | 16)
#define CELL_MS_SUBBUS_17             (CELL_MS_BUS_FLAG | 17)
#define CELL_MS_SUBBUS_18             (CELL_MS_BUS_FLAG | 18)
#define CELL_MS_SUBBUS_19             (CELL_MS_BUS_FLAG | 19)
#define CELL_MS_SUBBUS_20             (CELL_MS_BUS_FLAG | 20)
#define CELL_MS_SUBBUS_21             (CELL_MS_BUS_FLAG | 21)
#define CELL_MS_SUBBUS_22             (CELL_MS_BUS_FLAG | 22)
#define CELL_MS_SUBBUS_23             (CELL_MS_BUS_FLAG | 23)
#define CELL_MS_SUBBUS_24             (CELL_MS_BUS_FLAG | 24)
#define CELL_MS_SUBBUS_25             (CELL_MS_BUS_FLAG | 25)
#define CELL_MS_SUBBUS_26             (CELL_MS_BUS_FLAG | 26)
#define CELL_MS_SUBBUS_27             (CELL_MS_BUS_FLAG | 27)
#define CELL_MS_SUBBUS_28             (CELL_MS_BUS_FLAG | 28)
#define CELL_MS_SUBBUS_29             (CELL_MS_BUS_FLAG | 29)
#define CELL_MS_SUBBUS_30             (CELL_MS_BUS_FLAG | 30)
#define CELL_MS_SUBBUS_31             (CELL_MS_BUS_FLAG | 31)

/* ---- callback types (the callbackType argument) --------------------------- */
#define CELL_MS_CALLBACK_MOREDATA       (1)   /* a buffer finished: refill it, queue it with SetSecondRead */
#define CELL_MS_CALLBACK_CLOSESTREAM    (2)   /* an auto-close stream ran out and closed */
#define CELL_MS_CALLBACK_FINISHEDDRY    (3)
#define CELL_MS_CALLBACK_FINISHSTREAM   (4)   /* a stopped stream finished */
#define CELL_MS_CALLBACK_MP3DECODEERROR (5)

/* ---- stream input types (CellMSInfo.inputType) ----------------------------- */
#define CELL_MS_16BIT_BIG              (0)
#define CELL_MS_16BIT_LITTLE           (1)
#define CELL_MS_32BIT_FLOAT            (2)
#define CELL_MS_ADPCM                  (3)
#define CELL_MS_ATRAC_LOW              (4)
#define CELL_MS_ATRAC_MEDIUM           (5)
#define CELL_MS_ATRAC_HIGH             (6)
#define CELL_MS_MP3                    (7)

/* ---- stream status bits (cellMSStreamGetStatus) ---------------------------- */
#define CELL_MS_STREAM_OFF             (0)
#define CELL_MS_STREAM_ON              (1)
#define CELL_MS_STREAM_PRIORITY_MUTE   (2)
#define CELL_MS_STREAM_PAUSE           (4)
#define CELL_MS_STREAM_PAUSE_SUB       (8)
#define CELL_MS_STREAM_PENDING         (16)   /* playing, not yet mixed */
#define CELL_MS_STREAM_CLOSED          (32)

/* ---- stream flags and other values ------------------------------------------ */
#define CELL_MS_STREAM_AUTOCLOSE       (1)    /* CellMSInfo.flags: close when the data runs out */
#define CELL_MS_STOP                   (0)    /* cellMSCoreStop flag */
#define CELL_MS_KEYOFF                 (-1)   /* cellMSCoreStop flag */
#define CELL_MS_DSPOFF                 (-1)
#define CELL_MS_ALLOC_DSPHANDLE        (-1)
#define CELL_MS_PRIORITY_MAX_THRESHOLD (10000000)
#define CELL_MS_PRIORITY_OFF           (-1)   /* a stream level: not ranked, always plays */
#define CELL_MS_PRIORITY_UNLIMITED     (CELL_MS_MAX_STREAMS)   /* a bank limit: no limit */
#define CELL_MS_ENVELOPE_MAX_POINTS    (33)
#define CELL_MS_ENVELOPE_NO_LOOP       (255)  /* CellMSEnvelope.LoopStart: no loop */
#define CELL_MS_ENVELOPE_LIN           (0)    /* CellMSEnvelope.Type: linear segments */
#define CELL_MS_ENVELOPE_EXP           (1)    /* CellMSEnvelope.Type: squared progress per segment */

/* One envelope point: X in milliseconds from the start of play, Y the gain. */
typedef struct CellMSEnvPoint {
	unsigned int X;
	float Y;
} CellMSEnvPoint;

/* A volume envelope (cellMSEnvSetup).  Points must have strictly increasing X;
 * after the last point the gain holds its Y, or time returns to
 * Point[LoopStart].X when LoopStart is not CELL_MS_ENVELOPE_NO_LOOP. */
typedef struct CellMSEnvelope {
	CellMSEnvPoint Point[CELL_MS_ENVELOPE_MAX_POINTS];
	unsigned int ReleaseRate;   /* stored; not applied yet */
	unsigned int NumPoints;
	unsigned int LoopStart;
	unsigned int Type;
} CellMSEnvelope;

/* cellMSSystemConfigureSysUtilEx flags: SUPPORTSLPCM is required */
#define CELL_MS_AUDIOMODESELECT_SUPPORTSLPCM   (1)
#define CELL_MS_AUDIOMODESELECT_SUPPORTSDOLBY  (2)
#define CELL_MS_AUDIOMODESELECT_SUPPORTSDTS    (4)
#define CELL_MS_AUDIOMODESELECT_PREFERDOLBY    (8)
#define CELL_MS_AUDIOMODESELECT_PREFERDTS      (16)

/* ---- error codes (cellMSSystemGetLastError and int returns) ------------ */

#define CELL_MS_ERROR                  8000000
#define CELL_MS_ERROR_SYSPAUSED        (CELL_MS_ERROR + 1)
#define CELL_MS_ERROR_INVAL            (CELL_MS_ERROR + 2)
#define CELL_MS_ERROR_WRONGSTATE       (CELL_MS_ERROR + 3)
#define CELL_MS_ERROR_RESOURCEUNAVAIL  (CELL_MS_ERROR + 4)
#define CELL_MS_ERROR_CIRCULARDEPEND   (CELL_MS_ERROR + 5)
#define CELL_MS_ERROR_BUSMISMATCH      (CELL_MS_ERROR + 6)
#define CELL_MS_ERROR_INVALIDELF       (CELL_MS_ERROR + 7)
#define CELL_MS_ERROR_FILEACCESS       (CELL_MS_ERROR + 8)
#define CELL_MS_ERROR_INVALIDENV       (CELL_MS_ERROR + 9)
#define CELL_MS_ERROR_OUTOFRANGE       (CELL_MS_ERROR + 10)
#define CELL_MS_ERROR_BADMODE          (CELL_MS_ERROR + 11)
#define CELL_MS_ERROR_NOFREESTREAMS    (CELL_MS_ERROR + 12)
#define CELL_MS_ERROR_SURROUNDNOTINIT  (CELL_MS_ERROR + 13)
#define CELL_MS_ERROR_INVALID_CHANNEL  (CELL_MS_ERROR + 14)
#define CELL_MS_ERROR_INVALID_TYPE     (CELL_MS_ERROR + 15)
#define CELL_MS_ERROR_AUDIO_CONFIGURE  (CELL_MS_ERROR + 16)
#define CELL_MS_ERROR_AUDIO_GETSTATE   (CELL_MS_ERROR + 17)

/* ---- platform SDK constant values (the 2026-12-16 sweep) ----------
 * The values the platform SDK reports for these names; they match the
 * library's own constants where the tree already carries one. */

/* MultiStream FX (compressor, filter, vocoder, slot mask) */
#define CELL_MSFX_COMPRESSOR_CHAN_VOLUMES_AVERAGE 0
#define CELL_MSFX_COMPRESSOR_CHAN_VOLUMES_MAX 2
#define CELL_MSFX_COMPRESSOR_PEAK_MODE 1
#define CELL_MSFX_COMPRESSOR_RMS_MODE 0
#define CELL_MSFX_IR_BUFFER_SIZE 0x1000
#define CELL_MSFX_ROOM1_LATE_LEFT 0
#define CELL_MSFX_ROOM1_LATE_RIGHT 1
#define CELL_MSFX_ROOM1_LEFT 0
#define CELL_MSFX_ROOM1_RIGHT 1
#define CELL_MSFX_ROOM2_LEFT 2
#define CELL_MSFX_ROOM2_RIGHT 3
#define CELL_MSFX_ROOM3_LEFT 4
#define CELL_MSFX_ROOM3_RIGHT 5
#define CELL_MSFX_SLOTMASK_MODE_2_1 3
#define CELL_MSFX_SLOTMASK_MODE_4_0 4
#define CELL_MSFX_SLOTMASK_MODE_5_0 5
#define CELL_MSFX_SLOTMASK_MODE_5_1 6
#define CELL_MSFX_SLOTMASK_MODE_6_0 7
#define CELL_MSFX_SLOTMASK_MODE_7_0 8
#define CELL_MSFX_SLOTMASK_MODE_7_1 9
#define CELL_MSFX_SLOTMASK_MODE_MONO 1
#define CELL_MSFX_SLOTMASK_MODE_STEREO 2
#define CELL_MSFX_VOCODER_BANDS 64
#define CELL_MSFX_VOCODER_BYPASS_OFF 0
#define CELL_MSFX_VOCODER_BYPASS_ON 1

/* system, EQ, time-domain and envelope values */
#define CELL_MS_ALLOC_PAGE 0xffffffff
#define CELL_MS_DISABLE_SPU_PRINTF_SERVER 8
#define CELL_MS_DSPALLSLOTS 0xffffffff
#define CELL_MS_DSP_PAGESIZE 0x3000
#define CELL_MS_ENVELOPE_OFF 0
#define CELL_MS_ENVELOPE_ON 1
#define CELL_MS_EQDISABLED 0
#define CELL_MS_EQENABLED 1
#define CELL_MS_EXTERNAL_BUFFERS 4
#define CELL_MS_FORCE_OPENAL_PPU 256
#define CELL_MS_FREQDOMAIN 1
#define CELL_MS_SEPARATE_VOLUMES_PER_ROUTE 128
#define CELL_MS_SEPERATE_VOLUMES_PER_ROUTE 128
#define CELL_MS_TIMEDOMAIN 0
#define CELL_MS_USE_SMOOTH_ENVELOPE 0x1000
#define CELL_MS_VERSION 2

/* equaliser curve types */
#define CELL_MS_EQ_CUBIC 2
#define CELL_MS_EQ_CURVE 1
#define CELL_MS_EQ_LINE 0

/* Sulpha 3D audio scene values */
#define CELL_MS_SULPHA_BOX 1
#define CELL_MS_SULPHA_DECI3_CONNECTED 3
#define CELL_MS_SULPHA_ENABLED_INACTIVE 1
#define CELL_MS_SULPHA_FILE_CONNECTED 2
#define CELL_MS_SULPHA_NAMED_TYPE_DSP 0
#define CELL_MS_SULPHA_NAMED_TYPE_STREAM 1
#define CELL_MS_SULPHA_NAMED_TYPE_SUB 2
#define CELL_MS_SULPHA_NOT_ENABLED 0
#define CELL_MS_SULPHA_SPHERE 3
#define CELL_MS_SULPHA_WIREFRAME_BOX 0
#define CELL_MS_SULPHA_WIREFRAME_SPHERE 2

/* surround sound configuration values */
#define CELL_MS_SURROUND_ACTIVE_OFF 0xfffffffe
#define CELL_MS_SURROUND_ACTIVE_STREAM 0xffffffff
#define CELL_MS_SURROUND_CONE_INNER_ANGLE 0x1001
#define CELL_MS_SURROUND_CONE_OUTER_ANGLE 0x1002
#define CELL_MS_SURROUND_CONE_OUTER_GAIN 0x1022
#define CELL_MS_SURROUND_CONFIG_SPEAKERS_30_110 16
#define CELL_MS_SURROUND_CONFIG_SPEAKERS_45_135 8
#define CELL_MS_SURROUND_DIRECTION 0x1005
#define CELL_MS_SURROUND_DISTANCE_MODEL 0xd000
#define CELL_MS_SURROUND_DOPPLER_FACTOR 0xc000
#define CELL_MS_SURROUND_DOPPLER_VELOCITY 0xc001
#define CELL_MS_SURROUND_EXPONENT_DISTANCE 0xd005
#define CELL_MS_SURROUND_EXPONENT_DISTANCE_CLAMPED 0xd006
#define CELL_MS_SURROUND_FALSE 0
#define CELL_MS_SURROUND_GAIN 0x100a
#define CELL_MS_SURROUND_GLOBAL 0x80000
#define CELL_MS_SURROUND_INVERSE_DISTANCE 0xd001
#define CELL_MS_SURROUND_INVERSE_DISTANCE_CLAMPED 0xd002
#define CELL_MS_SURROUND_LINEAR_DISTANCE 0xd003
#define CELL_MS_SURROUND_LINEAR_DISTANCE_CLAMPED 0xd004
#define CELL_MS_SURROUND_MAX_DISTANCE 0x1023
#define CELL_MS_SURROUND_MAX_GAIN 0x100e
#define CELL_MS_SURROUND_MIN_GAIN 0x100d
#define CELL_MS_SURROUND_NONE 0
#define CELL_MS_SURROUND_ORIENTATION 0x100f
#define CELL_MS_SURROUND_OUTPUT_0_1 1
#define CELL_MS_SURROUND_OUTPUT_4_0 4
#define CELL_MS_SURROUND_OUTPUT_4_1 5
#define CELL_MS_SURROUND_OUTPUT_5_0 6
#define CELL_MS_SURROUND_OUTPUT_5_1 7
#define CELL_MS_SURROUND_OUTPUT_FC 2
#define CELL_MS_SURROUND_OUTPUT_FLFR_RLRR 4
#define CELL_MS_SURROUND_OUTPUT_LFE 1
#define CELL_MS_SURROUND_PITCH 0x1003
#define CELL_MS_SURROUND_POSITION 0x1004
#define CELL_MS_SURROUND_REFERENCE_DISTANCE 0x1020
#define CELL_MS_SURROUND_ROLLOFF_FACTOR 0x1021
#define CELL_MS_SURROUND_SOURCE_RELATIVE 514
#define CELL_MS_SURROUND_SPEED_OF_SOUND 0xc003
#define CELL_MS_SURROUND_TRUE 1
#define CELL_MS_SURROUND_USER_ROLLOFF_CURVE 0xdfff
#define CELL_MS_SURROUND_VELOCITY 0x1006

/* time-domain-only sizes */
#define CELL_MS_TD_ONLY_128 16
#define CELL_MS_TD_ONLY_256 32
#define CELL_MS_TD_ONLY_512 64

/* ---- enumerations ------------------------------------------------------ */

typedef enum { CELL_MS_NOTBYPASSED = 0, CELL_MS_BYPASSED = 1 } CELL_MS_BYPASS;
typedef enum { CELL_MS_NOTPAUSED = 0, CELL_MS_PAUSED = 1 } CELL_MS_PAUSE;
typedef enum {
	CELL_MS_WET_STREAM = 0,
	CELL_MS_CHANNEL_0 = 0, CELL_MS_CHANNEL_1 = 1, CELL_MS_CHANNEL_2 = 2, CELL_MS_CHANNEL_3 = 3,
	CELL_MS_CHANNEL_4 = 4, CELL_MS_CHANNEL_5 = 5, CELL_MS_CHANNEL_6 = 6, CELL_MS_CHANNEL_7 = 7
} CELL_MS_CHANNELS;
typedef enum { CELL_MS_INMASK = 0, CELL_MS_OUTMASK = 1 } CELL_MS_DSPMASKS;
typedef enum {
	CELL_MS_DSP_SLOT_0 = 0, CELL_MS_DSP_SLOT_1 = 1, CELL_MS_DSP_SLOT_2 = 2, CELL_MS_DSP_SLOT_3 = 3,
	CELL_MS_DSP_SLOT_4 = 4, CELL_MS_DSP_SLOT_5 = 5, CELL_MS_DSP_SLOT_6 = 6, CELL_MS_DSP_SLOT_7 = 7
} CELL_MS_DSPSLOTS;
typedef enum { CELL_MS_DRY = 0, CELL_MS_WET = 1, CELL_MS_WET_AND_DRY = 2 } CELL_MS_PATH;
typedef enum {
	CELL_MS_ROUTE_OFF = 0, CELL_MS_ROUTE_ON = 1, CELL_MS_ROUTE_ALL_OFF = 2, CELL_MS_ROUTE_VOLUME_ONLY = 3
} CELL_MS_ROUTES;
typedef enum {
	CELL_MS_SPEAKER_FL = 0, CELL_MS_SPEAKER_FR = 1, CELL_MS_SPEAKER_FC = 2, CELL_MS_SPEAKER_LFE = 3,
	CELL_MS_SPEAKER_RL = 4, CELL_MS_SPEAKER_RR = 5, CELL_MS_SPEAKER_EL = 6, CELL_MS_SPEAKER_ER = 7
} CELL_MS_SPEAKERS;

/* ---- records ------------------------------------------------------------ */

/* Sizing and start-up (cellMSSystemGetNeededMemorySize / cellMSSystemInit*). */
typedef struct {
	int channelCount;   /* streams, 1..CELL_MS_MAX_STREAMS */
	int subCount;       /* sub-buses */
	int dspPageCount;   /* DSP effect pages */
	int flags;          /* CELL_MS_*_FLAG */
} CellMSSystemConfig;

/* One stream's source: two buffers played alternately (double buffering). */
typedef struct {
	int SubBusGroup;              /* the sub-bus the stream feeds */
	void *FirstBuffer;
	unsigned int FirstBufferSize; /* bytes */
	void *SecondBuffer;
	unsigned int SecondBufferSize;
	int Pitch;
	int numChannels;
	int initialOffset;
	int inputType;
	int flags;
} CellMSInfo;

/* Data request / event callback: the stream, its user data, the event, and
 * the buffer to refill with its size in bytes. */
typedef void (*CELL_MS_CALLBACK_FUNC)(int streamNumber, void *userData, int callbackType,
                                      void *readBuffer, int readSize);

/* ---- system --------------------------------------------------------------- */

int cellMSSystemGetNeededMemorySize(const CellMSSystemConfig *systemConfig);
int cellMSSystemInitSPURS(const void *systemMemory, const CellMSSystemConfig *systemConfig,
                          const CellSpurs *spurs, const uint8_t *priorities);
int cellMSSystemInitSPUThread(const void *systemMemory, const CellMSSystemConfig *systemConfig,
                              const int priority);
void *cellMSSystemClose(void);
int cellMSSystemConfigureSysUtil(void);
int cellMSSystemConfigureSysUtilEx(unsigned int flags);
int cellMSSystemConfigureLibAudio(CellAudioPortParam *audioParam, CellAudioPortConfig *portConfig);
float *cellMSSystemSignalSPU(void);
void cellMSSystemGenerateCallbacks(void);
char *cellMSSystemGetCallbacksNeeded(void);
void cellMSSystemFreeCallbacksNeeded(void);
void cellMSSystemSetGlobalCallbackFunc(const CELL_MS_CALLBACK_FUNC func);
void cellMSSystemSetGlobalCallbackData(void *data);
void cellMSSystemGetInfo(int *freeStreams, int *usedStreams);
int cellMSSystemGetLastError(void);
void cellMSSystemSetPause(const CELL_MS_PAUSE pause);
CELL_MS_PAUSE cellMSSystemGetPause(void);

/* ---- streams -------------------------------------------------------------- */

int cellMSStreamOpen(void);
void cellMSStreamClose(const int streamNo);
int cellMSStreamSetInfo(const int streamNo, const CellMSInfo *info);
int cellMSStreamGetInfo(const int streamNo, CellMSInfo *info);
void cellMSStreamSetFirstRead(const int streamNo, const void *addr, const int size);
void cellMSStreamSetSecondRead(const int streamNo, const void *addr, const int size);
/* As SetFirstRead / SetSecondRead, also giving a number of samples to skip at the
 * start of the buffer: used by compressed input (decoder lead-in); PCM input
 * plays the buffer unchanged. */
void cellMSStreamSetFirstReadSkip(const int streamNo, const void *addr, const int size, const int sampleSkip,
                                  const int reserved);
void cellMSStreamSetSecondReadSkip(const int streamNo, const void *addr, const int size, const int sampleSkip,
                                   const int reserved);
void cellMSStreamSetCallbackFunc(const int streamNo, const CELL_MS_CALLBACK_FUNC func);
void cellMSStreamSetCallbackData(const int streamNo, const void *data);
void *cellMSStreamGetCallbackFunc(const int streamNo);
void *cellMSStreamGetCallbackData(const int streamNo);
void cellMSStreamPlay(const int streamNo);
/* Change the input rate in Hz (48000 = the output rate).  Up to 4 x 48000; 0 or a
 * higher rate holds the stream where it is (it stays playing); a negative rate is
 * stored as 0. */
void cellMSStreamSetPitch(const int streamNo, const int pitch);
int cellMSStreamGetStatus(const int streamNo);
void cellMSStreamGetCurrentPlayPos(const int streamNo, int *currentOffset, int *bufferAddr);

/* ---- per-stream bus routing (batch 2) ---------------------------------------
 * With CELL_MS_ROUTABLE_STREAMS_FLAG a stream may feed several buses, each with
 * its own dry and wet gain (SetRouting sets both, Dry/Wet one each; GetRouting
 * reads the dry gain; the mask has bit n set while there is a dry route to bus
 * n).  Without the flag a stream feeds one bus, chosen with SetSub.  Calls of
 * the other mode, and the 8-channel forms, fail with CELL_MS_ERROR_BADMODE; an
 * invalid stream or bus fails with CELL_MS_ERROR_INVAL.  Gains are stored as
 * given.  After SetInfo a stream has gain 1 on its own SubBusGroup. */
int cellMSStreamSetRouting(const int streamNo, const int busNo, float subGain);
int cellMSStreamSetRoutingDry(const int streamNo, const int busNo, float drySubGain);
int cellMSStreamSetRoutingWet(const int streamNo, const int busNo, float wetSubGain);
int cellMSStreamSetRouting8(const int streamNo, const int busNo, float *drySubGain);
int cellMSStreamSetRoutingDry8(const int streamNo, const int busNo, float *drySubGain);
int cellMSStreamSetRoutingWet8(const int streamNo, const int busNo, float *wetSubGain);
void cellMSStreamClearRouting(int streamNum, CELL_MS_PATH path);
float cellMSStreamGetRouting(const int streamNo, const int busNo);
int cellMSStreamGetRoutingMask(const int streamNo);
int cellMSStreamGetRoutingWetDry(const int streamNo, const int busNo, float *dryGain, float *wetGain);
void cellMSStreamSetWetInGains(int chNo, const float *ptr);
int cellMSStreamSetSub(const int streamNo, const int busNo);

/* ---- core: volumes, routing, masks ---------------------------------------- */

int cellMSCoreInit(int chNo);
void cellMSCoreStop(int chNo, const int flag);
int cellMSCoreRoutingInit(int typeBitMask);
int cellMSCoreSetVolume1(int chNo, const CELL_MS_PATH type, const CELL_MS_SPEAKERS speakerNo,
                         const CELL_MS_CHANNELS channelNo, const float volume);
float cellMSCoreGetVolume1(int chNo, const CELL_MS_PATH type, const CELL_MS_SPEAKERS speakerNo,
                           const CELL_MS_CHANNELS channelNo);
int cellMSCoreSetVolume8(int chNo, const CELL_MS_PATH type, const CELL_MS_CHANNELS channelNo,
                         const float *volumes);
float *cellMSCoreGetVolume8(int chNo, const CELL_MS_PATH type, const CELL_MS_CHANNELS channelNo);
int cellMSCoreSetVolume64(int chNo, const CELL_MS_PATH type, const float *volumes);
float *cellMSCoreGetVolume64(int chNo, const CELL_MS_PATH type);
int cellMSCoreSetRouting(int busNo, int destBus, const CELL_MS_PATH type, const CELL_MS_ROUTES onOff,
                         const float dryVolume, float wetVolume);
int cellMSCoreGetRouting(int busNo, int destBus, int *dryStatus, int *wetStatus, float *dryVolume,
                         float *wetVolume);
int cellMSCoreSetRouting8(int busNo, int destBus, const CELL_MS_PATH type, const CELL_MS_ROUTES onOff,
                          const float *dryVolumes, const float *wetVolumes);
int cellMSCoreGetRouting8(int busNo, int destBus, int *dryStatus, int *wetStatus, float *dryVolumes,
                          float *wetVolumes);
void cellMSCoreSetBypass(int chNo, const CELL_MS_PATH type, const CELL_MS_BYPASS bypass);
CELL_MS_BYPASS cellMSCoreGetBypass(int chNo, const CELL_MS_PATH type);

/* Priority banks.  A stream's level ranks it in its bank (lower = more
 * important; CELL_MS_PRIORITY_OFF = not ranked).  While a bank has more playing
 * ranked streams than its limit, only streams at or below its threshold may
 * play, the most important `limit` of them; the rest are muted
 * (CELL_MS_STREAM_PRIORITY_MUTE) but keep advancing. */
typedef enum CELL_MS_PRIORITY_BANKS {
	CELL_MS_PRIORITY_BANK_0 = 0, CELL_MS_PRIORITY_BANK_1, CELL_MS_PRIORITY_BANK_2, CELL_MS_PRIORITY_BANK_3,
	CELL_MS_PRIORITY_BANK_4, CELL_MS_PRIORITY_BANK_5, CELL_MS_PRIORITY_BANK_6, CELL_MS_PRIORITY_BANK_7,
	CELL_MS_PRIORITY_BANK_8, CELL_MS_PRIORITY_BANK_9, CELL_MS_PRIORITY_BANK_10, CELL_MS_PRIORITY_BANK_11,
	CELL_MS_PRIORITY_BANK_12, CELL_MS_PRIORITY_BANK_13, CELL_MS_PRIORITY_BANK_14, CELL_MS_PRIORITY_BANK_15,
	CELL_MS_PRIORITY_BANK_16, CELL_MS_PRIORITY_BANK_17, CELL_MS_PRIORITY_BANK_18, CELL_MS_PRIORITY_BANK_19,
	CELL_MS_PRIORITY_BANK_20, CELL_MS_PRIORITY_BANK_21, CELL_MS_PRIORITY_BANK_22, CELL_MS_PRIORITY_BANK_23,
	CELL_MS_PRIORITY_BANK_24, CELL_MS_PRIORITY_BANK_25, CELL_MS_PRIORITY_BANK_26, CELL_MS_PRIORITY_BANK_27,
	CELL_MS_PRIORITY_BANK_28, CELL_MS_PRIORITY_BANK_29, CELL_MS_PRIORITY_BANK_30, CELL_MS_PRIORITY_BANK_31
} CELL_MS_PRIORITY_BANKS;
int cellMSStreamSetPriorityLevel(int ch, float priorityLevel);
int cellMSStreamSetPriorityBank(int ch, const CELL_MS_PRIORITY_BANKS priorityBank);
int cellMSStreamSetPriorityBankThreshold(const CELL_MS_PRIORITY_BANKS priorityBank, float threshold);
int cellMSStreamSetPriorityBankMaxLimit(const CELL_MS_PRIORITY_BANKS priorityBank, int limit);
int cellMSStreamGetPriorityBank(int ch);
float cellMSStreamGetPriorityLevel(int ch);
float cellMSStreamGetPriorityBankThreshold(const CELL_MS_PRIORITY_BANKS priorityBank);
int cellMSStreamGetPriorityBankMaxLimit(const CELL_MS_PRIORITY_BANKS priorityBank);

/* Envelopes: evaluated every 128 output frames from the time the stream has
 * played.  Bypassed, the envelope keeps advancing but leaves the sound alone. */
int cellMSEnvSetup(const int streamNo, CellMSEnvelope *env);
void cellMSStreamSetEnvBypass(const int streamNo, const CELL_MS_BYPASS Switch);
CELL_MS_BYPASS cellMSStreamGetEnvBypass(const int streamNo);
float cellMSStreamGetCurrentEnv(const int streamNo);
void cellMSCoreSetPause(int chNo, const CELL_MS_PAUSE pause);
CELL_MS_PAUSE cellMSCoreGetPause(int chNo);
void cellMSCoreSetMask(int chNo, const CELL_MS_DSPMASKS dspMask, const CELL_MS_DSPSLOTS dspSlot,
                       const int maskSlot, const char bitMask);
int cellMSCoreGetMask(int chNo, const CELL_MS_DSPMASKS dspMask, const CELL_MS_DSPSLOTS dspSlot,
                      const int maskSlot);
void cellMSCoreSetMasks(int chNo, const CELL_MS_DSPMASKS dspMask, const CELL_MS_DSPSLOTS dspSlot,
                        const char *bitMasks);
char *cellMSCoreGetMasks(int chNo, const CELL_MS_DSPMASKS dspMask, const CELL_MS_DSPSLOTS dspSlot);

/* Effects: SPU programs (ELF32, position-independent) in pages of CELL_MS_DSP_PAGESIZE bytes,
 * CellMSSystemConfig.dspPageCount of them.  A load returns the handle, or -1 with the error set;
 * `handle` CELL_MS_ALLOC_DSPHANDLE and `page` CELL_MS_ALLOC_PAGE let the library choose. */
typedef struct CellMSDSP {
	int memoryUsed, memoryAvail;   /* of the page, in bytes */
	int handle, page;
} CellMSDSP;
int cellMSDSPLoadDSPFromMemory(const void *DSPEffect, CellMSDSP *user, const int handle, const int page);
int cellMSDSPResetPage(const int pageNum);
/* The eight slots of a stream or a bus run in number order; CELL_MS_DSPOFF empties one.
 * The parameter block of a slot is 248 bytes. */
void cellMSCoreSetDSP(int chNo, const CELL_MS_DSPSLOTS slot, const int dspHandle);
void cellMSCoreBypassDSP(int chNo, const CELL_MS_DSPSLOTS slot, const CELL_MS_BYPASS bypass);
int cellMSCoreGetDSPHandle(int chNo, const CELL_MS_DSPSLOTS slot);
void *cellMSCoreGetDSPParamAddr(int chNo, const CELL_MS_DSPSLOTS slot);
void cellMSCoreSetWetInGain(int chNo, const float inGain);
float cellMSCoreGetWetInGain(int chNo);

/* Sulpha, a PC program that shows the sound system of a running title.  This
 * library has no link to it: the calls keep the status, IDs and limits that a
 * title can observe, the debug link never connects, and cellMSSulphaFileConnect
 * fails with CELL_MS_ERROR_RESOURCEUNAVAIL.  cellMSSulphaInit needs at least
 * 1 MB; the memory belongs to the library until cellMSSulphaShutdown. */
typedef struct CellMSSulphaConfiguration {
	char sendSubData[32][2][8];
	char sendStreamData[512];
	char compressBusToADPCM;
	char sendDebugInformation;
	int namedObjects;
} CellMSSulphaConfiguration;

typedef struct CellMSSulpha3dObjectRGBA {
	unsigned char red, green, blue, alpha;
} CellMSSulpha3dObjectRGBA;

typedef struct CellMSSulpha3dObjectPosition {
	float x, y, z;
} CellMSSulpha3dObjectPosition;

typedef struct CellMSSulpha3dObjectDimensions {
	float width, height, depth;
} CellMSSulpha3dObjectDimensions;

typedef struct CellMSSulpha3dObject {
	int type;                             /* CELL_MS_SULPHA_BOX, ... */
	CellMSSulpha3dObjectPosition position;
	CellMSSulpha3dObjectDimensions dimension;
	CellMSSulpha3dObjectRGBA colour;
} CellMSSulpha3dObject;

int cellMSSulphaInit(void *memoryAddr, int memorySize, int namedObjects);
void cellMSSulphaShutdown(void);
int cellMSSulphaGetStatus(void);
int cellMSSulphaDECI3Start(void);
int cellMSSulphaFileConnect(const char *fileName, const CellMSSulphaConfiguration *configuration);
int cellMSSulphaFileDisconnect(void);
int cellMSSulphaSetDefaultConfig(CellMSSulphaConfiguration *config);
int cellMSSulphaNameObject(int type, int location, const char *Name);
int cellMSSulphaNameStaticSample(void *location, int size, const char *Name);
int cellMSSulphaClearName(int ID);
int cellMSSulphaAddComment(const char *str);
int cellMSSulphaAdd3dShape(CellMSSulpha3dObject *object);
void cellMSSulphaDelete3dShape(int id);

/* Ready-made effects.  Each is an SPU program, installed as
 * ppu/lib/pic/multistream/mstream_dsp_<name>.pic and as an object <name>.ppu.o to link, with the
 * symbols _binary_mstream_dsp_<name>_pic_start, _end and _size.  Load one with
 * cellMSDSPLoadDSPFromMemory, put it into a slot with cellMSCoreSetDSP, then set it up through the
 * slot's parameters (cellMSCoreGetDSPParamAddr), which is the first argument below.  Where a call
 * takes memory, it belongs to the effect until the slot is empty: 16-byte aligned, of the size the
 * GetNeededMemorySize call gives.  `slot` is a channel, 0 to 7 (the set calls take -1 for all of
 * them), and a channel count is 1 to 8; a stream's effect uses channel 0.  All but the compressor,
 * multi_compressor and the graphic equaliser work on samples: cellMSCoreRoutingInit must name the bus.  Guide: docs/sdk/libmstream.md. */
typedef enum CELL_MSFX_FILTERMODE {
	CELL_MSFX_FILTERMODE_OFF,
	CELL_MSFX_FILTERMODE_LOWPASS_RESONANT,             /* frequency, resonance */
	CELL_MSFX_FILTERMODE_HIGHPASS_RESONANT,            /* frequency, resonance */
	CELL_MSFX_FILTERMODE_BANDPASS_PEAK,                /* frequency, gain at the peak */
	CELL_MSFX_FILTERMODE_BANDPASS_ZERO,                /* frequency, resonance; 0 dB at the peak */
	CELL_MSFX_FILTERMODE_NOTCH,                        /* frequency, resonance */
	CELL_MSFX_FILTERMODE_PEAK,                         /* frequency, resonance, gain */
	CELL_MSFX_FILTERMODE_HIGHSHELF,                    /* frequency, gain */
	CELL_MSFX_FILTERMODE_LOWSHELF,                     /* frequency, gain */
	CELL_MSFX_FILTERMODE_LOWPASS_ONEPOLE,              /* frequency */
	CELL_MSFX_FILTERMODE_HIGHPASS_ONEPOLE,             /* frequency */
	CELL_MSFX_FILTERMODE_ALLPASS,                      /* frequency, resonance */
	CELL_MSFX_FILTERMODE_LOWPASS_RESONANT_NORMALIZED,  /* as LOWPASS_RESONANT, quieter from resonance 0.7 up */
	CELL_MSFX_FILTERMODE_LFE_6_POLE,                   /* for the parametric equaliser only */
	CELL_MSFX_FILTERMODE_LFE_8_POLE
} CELL_MSFX_FILTERMODE;

typedef struct CellMSFXFilter {
	CELL_MSFX_FILTERMODE FilterMode;
	float fFrequency;                     /* Hz */
	float fResonance;                     /* Q */
	float fGain;                          /* dB */
} CellMSFXFilter;
int cellMSFXFilterInit(void *paramList, void *pFilterMemBlock, const CellMSFXFilter *pSettings);   /* all 8 channels */
int cellMSFXFilterSet(void *paramList, const CellMSFXFilter *pSettings, int slot);
int cellMSFXFilterGet(void *addr, CellMSFXFilter *pSettings, int slot);
int cellMSFXFilterGetNeededMemorySize(const int maxChannel);

/* Four filters in a row for each channel.  SetLFE puts a steep low-pass for a bass speaker, with a fixed
 * corner near 120 Hz, in the place of a channel's four filters.  These set calls take no -1. */
typedef struct CellMSFXParaEQ {
	CellMSFXFilter Filters[4];
} CellMSFXParaEQ;
int cellMSFXParaEQInit(void *paramList, void *pParaEQMemBlock, const CellMSFXParaEQ *pSettings, const int numActiveChannels);
int cellMSFXParaEQSet(void *paramList, const CellMSFXParaEQ *pSettings, int slot);
int cellMSFXParaEQSetLFE(void *paramList, const int slot, const CELL_MSFX_FILTERMODE nLFE_Mode);
int cellMSFXParaEQGetNeededMemorySize(const int maxChannel);

/* A gain for each of the 512 bands of 46.875 Hz, 1.0 leaves it unchanged: works on frequencies.  `buffer`
 * holds the 512 gains, 16-byte aligned; it is read for every block, so the gains may change at any time.
 * Init gives all channels the same one.  cellMSEQGet512Points can fill it from a curve. */
int cellMSFXEQInit(void *addr, float *buffer);
int cellMSFXEQSet(void *addr, float *buffer, int slot);
float *cellMSFXEQGet(void *addr, int slot);

/* Measures the sound, which passes unchanged.  One record for each channel, 16-byte aligned; a frame is 512
 * samples.  The application may change the threshold, and set the largest values back to 0, at any time. */
typedef struct CellMSFXMeter {
	float fThresholdLinear;               /* 1.0 is full level */
	float fPeakLinearLastFrame;
	float fRMSLinearLastFrame;
	int nSampsOverThresholdFrame;
	float fAverageRMS;                    /* follows the RMS of the frames, in about 0.2 s */
	float fMaxPeakLinear;                 /* the largest since the start */
	float fMaxRMSLinear;
	int nMaxSampsOverThreshold;
} CellMSFXMeter;
int cellMSFXMeterInit(void *pParamAddrSlot1, const int nChans, const float fThreshold, CellMSFXMeter *pOutputArray);

/* level = the size of a sample; shaped = level * fA - level * level * fB, at most fLimit, and 0 where it
 * is below fGate; out = shaped * fWetGain + in * fDryGain, between -1 and 1. */
typedef struct CellMSFXDistortion {
	float fA, fB, fLimit, fGate, fWetGain, fDryGain;
} CellMSFXDistortion;
int cellMSFXDistortionInit(void *addr, CellMSFXDistortion *data);
int cellMSFXDistortionSet(void *addr, CellMSFXDistortion *data);
int cellMSFXDistortionGet(void *addr, CellMSFXDistortion *data);

/* Four taps of a line of one second, 5.4 to 1000 ms.  A tap goes through its filter, then with
 * TapVolume to the output and with TapFeedback back into the line. */
typedef struct CellMSFXDelay {
	CellMSFXFilter InFilters[2];          /* one after the other, before the line */
	CellMSFXFilter TapFilters[4];
	float TapDelayMs[4];
	float TapVolume[4];
	float TapFeedback[4];
	float DryVolume;
	float InputVolume;
} CellMSFXDelay;
int cellMSFXDelayInit(void *paramList, void *pDelayMemBlock, const CellMSFXDelay *pParams, int numActiveDelayChannels);
int cellMSFXDelaySetParams(void *pDelayMemBlock, const CellMSFXDelay *pParams, int nSlot);
int cellMSFXDelayGetNeededMemorySize(int numDelays);

/* A room: separate early reflections, then a dense tail that dies away.  Hz settings are two-pole filters
 * before the room.  The settings from fRoomSize on go from 0 to 1; anything outside counts as the nearer end.
 * The memory is 16-byte aligned. */
typedef struct CellMSFXReverbParams {
	float fWetVolume, fDryVolume;
	float fPreDelayMs;                    /* 0 to 148 */
	float fLowPassHz, fHighPassHz;
	float fRoomSize;                      /* the tail is 60 dB down after 0.75 s (0), 1.4 s (0.5), 12.7 s (1) */
	float fDamping;                       /* the treble of the tail dies away sooner */
	float fDiffusion;                     /* a quieter tail */
	float fEarlyLate;                     /* 0: only the reflections, 1: only the tail */
	float fLeftRight;                     /* 0.5: the middle; the reflections of one side come up to 3 samples sooner */
	float fFrontBack;                     /* below 0.5: louder, the first reflections most */
} CellMSFXReverbParams;
int cellMSFXReverbInit(void *addr, void *pReverbMemBlock, const CellMSFXReverbParams *pParams, int numActiveReverbChannels);
int cellMSFXReverbSetParams(void *pReverbMemBlock, const CellMSFXReverbParams *pParams, int slot);
int cellMSFXReverbGetNeededMemorySize(int numReverbs);

/* Turns the bands firstBand to lastBand (0 to 511, 46.875 Hz each) down while they are loud.  It works
 * on frequencies and takes two slots with the same effect and the same record: the first one, set up
 * with InitCalc, measures; the second one, with InitApply, changes the sound.  They may be on different
 * streams or buses, so that one sound turns down another.  The record is 16-byte aligned and the settings
 * may change at any time.  Above `threshold` (dB) a rise of 1 dB becomes one of `ratio` dB: 0.25 is
 * 4 to 1, 0 a limiter.
 * The Init calls refuse bands other than 0 <= firstBand <= lastBand <= 511. */
typedef struct CellMSFXCompressorInfo {
	float AnalysisPower;                  /* written by the effect: the level, 1.0 is 0 dB */
	int firstBand, lastBand;
	float ratio;
	float threshold;
	float attack, release;                /* seconds; 0 is at once */
	float makeupGain;                     /* a factor for the bands, always there */
	float CompressorCur;                  /* written by the effect: the gain now */
	float multBy;                         /* written by the effect: CompressorCur * makeupGain */
	float softKnee;                       /* dB around the threshold where the ratio sets in slowly */
	int flags;                            /* CELL_MSFX_COMPRESSOR_*, for the calls with Multi; no difference for the others */
} CellMSFXCompressorInfo;
int cellMSFXCompressorInitCalc(void *addr, CellMSFXCompressorInfo *buffer);
int cellMSFXCompressorInitApply(void *addr, CellMSFXCompressorInfo *buffer);

/* The same for the channels of a bus, with one record for each channel (an array, 16-byte aligned) and one
 * gain for each channel.  The effect multi_compressor works on the bands; multi_compressor_TD on samples, all
 * of them, whatever the bands say.  Both take two slots: InitCalc measures each channel, InitApply changes the
 * sound.  A changed channel listens to the channels that were added to it, none at first (then only makeupGain
 * works); its own record has the settings.  nCalcChannel may be above nChannels of InitApply: the array must
 * have a record for it.  flags: ..._CHAN_VOLUMES_AVERAGE or ..._MAX of the levels of these channels, and, for
 * samples, ..._RMS_MODE or ..._PEAK_MODE in the records of InitCalc.
 * InitApply leaves CompressorCur: call InitCalc first or set it to 1, or the sound starts from silence. */
int cellMSFXMultiCompressorInitCalc(void *addr, CellMSFXCompressorInfo *pBuffers, const int nChannels);
int cellMSFXMultiCompressorInitApply(void *addr, CellMSFXCompressorInfo *pBuffers, const int nChannels);
int cellMSFXMultiCompressorApplyAddInput(void *addr, const int nApplyChannel, const int nCalcChannel);
int cellMSFXMultiCompressorApplyResetInputs(void *addr, const int nApplyChannel);   /* none again */

/* Auxiliary send and return: a part of the sound of any stream or bus goes to other buses as well, for one
 * reverb that many sounds share, for example.  The effect aux_send passes its sound on and adds it, times the
 * volume of each send, to a channel of a return.  The effect aux_return adds what has arrived to the sound of
 * its bus times ThruMix (1 at first).  Both memories are the application's, 16-byte aligned, and stay in use
 * as long as the effects play.  Where the return runs before the send, the sound comes one block later. */
typedef struct CellMSFXAuxSend {
	int nSendChannels;                    /* 1 to 8 */
	int nSendsPerChannel;
} CellMSFXAuxSend;
int cellMSFXAuxSendGetNeededMemorySize(const CellMSFXAuxSend *pInfo);
int cellMSFXAuxSendInit(void *paramList, void *pAuxSendMemory, const CellMSFXAuxSend *pInfo);   /* all sends are off */
int cellMSFXAuxSendSet(void *pAuxSendMemory, const int nSendChannel, const int nSendIndex, const void *pAuxReturnMemory, const int nReturnChannel, const float fVolume);   /* no return memory: off */
int cellMSFXAuxSendSetVolumes(void *pAuxSendMemory, const int nSendChannel, const float *pfVolumes, const int nVolumes);   /* nVolumes: nSendsPerChannel */
int cellMSFXAuxReturnGetNeededMemorySize(const int nReturnChannels);
int cellMSFXAuxReturnInit(void *paramList, void *pAuxReturnMemory, const int nReturnChannels, const int nCoreId);   /* nCoreId: the bus */
int cellMSFXAuxReturnSetThruMix(void *paramList, const int nReturnChan, const float fThruMix);

/* The sound times a sine of `hz` and `amplitude`, between -1 and 1. */
typedef struct CellMSFXRingMod {
	float fFrequency, fAmplitude;
} CellMSFXRingMod;
int cellMSFXRingModInit(void *addr, float hz, float amplitude);   /* all 8 channels */
int cellMSFXRingModSetFrequency(void *addr, float hz, int slot);
int cellMSFXRingModSetAmplitude(void *addr, float amplitude, int slot);
int cellMSFXRingModGetFrequency(void *addr, float *hz, int slot);
int cellMSFXRingModGetAmplitude(void *addr, float *amplitude, int slot);

/* in * fDrive, rounded off towards 1 from a third up, then times fGain. */
typedef struct CellMSFXSoftClipper {
	float fDrive, fGain;
} CellMSFXSoftClipper;
int cellMSFXSoftClipInit(void *paramList, const CellMSFXSoftClipper *pSettings, const int nChannels);
int cellMSFXSoftClipSet(void *paramList, const CellMSFXSoftClipper *pSettings, const int nSlot);

/* Equaliser curves.  Points are sorted by frequency (0 to 24000 Hz); y is the gain in
 * percent: 100 gives a band value of 1.0, which leaves the sound unchanged.  cellMSEQGet512Points writes one value for each band of 46.875 Hz
 * between the first and the last point and leaves the other bands as they are. */
typedef struct CellEQPoint {
	unsigned char Tag[8];
	float x;
	float y;
} CellEQPoint;

typedef struct CellEQSection {
	unsigned int curveSwitch;             /* CELL_MS_EQ_LINE, _CURVE or _CUBIC */
	unsigned int nPoints;
	CellEQPoint *xy;
} CellEQSection;

typedef struct CellEQMorphSection {
	float startVals[512];
	float endVals[512];
} CellEQMorphSection;

int cellMSEQGetFFTBand(float hz);
/* The equaliser of a stream: 512 band factors, 16-byte aligned.  The library keeps
 * the pointer, so the array must stay valid while the stream uses it. */
int cellMSCoreSetEQ(int chNo, const float *values);
float *cellMSCoreGetEQ(int chNo);
void cellMSCoreSetEQEnable(int chNo, int type, int enable);
int cellMSCoreGetEQEnable(int chNo, int type);
int cellMSEQSetPoint(CellEQSection *section, int index, float x, float y);
int cellMSEQOffsetPoint(CellEQSection *section, int index, float offX, float offY);
CellEQPoint *cellMSEQGetPoint(CellEQSection *section, int index);
int cellMSEQGetNumberOfPoints(CellEQSection *section);
int cellMSEQGet512Points(CellEQSection *section, float *values);
int cellMSEQInitMorphEQ(CellEQMorphSection *mSection, CellEQSection *start, CellEQSection *end);
int cellMSEQGet512PointsMorphed(CellEQMorphSection *mSection, float pos, float *values);
int cellMSEQSetTag(CellEQSection *section, unsigned char *tag, float x, float y);
int cellMSEQOffsetTag(CellEQSection *section, unsigned char *tag, float offX, float offY);

#ifdef __cplusplus
}
#endif

#endif /* PS3TC_CELL_MSTREAM_H */
