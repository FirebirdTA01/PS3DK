/* cell/codec/adec_base.h — cellAdec base types and error codes.
 *
 * Independent header.  Provides the CELL_ADEC_ERROR_* constants,
 * CELL_ADEC_MEM_ALIGN, and the PTS invalid sentinel reused from
 * cell/codec/types.h.  Includes the PPU sys headers its callers used to
 * get transitively, guarded so they only apply on PPU: <sys/ppu_thread.h>
 * needs the PPU-only <lv2/thread.h>, so the header would not compile
 * alone on the SPU target.
 */
#ifndef __PS3DK_CELL_CODEC_ADEC_BASE_H__
#define __PS3DK_CELL_CODEC_ADEC_BASE_H__

#include <cell/error.h>
#include <cell/codec/types.h>
#ifndef __SPU__ /* PPU only: these sys headers are unreachable on SPU */
#include <sys/ppu_thread.h>
#include <sys/synchronization.h>
#include <sys/timer.h>
#include <sys/memory.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

/*
 * CELL_ERROR_FACILITY_CODEC = 0x061
 * libadec range: 0x8061_0001 – 0x8061_00ff
 */

#define CELL_ADEC_ERROR_FATAL  CELL_ERROR_CAST(0x80610001)
#define CELL_ADEC_ERROR_SEQ    CELL_ERROR_CAST(0x80610002)
#define CELL_ADEC_ERROR_ARG    CELL_ERROR_CAST(0x80610003)
#define CELL_ADEC_ERROR_BUSY   CELL_ERROR_CAST(0x80610004)
#define CELL_ADEC_ERROR_EMPTY  CELL_ERROR_CAST(0x80610005)

#define CELL_ADEC_MEM_ALIGN  128

#define CELL_ADEC_PTS_INVALID  CELL_CODEC_PTS_INVALID

/* Decoder selection and debug switches. */
#define CELL_DEC_CELL_LV2  1
#define CELL_DEC_DBG_ON     0

#ifdef __cplusplus
}
#endif

#endif /* __PS3DK_CELL_CODEC_ADEC_BASE_H__ */
