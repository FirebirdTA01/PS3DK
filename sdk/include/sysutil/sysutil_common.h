/*! \file sysutil/sysutil_common.h
 \brief Cell OS source-compat header - sysutil error-code base
        macros + extern "C" guard.

  The cellSysutil headers share this file for the
  CELL_SYSUTIL_ERROR_BASE_* prefix constants.  Pure forwarder shape:
  defines + extern "C" only, no types.
*/

#ifndef PS3TC_SYSUTIL_SYSUTIL_COMMON_H
#define PS3TC_SYSUTIL_SYSUTIL_COMMON_H

#include <stdint.h>
#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CELL_SYSUTIL_ERROR_BASE_INTERNAL          0x8002b000
#define CELL_SYSUTIL_ERROR_BASE_COMMON            0x8002b100
#define CELL_SYSUTIL_ERROR_BASE_SYSTEMPARAM       0x8002b200
#define CELL_SYSUTIL_ERROR_BASE_MSGDIALOG         0x8002b300
#define CELL_SYSUTIL_ERROR_BASE_OSKDIALOG         0x8002b500
#define CELL_SYSUTIL_ERROR_BASE_VIDEO_OUT         0x8002b220
#define CELL_SYSUTIL_ERROR_BASE_AUDIO_OUT         0x8002b240
#define CELL_SYSUTIL_ERROR_BASE_BGMPLAYBACK       0x8002b100
#define CELL_SYSUTIL_ERROR_BASE_AVC               0x8002b700
#define CELL_SYSUTIL_ERROR_BASE_NETCTL            0x8002b800
#define CELL_SYSUTIL_ERROR_BASE_WEBBROWSER        0x8002b900
#define CELL_SYSUTIL_ERROR_BASE_HDDGAME           0x8002ba00
#define CELL_SYSUTIL_ERROR_BASE_SYSCONF           0x8002bb00
#define CELL_SYSUTIL_ERROR_BASE_SYSCACHE          0x8002bc00
#define CELL_SYSUTIL_ERROR_BASE_DISCGAME          0x8002bd00
#define CELL_SYSUTIL_ERROR_BASE_STORAGEDATA       0x8002be00
#define CELL_SYSUTIL_ERROR_BASE_IMEJP             0x8002bf00
#define CELL_SYSUTIL_ERROR_BASE_FILE_SELECT       0x8002c000
#define CELL_SYSUTIL_ERROR_BASE_MUSIC             0x8002c100
#define CELL_SYSUTIL_ERROR_BASE_PHOTO_EXPORT_UTIL 0x8002c200
#define CELL_SYSUTIL_ERROR_BASE_USERINFO          0x8002c300
#define CELL_SYSUTIL_ERROR_BASE_PRINT             0x8002c400
#define CELL_SYSUTIL_ERROR_BASE_REC               0x8002c500
#define CELL_SYSUTIL_ERROR_BASE_MUSIC_EXPORT_UTIL 0x8002c600
#define CELL_SYSUTIL_ERROR_BASE_PHOTO_IMPORT      0x8002c700
#define CELL_SYSUTIL_ERROR_BASE_SEARCH            0x8002c800
#define CELL_SYSUTIL_ERROR_BASE_PHOTO_DECODE      0x8002c900
#define CELL_SYSUTIL_ERROR_BASE_VIDEO_EXPORT_UTIL 0x8002ca00
#define CELL_SYSUTIL_ERROR_BASE_GAME              0x8002cb00
#define CELL_SYSUTIL_ERROR_BASE_GAMECONTENT       0x8002cb00
#define CELL_SYSUTIL_ERROR_BASE_GAMEUPDATE        0x8002cc00
#define CELL_SYSUTIL_ERROR_BASE_AP                0x8002cd00
#define CELL_SYSUTIL_ERROR_BASE_COMBOPLAY         0x8002cd80
#define CELL_SYSUTIL_ERROR_BASE_BGDL              0x8002ce00
#define CELL_SYSUTIL_ERROR_BASE_VIDEO_UPLOAD_UTIL 0x8002d000
#define CELL_SYSUTIL_ERROR_BASE_SCREENSHOT        0x8002d100
#define CELL_SYSUTIL_ERROR_BASE_AUTHDIALOG        0x8002d200
#define CELL_SYSUTIL_ERROR_BASE_BGMPLAYBACK_EX    0x8002d300
#define CELL_SYSUTIL_ERROR_BASE_SYSTEM_CHAT       0x8002d400
#define CELL_SYSUTIL_ERROR_BASE_PHOTO_NETWORK_SHARING 0x8002d500
#define CELL_SYSUTIL_ERROR_BASE_SAVEDATA          0x8002b400
#define CELL_SYSUTIL_ERROR_BASE_GAMEDATA          0x8002b600
#define CELL_SYSUTIL_ERROR_BASE_SUBDISPLAY        0x80029800

