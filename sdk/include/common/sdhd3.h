/* common/sdhd3.h -- HD3/BD3 sound bank binary format definitions (libsnd3).
 *
 * All constants and struct layouts below are from the platform HD3/BD3
 * binary format documentation:
 *   - Common attribute  ('P3HD', attrSize 56, version 0x00010000)
 *   - VAG attribute     ('P3VA') and CellHd3VagParamCtx
 *   - Tone attribute    ('P3TN'), CellHd3ToneParamCtx, TONE_NOISE (0xffffffff)
 *   - Program attribute ('P3PG', 128 offsets) and CellHd3ProgramParamCtx
 * Unused index slots are padded with 0xffffffff.
 */
#ifndef __PS3DK_COMMON_SDHD3_H__
#define __PS3DK_COMMON_SDHD3_H__

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Attribute magic IDs (from the platform HD3/BD3 documentation). */
#define CELL_HD3_ID_COMMON_U32   0x50334844u /* 'P3HD' */
#define CELL_HD3_ID_PROGRAM_U32  0x50335047u /* 'P3PG' */
#define CELL_HD3_ID_TONE_U32     0x5033544eu /* 'P3TN' */
#define CELL_HD3_ID_VAG_U32      0x50335641u /* 'P3VA' */

/* Version and sentinel values (from the platform HD3/BD3 documentation). */
#define CELL_HD3_VERSION_1_0     0x00010000u
#define CELL_HD3_UNUSED_INDEX    0xffffffffu
#define TONE_NOISE               0xffffffffu
#define CELL_HD3_MAX_PROGRAMS    128u

/* Common attribute ('P3HD': 64 bytes total; attrSize == 56). */
typedef struct CellHd3CommonAttr {
    uint8_t  id[4];
    uint32_t attrSize;
    uint32_t version;
    uint32_t reserve1;
    uint32_t attr_offset[3]; /* [0]=program ('P3PG'), [1]=tone ('P3TN'), [2]=VAG ('P3VA') */
    uint32_t reserve2[9];
} CellHd3CommonAttr;

/* VAG parameter entry (16 bytes). */
typedef struct CellHd3VagParamCtx {
    uint32_t offset;         /* Byte offset of ADPCM waveform inside BD3 */
    uint32_t fs;             /* Sampling frequency (Hz) */
    uint32_t size;           /* Waveform byte length */
    uint32_t reserve;
} CellHd3VagParamCtx;

/* VAG attribute header ('P3VA': 32 bytes before vagParam[]). */
typedef struct CellHd3VagAttrHeader {
    uint8_t  id[4];
    uint32_t attrSize;
    uint32_t vagParam_size;  /* sizeof(CellHd3VagParamCtx) */
    uint32_t reserve1;
    uint32_t index_low;
    uint32_t index_high;
    uint32_t reserve2[2];
} CellHd3VagAttrHeader;

/* Tone parameter entry (104 bytes). */
typedef struct CellHd3ToneParamCtx {
    uint32_t vagParamCtxIndex; /* VAG index, or TONE_NOISE (0xffffffff) */
    uint32_t priority;         /* 0 (low) .. 127 (high) */
    uint32_t group;            /* 0 = disabled, 1..127 = mutual-exclusion group */
    uint32_t reserve1;
    uint32_t note_low;         /* 0 .. 127 */
    uint32_t note_high;        /* 0 .. 127 */
    uint32_t reserve2[2];
    int32_t  volume;           /* 0 .. 4096 */
    uint32_t panpot;           /* 0 (left) .. 64 (center) .. 127 (right) */
    uint32_t effectSwitch;     /* 0 = off, >0 = on */
    uint32_t reserve3;
    uint32_t centerNote;       /* 0 .. 127 */
    int32_t  centerDetune;     /* -99 .. 99 cents */
    int32_t  detune;           /* -99 .. 99 cents */
    uint32_t reserve4;
    uint32_t bendRange_lower;  /* 0 .. 24 semitones */
    uint32_t bendRange_upper;  /* 0 .. 24 semitones */
    uint32_t reserve5;
    uint32_t reserve6;
    uint32_t adsr1;            /* ADSR1 register encoding */
    uint32_t adsr2;            /* ADSR2 register encoding */
    uint32_t reserve7[2];
    uint32_t panpotEx;         /* 0 (front) .. 64 (center) .. 127 (rear) */
    uint32_t reserve8;
} CellHd3ToneParamCtx;

/* Tone attribute header ('P3TN': 32 bytes before toneParam[]). */
typedef struct CellHd3ToneAttrHeader {
    uint8_t  id[4];
    uint32_t attrSize;
    uint32_t toneParam_size; /* sizeof(CellHd3ToneParamCtx) */
    uint32_t reserve1;
    uint32_t index_low;
    uint32_t index_high;
    uint32_t reserve2[2];
} CellHd3ToneAttrHeader;

/* Program attribute header ('P3PG': 544 bytes before programParam). */
typedef struct CellHd3ProgramAttrHeader {
    uint8_t  id[4];
    uint32_t attrSize;
    uint32_t reserve1[6];
    uint32_t programParam_offset[CELL_HD3_MAX_PROGRAMS]; /* Byte offsets from start of HD3 */
} CellHd3ProgramAttrHeader;

/* Program parameter entry (variable length: toneParamCtx_count entries). */
typedef struct CellHd3ProgramParamCtx {
    uint32_t toneParamCtx_count;
    uint32_t reserve[3];
    uint32_t toneParamCtxIndex[1];
} CellHd3ProgramParamCtx;

#ifdef __cplusplus
}
#endif

#endif /* __PS3DK_COMMON_SDHD3_H__ */
