#ifndef SETTINGS_DISPLAY_H
#define SETTINGS_DISPLAY_H
#include <stddef.h>
#include <stdint.h>
/* The 640x480 picture on screen: 1:1 centred, 4:3 fit to the height,
 * filled to the width (cropped), or stretched to the whole screen. */
enum { SD_NATIVE, SD_FIT, SD_FILL, SD_STRETCH, SD_MODES };
int sd_init(void);
int sd_present(const uint8_t *rgba, size_t bytes, int mode, int (*pump)(void *), void *context);
void sd_end(void);
const char *sd_mode_name(int mode);
#endif
