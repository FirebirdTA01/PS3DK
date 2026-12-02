/*
 * PS3 Custom Toolchain - cell/sysutil_screenshot.h
 *
 * cellScreenShot surface: screen capture control and overlay-image
 * injection backed by libsysutil_screenshot_stub.a.
 *
 * Four exported entry points.  The stub archive is self-contained
 * (slots, FNIDs, trampolines, OPD descriptors); user code links
 * with `-lsysutil_screenshot_stub` and the loader resolves exports
 * against the cellScreenShotUtility module at runtime.
 *
 * FNIDs (verified against the stub archive and the extracted NID
 * YAML at tools/nidgen/nids/extracted/libsysutil_screenshot_stub.yaml):
 *   cellScreenShotEnable            0x9e33ab8f
 *   cellScreenShotDisable           0xfc6f4e74
 *   cellScreenShotSetParameter      0xd3ad63e4
 *   cellScreenShotSetOverlayImage   0x7a9c2243
 */

#ifndef __PSL1GHT_CELL_SYSUTIL_SCREENSHOT_H__
#define __PSL1GHT_CELL_SYSUTIL_SCREENSHOT_H__

#include <stdint.h>
#include <ppu-types.h>   /* ATTRIBUTE_PRXPTR */

#ifdef __cplusplus
extern "C" {
#endif

/* Return + error codes. */
#define CELL_SCREENSHOT_OK                              0
#define CELL_SCREENSHOT_ERROR_INTERNAL                  0x8002d101
#define CELL_SCREENSHOT_ERROR_PARAM                     0x8002d102
#define CELL_SCREENSHOT_ERROR_DECODE                    0x8002d103
#define CELL_SCREENSHOT_ERROR_NOSPACE                   0x8002d104
#define CELL_SCREENSHOT_ERROR_UNSUPPORTED_COLOR_FORMAT  0x8002d105

/* Sizes. */
enum {
	CELL_SCREENSHOT_PHOTO_TITLE_MAX_LENGTH  = 64,
	CELL_SCREENSHOT_GAME_TITLE_MAX_LENGTH   = 64,
	CELL_SCREENSHOT_GAME_COMMENT_MAX_SIZE   = 1024,
};

/* Parameters attached to subsequent screenshot captures. */
typedef struct CellScreenShotSetParam {
	const char *photo_title ATTRIBUTE_PRXPTR;
	const char *game_title ATTRIBUTE_PRXPTR;
	const char *game_comment ATTRIBUTE_PRXPTR;
	void *reserved ATTRIBUTE_PRXPTR;
} CellScreenShotSetParam;

/* Function declarations - resolved by libsysutil_screenshot_stub.a. */
int cellScreenShotEnable(void);
int cellScreenShotDisable(void);
int cellScreenShotSetParameter(const CellScreenShotSetParam *param);
int cellScreenShotSetOverlayImage(const char *srcDir, const char *srcFile,
                                  int32_t offset_x, int32_t offset_y);

#ifdef __cplusplus
}
#endif

#endif /* __PSL1GHT_CELL_SYSUTIL_SCREENSHOT_H__ */
