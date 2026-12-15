/* cell/sail/profile.h — cellSail encoder profile configuration.
   Independent header. 4 entry points + inline helpers.
   size_t → uint32_t for caller-allocated struct fields. */
#ifndef __PS3DK_CELL_SAIL_PROFILE_H__
#define __PS3DK_CELL_SAIL_PROFILE_H__
#include <stdint.h>
#include <stddef.h>
#include <cell/sail/common.h>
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
/* encoder types */
enum { CELL_SAIL_ENCODER_AUDIO_UNSPECIFIED=-1, CELL_SAIL_ENCODER_VIDEO_UNSPECIFIED=-1, CELL_SAIL_ENCODER_AUDIO_M4AAC=0x01, CELL_SAIL_ENCODER_VIDEO_M4V=0x21, CELL_SAIL_ENCODER_VIDEO_AVC=0x22, CELL_SAIL_ENCODER_VIDEO_M4HD=0x24 };
/* M4V enc modes/presets */
enum { CELL_SAIL_M4V_ENC_MODE_UNSPECIFIED=-1, CELL_SAIL_M4V_ENC_MODE_NO_DELAY=0x101, CELL_SAIL_M4V_ENC_MODE_NO_DELAY_VBV_CONSTRAINT=0x102, CELL_SAIL_M4V_ENC_MODE_FAST=0x111, CELL_SAIL_M4V_ENC_MODE_FAST_VBV_CONSTRAINT=0x112, CELL_SAIL_M4V_ENC_MODE_LONG_DELAY=0x200 };
/* AVC enc modes/presets */
enum { CELL_SAIL_AVC_ENC_MODE_UNSPECIFIED=-1, CELL_SAIL_AVC_ENC_MODE_NO_DELAY=0x101, CELL_SAIL_AVC_ENC_MODE_NO_DELAY_HRD_CONSTRAINT=0x102, CELL_SAIL_AVC_ENC_MODE_NO_DELAY_CAVLC=0x111, CELL_SAIL_AVC_ENC_MODE_NO_DELAY_CAVLC_HRD_CONSTRAINT=0x112, CELL_SAIL_AVC_ENC_MODE_MIDDLE_DELAY=0x310, CELL_SAIL_AVC_ENC_MODE_LONG_DELAY=0x200 };
/* Encoder presets and extra parameters; flags of the stream parameters */
enum {
    CELL_SAIL_M4V_ENC_PRESET_UNSPECIFIED = -1,
    CELL_SAIL_M4V_ENC_PRESET_ASP_L3      = 0,
    CELL_SAIL_M4V_ENC_PRESET_ASP_L5      = 1,
    CELL_SAIL_M4V_ENC_PRESET_ASP_L5_W    = 2,
    CELL_SAIL_M4V_ENC_PRESET_ASP_L1      = 3,
    CELL_SAIL_M4V_ENC_PRESET_MP_L4       = 4,
    CELL_SAIL_M4V_ENC_PRESET_SP_L3       = 16,
    CELL_SAIL_M4V_ENC_PRESET_SP_L4a      = 17,
    CELL_SAIL_M4V_ENC_PRESET_SP_L5       = 18,
    CELL_SAIL_M4V_ENC_PRESET_SP_L2       = 19,
};
enum {
    CELL_SAIL_M4V_ENC_EX_PARAM_MAX_AU_SIZE = 32468,
    CELL_SAIL_M4V_ENC_EX_PARAM_VOS_HEADER  = 64001,
    CELL_SAIL_M4V_ENC_EX_PARAM_VOL_HEADER  = 64002,
    CELL_SAIL_M4V_ENC_EX_PARAM_GOP_HEADER  = 64003,
};
enum {
    CELL_SAIL_AVC_ENC_PRESET_UNSPECIFIED              = -1,
    CELL_SAIL_AVC_ENC_PRESET_L13_320x240_30P_768KBPS  = 1,
    CELL_SAIL_AVC_ENC_PRESET_L12_320x240_15P_384KBPS  = 5,
    CELL_SAIL_AVC_ENC_PRESET_L21_320x240_30P_768KBPS  = 7,
    CELL_SAIL_AVC_ENC_PRESET_L11_176x144_30P_128KBPS  = 49,
    CELL_SAIL_AVC_ENC_PRESET_L31_1280x720_30P_8MBPS   = 80,
    CELL_SAIL_AVC_ENC_PRESET_L30_640x480_30P_2MBPS    = 256,
    CELL_SAIL_AVC_ENC_PRESET_L40_1920x1088_30P_16MBPS = 512,
};
enum {
    CELL_SAIL_AVC_ENC_EX_PARAM_MAX_SLICE_NUM        = 1042,
    CELL_SAIL_AVC_ENC_EX_PARAM_MAX_LOAD_CONTROL     = 4741,
    CELL_SAIL_AVC_ENC_EX_PARAM_CONSTRAINT_SET0_FLAG = 7680,
    CELL_SAIL_AVC_ENC_EX_PARAM_CONSTRAINT_SET1_FLAG = 7681,
    CELL_SAIL_AVC_ENC_EX_PARAM_CONSTRAINT_SET2_FLAG = 7682,
    CELL_SAIL_AVC_ENC_EX_PARAM_IDR_PERIOD           = 14663,
    CELL_SAIL_AVC_ENC_EX_PARAM_DEFAULT_M            = 16003,
    CELL_SAIL_AVC_ENC_EX_PARAM_NAL_TRACE_BITRATE    = 42864,
    CELL_SAIL_AVC_ENC_EX_PARAM_MAX_NAL_CPB_SIZE     = 42865,
    CELL_SAIL_AVC_ENC_EX_PARAM_VCL_TRACE_BITRATE    = 42880,
    CELL_SAIL_AVC_ENC_EX_PARAM_MAX_VCL_CPB_SIZE     = 42881,
};
enum {
    CELL_SAIL_M4HD_ENC_PRESET_ASP = 1,
    CELL_SAIL_M4HD_ENC_PRESET_ACE = 2,
};
enum {
    CELL_SAIL_BS_AUDIO_FLAG_UNSPECIFIED = -1,
    CELL_SAIL_BS_VIDEO_FLAG_UNSPECIFIED = -1,
};
/* M4HD */
enum { CELL_SAIL_M4HD_ENC_MODE_UNSPECIFIED=-1 };