/* cellSysutilGetLicenseArea results (<cell/sysutil_licensearea.h>). */
#define CELL_SYSUTIL_LICENSE_AREA_J               0     /* Japan */
#define CELL_SYSUTIL_LICENSE_AREA_A               1     /* Americas */
#define CELL_SYSUTIL_LICENSE_AREA_E               2     /* Europe */
#define CELL_SYSUTIL_LICENSE_AREA_H               3     /* Asia */
#define CELL_SYSUTIL_LICENSE_AREA_K               4     /* Korea */
#define CELL_SYSUTIL_LICENSE_AREA_C               5     /* China */
#define CELL_SYSUTIL_LICENSE_AREA_OTHER           100

/* ---- System parameter values ---- */

/* Language (CELL_SYSUTIL_SYSTEMPARAM_ID_LANG). */
#define CELL_SYSUTIL_LANG_JAPANESE                (0)
#define CELL_SYSUTIL_LANG_ENGLISH_US              (1)
#define CELL_SYSUTIL_LANG_FRENCH                  (2)
#define CELL_SYSUTIL_LANG_SPANISH                 (3)
#define CELL_SYSUTIL_LANG_GERMAN                  (4)
#define CELL_SYSUTIL_LANG_ITALIAN                 (5)
#define CELL_SYSUTIL_LANG_DUTCH                   (6)
#define CELL_SYSUTIL_LANG_PORTUGUESE_PT           (7)
#define CELL_SYSUTIL_LANG_RUSSIAN                 (8)
#define CELL_SYSUTIL_LANG_KOREAN                  (9)
#define CELL_SYSUTIL_LANG_CHINESE_T               (10)
#define CELL_SYSUTIL_LANG_CHINESE_S               (11)
#define CELL_SYSUTIL_LANG_FINNISH                 (12)
#define CELL_SYSUTIL_LANG_SWEDISH                 (13)
#define CELL_SYSUTIL_LANG_DANISH                  (14)
#define CELL_SYSUTIL_LANG_NORWEGIAN               (15)
#define CELL_SYSUTIL_LANG_POLISH                  (16)
#define CELL_SYSUTIL_LANG_PORTUGUESE_BR           (17)
#define CELL_SYSUTIL_LANG_ENGLISH_GB              (18)
#define CELL_SYSUTIL_LANG_TURKISH                 (19)

/* Enter button assignment. */
#define CELL_SYSUTIL_ENTER_BUTTON_ASSIGN_CIRCLE   (0)
#define CELL_SYSUTIL_ENTER_BUTTON_ASSIGN_CROSS    (1)

/* Date and time formats. */
#define CELL_SYSUTIL_DATE_FMT_YYYYMMDD            (0)
#define CELL_SYSUTIL_DATE_FMT_DDMMYYYY            (1)
#define CELL_SYSUTIL_DATE_FMT_MMDDYYYY            (2)

#define CELL_SYSUTIL_TIME_FMT_CLOCK12             (0)
#define CELL_SYSUTIL_TIME_FMT_CLOCK24             (1)

/* Game parental control levels. */
#define CELL_SYSUTIL_GAME_PARENTAL_OFF                    (0)
#define CELL_SYSUTIL_GAME_PARENTAL_LEVEL01                (1)
#define CELL_SYSUTIL_GAME_PARENTAL_LEVEL02                (2)
#define CELL_SYSUTIL_GAME_PARENTAL_LEVEL03                (3)
#define CELL_SYSUTIL_GAME_PARENTAL_LEVEL04                (4)
#define CELL_SYSUTIL_GAME_PARENTAL_LEVEL05                (5)
#define CELL_SYSUTIL_GAME_PARENTAL_LEVEL06                (6)
#define CELL_SYSUTIL_GAME_PARENTAL_LEVEL07                (7)
#define CELL_SYSUTIL_GAME_PARENTAL_LEVEL08                (8)
#define CELL_SYSUTIL_GAME_PARENTAL_LEVEL09                (9)
#define CELL_SYSUTIL_GAME_PARENTAL_LEVEL10                (10)
#define CELL_SYSUTIL_GAME_PARENTAL_LEVEL11                (11)
#define CELL_SYSUTIL_GAME_PARENTAL_LEVEL0_RESTRICT_OFF    (0)
#define CELL_SYSUTIL_GAME_PARENTAL_LEVEL0_RESTRICT_ON     (1)

/* Internet browser start restriction. */
#define CELL_SYSUTIL_INTERNET_BROWSER_START_RESTRICT_OFF  (0)
#define CELL_SYSUTIL_INTERNET_BROWSER_START_RESTRICT_ON   (1)

/* Camera power-line frequency. */
#define CELL_SYSUTIL_CAMERA_PLFREQ_DISABLED       (0)
#define CELL_SYSUTIL_CAMERA_PLFREQ_50HZ           (1)
#define CELL_SYSUTIL_CAMERA_PLFREQ_60HZ           (2)
#define CELL_SYSUTIL_CAMERA_PLFREQ_DEVICE_DEPEND  (4)

