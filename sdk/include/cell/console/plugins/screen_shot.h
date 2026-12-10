/* <cell/console/plugins/screen_shot.h> - save the GL frame buffer to a .tga file,
 * from the application or from a host through the control console.  Part of
 * libcontrol_console_ppu.
 *
 * The image is read with glReadPixels, so it needs a GL library (PSGL) linked
 * into the application; without one cellConsoleScreenShot returns
 * CELL_CONSOLE_IO_ERROR.  To capture a finished frame, call it (or let
 * cellConsolePoll run the "screenshot" command) after drawing and before the
 * buffers are swapped. */
#ifndef CELL_CONSOLE_PLUGINS_SCREEN_SHOT_H
#define CELL_CONSOLE_PLUGINS_SCREEN_SHOT_H

#include <cell/control_console.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Add the "screenshot <file.tga> <width> <height>" command, which saves the
 * region from (0, 0).  CELL_CONSOLE_NOT_INITIALIZED before cellConsoleInit;
 * later calls do nothing and return CELL_CONSOLE_OK. */
int cellConsoleScreenShotPluginInit(void);

/* Save the uiWidth x uiHeight region at (uiX, uiY) of the GL frame buffer to
 * pcFile as an uncompressed 32-bit TGA (BGRA, bottom row first).  A width or
 * height of 0 writes a header-only file.  CELL_CONSOLE_EINVAL for a NULL or
 * empty name or a size above 65535; CELL_CONSOLE_IO_ERROR when the file cannot
 * be written or no GL library is linked.  Does not need cellConsoleInit. */
int cellConsoleScreenShot(const char *pcFile, unsigned int uiX, unsigned int uiY, unsigned int uiWidth,
                          unsigned int uiHeight);

#ifdef __cplusplus
}
#endif

#endif