typedef struct { int index, value; } CellSailM4vEncExParam;
typedef struct { uint32_t thisSize; void *pReserved ATTRIBUTE_PRXPTR; CellSailM4vEncExParam *pExParams ATTRIBUTE_PRXPTR; uint32_t numExParams; } CellSailM4vEncConfiguration;
typedef struct { int index, value; } CellSailAvcEncExParam;
typedef struct { uint32_t thisSize; void *pReserved ATTRIBUTE_PRXPTR; CellSailAvcEncExParam *pExParams ATTRIBUTE_PRXPTR; unsigned numExParams; } CellSailAvcEncConfiguration;
typedef struct { uint32_t thisSize; int flags; uint32_t timeScale, majorBrand, compatibleBrandNum; uint32_t compatibleBrands[8]; uint32_t interleaveDuration; } CellSailMp4MovieParameter;
typedef struct { uint32_t thisSize, timeScale, interleaveDuration; } CellSailGeneralMovieParameter;
typedef struct { uint32_t thisSize; int heapSize; } CellSailStreamParameter;
typedef struct {
    uint32_t thisSize;
    int codecType, flags, reserved0, reserved1, maxBitrate, aveBitrate, sampleScale;
    int reserved2[3];
    CellSailAudioFormat format;
} CellSailBsAudioParameter;
typedef struct CellSailBsVideoParameter {
    uint32_t thisSize;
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
} CellSailBsVideoParameter;
typedef struct { uint64_t internalData[512]; } CellSailProfile;

int cellSailProfileSetStreamParameter(CellSailProfile*,CellSailStreamParameter*,void*);
int cellSailProfileSetEsAudioParameter(CellSailProfile*,unsigned,CellSailBsAudioParameter*,void*);
int cellSailProfileSetEsVideoParameter(CellSailProfile*,unsigned,CellSailBsVideoParameter*,void*);

static inline void cellSailM4vEncConfigurationSet(CellSailM4vEncConfiguration *c, CellSailM4vEncExParam *p, unsigned n) { c->thisSize=sizeof(*c); c->pReserved=NULL; c->pExParams=p; c->numExParams=n; }
static inline void cellSailAvcEncConfigurationSet(CellSailAvcEncConfiguration *c, CellSailAvcEncExParam *p, unsigned n) { c->thisSize=sizeof(*c); c->pReserved=NULL; c->pExParams=p; c->numExParams=n; }
#ifdef __cplusplus
}
#endif
#endif
