/*
 * PS3 Custom Toolchain — sdk/include/cell/gcm/gcm_error.h
 *
 * The GCM error codes the platform SDK reports for graphics command
 * failures.  The same values are spelled in <cell/gcm/gcm_enum.h>;
 * this header collects them under their own name so program code that
 * includes <cell/gcm/gcm_error.h> compiles.  Each name is guarded so
 * including both headers in one translation unit is fine.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef __PS3DK_CELL_GCM_GCM_ERROR_H__
#define __PS3DK_CELL_GCM_GCM_ERROR_H__

#include <cell/error.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef CELL_GCM_ERROR_NO_IO_PAGE_TABLE
#define CELL_GCM_ERROR_NO_IO_PAGE_TABLE         0x80210001
#endif
#ifndef CELL_GCM_ERROR_INVALID_ENUM
#define CELL_GCM_ERROR_INVALID_ENUM             0x80210002
#endif
#ifndef CELL_GCM_ERROR_INVALID_VALUE
#define CELL_GCM_ERROR_INVALID_VALUE            0x80210003
#endif
#ifndef CELL_GCM_ERROR_INVALID_ALIGNMENT
#define CELL_GCM_ERROR_INVALID_ALIGNMENT        0x80210004
#endif
#ifndef CELL_GCM_ERROR_ADDRESS_OVERWRAP
#define CELL_GCM_ERROR_ADDRESS_OVERWRAP         0x80210005
#endif
#ifndef CELL_GCM_ERROR_FAILURE
#define CELL_GCM_ERROR_FAILURE                  0x802100ff
#endif

#ifdef __cplusplus
}
#endif

#endif /* __PS3DK_CELL_GCM_GCM_ERROR_H__ */
