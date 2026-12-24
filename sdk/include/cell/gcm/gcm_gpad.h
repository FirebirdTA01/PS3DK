/*
 * PS3 Custom Toolchain — sdk/include/cell/gcm/gcm_gpad.h
 *
 * The GPAD status values of the GCM performance tool (not a game pad):
 * the platform SDK reports the tool's capture / UI / live state under
 * these names.  Each name is guarded so including this header together
 * with <cell/gcm/gcm_enum.h> is fine.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef __PS3DK_CELL_GCM_GCM_GPAD_H__
#define __PS3DK_CELL_GCM_GCM_GPAD_H__

#include <cell/error.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef CELL_GCM_GPAD_STATUS_NONE
#define CELL_GCM_GPAD_STATUS_NONE               0
#endif
#ifndef CELL_GCM_GPAD_STATUS_IS_CAPTURING
#define CELL_GCM_GPAD_STATUS_IS_CAPTURING       2
#endif
#ifndef CELL_GCM_GPAD_STATUS_UI_ENABLED
#define CELL_GCM_GPAD_STATUS_UI_ENABLED         4
#endif
#ifndef CELL_GCM_GPAD_STATUS_LIVE_ENABLED
#define CELL_GCM_GPAD_STATUS_LIVE_ENABLED       8
#endif

#ifdef __cplusplus
}
#endif

#endif /* __PS3DK_CELL_GCM_GCM_GPAD_H__ */
