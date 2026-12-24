/*
 * PS3 Custom Toolchain — sdk/include/cell/msmp3dec_SPURS.h
 *
 * The MP3 decoder result and configuration constants the platform SDK
 * reports for the SPURS-backed MP3 decoder (msmp3dec).  Each name is
 * guarded so including this header together with the other cell headers
 * is fine.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef __PS3DK_CELL_MSMP3DEC_SPURS_H__
#define __PS3DK_CELL_MSMP3DEC_SPURS_H__

#include <cell/error.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef CELL_MSMP3_RESULT_OK
#define CELL_MSMP3_RESULT_OK                     0
#endif
#ifndef CELL_MSMP3_RESULT_ERR_TOO_FEW_CONTEXTS
#define CELL_MSMP3_RESULT_ERR_TOO_FEW_CONTEXTS    1
#endif
#ifndef CELL_MSMP3_RESULT_ERR_INTERNAL_DECODING
#define CELL_MSMP3_RESULT_ERR_INTERNAL_DECODING   2
#endif
#ifndef CELL_MSMP3_RESULT_ERR_UNHANDLED_CHANNELS
#define CELL_MSMP3_RESULT_ERR_UNHANDLED_CHANNELS  3
#endif
#ifndef CELL_MSMP3_RESULT_ERR_CHANNEL_MISMATCH
#define CELL_MSMP3_RESULT_ERR_CHANNEL_MISMATCH    4
#endif
#ifndef CELL_MSMP3_RESULT_ERR_INVALID_DATA
#define CELL_MSMP3_RESULT_ERR_INVALID_DATA        5
#endif
#ifndef CELL_MSMP3_DISABLE_SPU_PRINTF_SERVER
#define CELL_MSMP3_DISABLE_SPU_PRINTF_SERVER      8
#endif
#ifndef CELL_MSMP3_TEMP_INIT_BUFFER_SIZE
#define CELL_MSMP3_TEMP_INIT_BUFFER_SIZE          0x18000
#endif

#ifdef __cplusplus
}
#endif

#endif /* __PS3DK_CELL_MSMP3DEC_SPURS_H__ */
