/*! \file cell/sysutil_sysparam.h
 \brief Cell OS forwarder for cellSysutilGetSystemParam{Int,String}.

  Thin static-inline forwarders over PSL1GHT's sysUtilGetSystemParamInt
  / String.  Verified: PSL1GHT's *_fnid symbols hold the system
  FNIDs -
    sysUtilGetSystemParamInt_fnid    = 0x40e895d3  (cellSysutilGetSystemParamInt)
    sysUtilGetSystemParamString_fnid = 0x938013a0  (cellSysutilGetSystemParamString)

  CELL_SYSUTIL_SYSTEMPARAM_ID_* constants are bit-identical to
  PSL1GHT's SYSUTIL_SYSTEMPARAM_ID_* set; aliased here so Cell OS
  source writes the identifiers the system headers document.

  Not covered - values that cellSysutilGetSystemParam{Int,String}
  returns (enum values for language, button-assign, date format, etc.)
  have dedicated CELL_SYSUTIL_* constants in the system header but
  are just documentation-facing integers.  A full translation would
  blow up this header; the important ones (LANG_*, ENTER_BUTTON_ASSIGN_*)
  are included here so user code isn't forced to recall magic numbers.
*/

#ifndef __PSL1GHT_CELL_SYSUTIL_SYSPARAM_H__
#define __PSL1GHT_CELL_SYSUTIL_SYSPARAM_H__

#include <sysutil/sysutil_common.h>
#include <cell/sysutil.h>
#include <cell/cell_video_out.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Param-ID constants - direct numeric values so this header doesn't
 * need <sysutil/sysutil.h>.  Values are the stable the platform ABI IDs the
 * SPRX recognizes (0x0111..0x0157 for the enumerated PSN/XMB
 * settings; 0x0131..0x0157 for per-user and peripheral prefs). */
#define CELL_SYSUTIL_SYSTEMPARAM_ID_LANG                                0x0111
#define CELL_SYSUTIL_SYSTEMPARAM_ID_ENTER_BUTTON_ASSIGN                 0x0112
#define CELL_SYSUTIL_SYSTEMPARAM_ID_NICKNAME                            0x0113
#define CELL_SYSUTIL_SYSTEMPARAM_ID_DATE_FORMAT                         0x0114
#define CELL_SYSUTIL_SYSTEMPARAM_ID_TIME_FORMAT                         0x0115
#define CELL_SYSUTIL_SYSTEMPARAM_ID_TIMEZONE                            0x0116
#define CELL_SYSUTIL_SYSTEMPARAM_ID_SUMMERTIME                          0x0117
#define CELL_SYSUTIL_SYSTEMPARAM_ID_GAME_PARENTAL_LEVEL                 0x0121
#define CELL_SYSUTIL_SYSTEMPARAM_ID_GAME_PARENTAL_LEVEL0_RESTRICT       0x0123
#define CELL_SYSUTIL_SYSTEMPARAM_ID_INTERNET_BROWSER_START_RESTRICT     0x0125
#define CELL_SYSUTIL_SYSTEMPARAM_ID_CURRENT_USERNAME                    0x0131
#define CELL_SYSUTIL_SYSTEMPARAM_ID_CURRENT_USER_HAS_NP_ACCOUNT         0x0141
#define CELL_SYSUTIL_SYSTEMPARAM_ID_CAMERA_PLFREQ                       0x0151
#define CELL_SYSUTIL_SYSTEMPARAM_ID_PAD_RUMBLE                          0x0152
#define CELL_SYSUTIL_SYSTEMPARAM_ID_KEYBOARD_TYPE                       0x0153
#define CELL_SYSUTIL_SYSTEMPARAM_ID_JAPANESE_KEYBOARD_ENTRY_METHOD      0x0154
#define CELL_SYSUTIL_SYSTEMPARAM_ID_CHINESE_KEYBOARD_ENTRY_METHOD       0x0155
#define CELL_SYSUTIL_SYSTEMPARAM_ID_PAD_AUTOOFF                         0x0156
#define CELL_SYSUTIL_SYSTEMPARAM_ID_MAGNETOMETER                        0x0157

#define CELL_SYSUTIL_SYSTEMPARAM_NICKNAME_SIZE          128
#define CELL_SYSUTIL_SYSTEMPARAM_CURRENT_USERNAME_SIZE  64

/* System-parameter value constants (CELL_SYSUTIL_LANG_*,
 * CELL_SYSUTIL_ENTER_BUTTON_ASSIGN_*, CELL_SYSUTIL_DATE_FMT_*,
 * CELL_SYSUTIL_TIME_FMT_*, etc.) live in <sysutil/sysutil_common.h>. */

/* Direct reference-NID imports - bind to the native nidgen multilib
 * stub (libsysutil_stub.a, ILP32 + LP64; both export
 * cellSysutilGetSystemParam{Int,String} as D/OPD).  No PSL1GHT
 * forwarder.  Reference contract: cellSysutilGetSystemParamInt(int
 * id, int *value).  bufsize stays `unsigned int` (32-bit) - a
 * width-sensitive integer crossing the SPRX boundary must not widen
 * under -mlp64.  Link with -lsysutil_stub (not the PSL1GHT
 * -lsysutil). */
extern int cellSysutilGetSystemParamInt(int id, int *value);
extern int cellSysutilGetSystemParamString(int id, char *buf, unsigned int bufsize);

#ifdef __cplusplus
}
#endif

#endif /* __PSL1GHT_CELL_SYSUTIL_SYSPARAM_H__ */
