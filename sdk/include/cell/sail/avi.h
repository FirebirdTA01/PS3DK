/* cell/sail/avi.h — cellSail AVI stream support. Independent. */
#ifndef __PS3DK_CELL_SAIL_AVI_H__
#define __PS3DK_CELL_SAIL_AVI_H__
#include <stdint.h>
#include <stddef.h>
#include <cell/sail/common.h>
#ifdef __cplusplus
extern "C" {
#endif
#define CELL_SAIL_AVI_FCC_auds CELL_SAIL_4CC('a','u','d','s')
#define CELL_SAIL_AVI_FCC_vids CELL_SAIL_4CC('v','i','d','s')
#define CELL_SAIL_AVI_FCC_NULL 0
#define CELL_SAIL_AVI_FCC_DIV3         CELL_SAIL_4CC('D','I','V','3')
#define CELL_SAIL_AVI_FCC_DIV4         CELL_SAIL_4CC('D','I','V','4')
#define CELL_SAIL_AVI_FCC_DIVX         CELL_SAIL_4CC('D','I','V','X')
#define CELL_SAIL_AVI_FCC_DX50         CELL_SAIL_4CC('D','X','5','0')
#define CELL_SAIL_AVI_FCC_DXSB         CELL_SAIL_4CC('D','X','S','B')
#define CELL_SAIL_AVI_FCC_div3         CELL_SAIL_4CC('d','i','v','3')
#define CELL_SAIL_AVI_FCC_div4         CELL_SAIL_4CC('d','i','v','4')
#define CELL_SAIL_AVI_FCC_divx         CELL_SAIL_4CC('d','i','v','x')
#define CELL_SAIL_AVI_FCC_dx50         CELL_SAIL_4CC('d','x','5','0')
#define CELL_SAIL_AVI_FCC_dxsb         CELL_SAIL_4CC('d','x','s','b')

/* stream types, handlers and compression codes */
enum {
    CELL_SAIL_AVI_STREAM_ANY   = 0x00000000,
    CELL_SAIL_AVI_STREAM_AUDIO = 0x61756473,
    CELL_SAIL_AVI_STREAM_VIDEO = 0x76696473,
};
enum {
    CELL_SAIL_AVI_HANDLER_UNSPECIFIED = 0x00000000,
    CELL_SAIL_AVI_HANDLER_DIV3        = 0x44495633,
    CELL_SAIL_AVI_HANDLER_DIV4        = 0x44495634,
    CELL_SAIL_AVI_HANDLER_DIVX        = 0x44495658,
    CELL_SAIL_AVI_HANDLER_div3        = 0x64697633,
    CELL_SAIL_AVI_HANDLER_div4        = 0x64697634,
    CELL_SAIL_AVI_HANDLER_divx        = 0x64697678,
};
enum {
    CELL_SAIL_AVI_COMPRESSION_UNSPECIFIED = 0x00000000,
    CELL_SAIL_AVI_COMPRESSION_DIV3        = 0x44495633,
    CELL_SAIL_AVI_COMPRESSION_DIV4        = 0x44495634,
    CELL_SAIL_AVI_COMPRESSION_DIVX        = 0x44495658,
    CELL_SAIL_AVI_COMPRESSION_DX50        = 0x44583530,
    CELL_SAIL_AVI_COMPRESSION_DXSB        = 0x44585342,
    CELL_SAIL_AVI_COMPRESSION_div3        = 0x64697633,
    CELL_SAIL_AVI_COMPRESSION_div4        = 0x64697634,
    CELL_SAIL_AVI_COMPRESSION_divx        = 0x64697678,
    CELL_SAIL_AVI_COMPRESSION_dx50        = 0x64783530,
    CELL_SAIL_AVI_COMPRESSION_dxsb        = 0x64787362,
};
/* main header and stream header flags */
enum {
    CELL_SAIL_AVISF_DISABLED         = 0x00000001,
    CELL_SAIL_AVIF_HASINDEX          = 0x00000010,
    CELL_SAIL_AVIF_MUSTUSEINDEX      = 0x00000020,
    CELL_SAIL_AVIF_ISINTERLEAVED     = 0x00000100,
    CELL_SAIL_AVIF_TRUSTCKTYPE       = 0x00000800,
    CELL_SAIL_AVIF_WASCAPTUREFILE    = 0x00010000,
    CELL_SAIL_AVISF_VIDEO_PALCHANGES = 0x00010000,
    CELL_SAIL_AVIF_COPYRIGHTED       = 0x00020000,
};
/* wave formats and their extra fields */
enum {
    CELL_SAIL_WAVE_FORMAT_PCM         = 1,
    CELL_SAIL_WAVE_FORMAT_MPEG        = 80,
    CELL_SAIL_WAVE_FORMAT_MPEGLAYER3  = 85,
    CELL_SAIL_WAVE_FORMAT_AC3         = 8192,
    CELL_SAIL_WAVE_FORMAT_UNSPECIFIED = 65535,
};
enum {
    CELL_SAIL_ACM_MPEG_ID_MPEG1 = 16,
};
enum {
    CELL_SAIL_ACM_MPEG_LAYER1 = 1,
    CELL_SAIL_ACM_MPEG_LAYER2 = 2,
    CELL_SAIL_ACM_MPEG_LAYER3 = 4,
};
enum {
    CELL_SAIL_ACM_MPEG_STEREO        = 1,
    CELL_SAIL_ACM_MPEG_JOINTSTEREO   = 2,
    CELL_SAIL_ACM_MPEG_DUALCHANNEL   = 4,
    CELL_SAIL_ACM_MPEG_SINGLECHANNEL = 8,
};
enum {
    CELL_SAIL_ACM_MPEG_PRIVATEBIT    = 1,
    CELL_SAIL_ACM_MPEG_COPYRIGHT     = 2,
    CELL_SAIL_ACM_MPEG_ORIGINALHOME  = 4,
    CELL_SAIL_ACM_MPEG_PROTECTIONBIT = 8,
};
enum {
    CELL_SAIL_MPEGLAYER3_ID_UNKNOWN           = 0,
    CELL_SAIL_MPEGLAYER3_ID_MPEG              = 1,
    CELL_SAIL_MPEGLAYER3_ID_CONSTANTFRAMESIZE = 2,
};
enum {
    CELL_SAIL_MPEGLAYER3_FLAG_PADDING_ISO = 0,
    CELL_SAIL_MPEGLAYER3_FLAG_PADDING_ON  = 1,
    CELL_SAIL_MPEGLAYER3_FLAG_PADDING_OFF = 2,
};
typedef struct { uint64_t internalData[16]; } CellSailAviMovie;
typedef struct { uint64_t internalData[2]; } CellSailAviStream;
typedef struct { uint32_t maxBytesPerSec, flags, reserved0, streams, suggestedBufferSize, width, height, scale, rate, length, reserved1, reserved2; } CellSailAviMovieInfo;
typedef struct { uint32_t microSecPerFrame, maxBytesPerSec, paddingGranularity, flags, totalFrames, initialFrames, streams, suggestedBufferSize, width, height, reserved[4]; } CellSailAviMainHeader;
typedef struct CellSailAviStreamHeader {
    uint32_t fccType;
    uint32_t fccHandler;
    uint32_t flags;
    uint16_t priority;
    uint16_t language;
    uint32_t initialFrames;
    uint32_t scale;
    uint32_t rate;
    uint32_t start;
    uint32_t length;
    uint32_t suggestedBufferSize;
    uint32_t quality;
    uint32_t sampleSize;
    union {
        struct {
            uint16_t left;
            uint16_t top;
            uint16_t right;
            uint16_t bottom;
        } frame;
        struct {
            uint16_t left;
            uint16_t top;
            uint16_t right;
            uint16_t bottom;
        };
    };
} CellSailAviStreamHeader;
typedef struct CellSailAviExtendedHeader {
    uint32_t totalFrames;
} CellSailAviExtendedHeader;

/* What kind of stream to look for, or what a stream is. */
typedef struct CellSailAviMediaType {
    uint32_t fccType;              /* CELL_SAIL_AVI_STREAM_* */
    uint32_t fccHandler;           /* CELL_SAIL_AVI_HANDLER_* */
    union {
        struct {
            uint16_t formatTag;    /* CELL_SAIL_WAVE_FORMAT_* */
            uint16_t reserved;
            union {
                struct {
                    uint16_t headLayer;
                    uint16_t reserved;
                } mpeg;
            } u;
        } audio;
        struct {
            uint32_t compression;  /* CELL_SAIL_AVI_COMPRESSION_* */
            uint32_t reserved;
        } video;
        struct {
            uint32_t compression;
            uint32_t reserved;
        } any;
    } u;
} CellSailAviMediaType;

/* Stream format records, packed as in the file. */
typedef struct CellSailBitmapInfoHeader {
    uint32_t size;
    int32_t  width;
    int32_t  height;
    uint16_t planes;
    uint16_t bitCount;
    uint32_t compression;
    uint32_t sizeImage;
    int32_t  xPelsPerMeter;
    int32_t  yPelsPerMeter;
    uint32_t clrUsed;
    uint32_t clrImportant;
} __attribute__((packed)) CellSailBitmapInfoHeader;

typedef struct CellSailWaveFormatEx {
    uint16_t formatTag;
    uint16_t channels;
    uint32_t samplesPerSec;
    uint32_t avgBytesPerSec;
    uint16_t blockAlign;
    uint16_t bitsPerSample;
    uint16_t cbSize;
} __attribute__((packed)) CellSailWaveFormatEx;

typedef struct CellSailMpeg1WaveFormat {
    CellSailWaveFormatEx wfx;
    uint16_t headLayer;
    uint32_t headBitrate;
    uint16_t headMode;
    uint16_t headModeExt;
    uint16_t headEmphasis;
    uint16_t headFlags;
    uint32_t PTSLow;
    uint32_t PTSHigh;
} __attribute__((packed)) CellSailMpeg1WaveFormat;

typedef struct CellSailMpegLayer3WaveFormat {
    CellSailWaveFormatEx wfx;
    uint16_t ID;
    uint32_t flags;
    uint16_t blockSize;
    uint16_t framesPerBlock;
    uint16_t codecDelay;
} __attribute__((packed)) CellSailMpegLayer3WaveFormat;

int cellSailAviMovieGetMovieInfo(CellSailAviMovie *pSelf, CellSailAviMovieInfo *pInfo);
int cellSailAviMovieGetHeader(CellSailAviMovie *pSelf, CellSailAviMainHeader *pHeader,
                              CellSailAviExtendedHeader *pExtendedHeader);
int cellSailAviMovieGetStreamByIndex(CellSailAviMovie *pSelf, uint32_t index,
                                     CellSailAviStream *pStream);
int cellSailAviMovieGetStreamByTypeAndIndex(CellSailAviMovie *pSelf, CellSailAviMediaType *pType,
                                            uint32_t index, CellSailAviStream *pStream);
int cellSailAviStreamGetMediaType(CellSailAviStream *pSelf, CellSailAviMediaType *pType);
/* pFormat receives up to formatSize bytes of the stream's format record. */
int cellSailAviStreamGetHeader(CellSailAviStream *pSelf, CellSailAviStreamHeader *pHeader,
                               void *pFormat, size_t formatSize);
#ifdef __cplusplus
}
#endif
#endif