/* Pad settings and magnetometer. */
#define CELL_SYSUTIL_PAD_RUMBLE_OFF               (0)
#define CELL_SYSUTIL_PAD_RUMBLE_ON                (1)
#define CELL_SYSUTIL_PAD_AUTOOFF_OFF              (0)
#define CELL_SYSUTIL_PAD_AUTOOFF_ON               (1)
#define CELL_SYSUTIL_MAGNETOMETER_OFF             (0)
#define CELL_SYSUTIL_MAGNETOMETER_ON              (1)

/* Keyboard entry methods. */
#define CELL_SYSUTIL_KEYBOARD_ENTRY_METHOD_ROMAJI_INPUT   (0)
#define CELL_SYSUTIL_KEYBOARD_ENTRY_METHOD_KANA_INPUT     (1)
#define CELL_SYSUTIL_KEYBOARD_ENTRY_METHOD_ZHUYIN_INPUT   (0)
#define CELL_SYSUTIL_KEYBOARD_ENTRY_METHOD_PINYIN_INPUT   (1)
#define CELL_SYSUTIL_KEYBOARD_ENTRY_METHOD_CANGJIE_INPUT  (2)

/* ---- Common cellSysutil error codes ----
 * BASE_COMMON family (0x8002b100 range): generic argument / state /
 * resource error returns shared across the sysutil surface. */
#define CELL_SYSUTIL_ERROR_TYPE                   0x8002b101
#define CELL_SYSUTIL_ERROR_VALUE                  0x8002b102
#define CELL_SYSUTIL_ERROR_SIZE                   0x8002b103
#define CELL_SYSUTIL_ERROR_NUM                    0x8002b104
#define CELL_SYSUTIL_ERROR_BUSY                   0x8002b105
#define CELL_SYSUTIL_ERROR_STATUS                 0x8002b106
#define CELL_SYSUTIL_ERROR_MEMORY                 0x8002b107
#define CELL_SYSUTIL_ERROR_3D_SUPPORT             0x8002b108

/* ---- Sysutil callback type + entry points ----
 * Platform ABI declares these in sysutil_common.h; sample code
 * reaches them transitively without #include <cell/sysutil.h>.
 * Reproduce the prototypes here. */
#define CELL_SYSUTIL_USERID_CURRENT  0
#define CELL_SYSUTIL_USERID_MAX      99999999

#ifndef _PS3TC_CELL_SYSUTIL_TYPES_DEFINED
#define _PS3TC_CELL_SYSUTIL_TYPES_DEFINED
typedef unsigned int CellSysutilUserId;
typedef void (*CellSysutilCallback)(uint64_t status, uint64_t param,
                                    void *userdata);
#endif

int cellSysutilCheckCallback(void);
int cellSysutilRegisterCallback(int slot, CellSysutilCallback func,
                                void *userdata);
int cellSysutilUnregisterCallback(int slot);

int cellSysutilGetSystemParamInt(int id, int *value);
int cellSysutilGetSystemParamString(int id, char *buf, unsigned int bufsize);

/* ---- Sysutil callback request / event status codes ----
 * Mirror the values in <cell/sysutil.h>; reproduced here so source
 * that only #include <sysutil/sysutil_common.h> still resolves the
 * EXITGAME / DRAWING / MENU / BGMPLAYBACK constants. */
#ifndef CELL_SYSUTIL_REQUEST_EXITGAME
# define CELL_SYSUTIL_REQUEST_EXITGAME            0x0101
# define CELL_SYSUTIL_DRAWING_BEGIN               0x0121
# define CELL_SYSUTIL_DRAWING_END                 0x0122
# define CELL_SYSUTIL_SYSTEM_MENU_OPEN            0x0131
# define CELL_SYSUTIL_SYSTEM_MENU_CLOSE           0x0132
# define CELL_SYSUTIL_BGMPLAYBACK_PLAY            0x0141
# define CELL_SYSUTIL_BGMPLAYBACK_STOP            0x0142
# define CELL_SYSUTIL_NP_INVITATION_SELECTED      0x0151
# define CELL_SYSUTIL_NP_DATA_MESSAGE_SELECTED    0x0152
# define CELL_SYSUTIL_SYSCHAT_START               0x0161
# define CELL_SYSUTIL_SYSCHAT_STOP                0x0162
# define CELL_SYSUTIL_SYSCHAT_VOICE_STREAMING_RESUMED  0x0163
# define CELL_SYSUTIL_SYSCHAT_VOICE_STREAMING_PAUSED   0x0164
#endif

#ifdef __cplusplus
}
#endif

#endif  /* PS3TC_SYSUTIL_SYSUTIL_COMMON_H */
