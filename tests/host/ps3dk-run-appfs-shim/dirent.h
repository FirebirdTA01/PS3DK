/* newlib's shape of DIR and struct dirent, for the Linux host test of ps3dk_run_appfs.c. */
#pragma once
#include <stdint.h>
struct dirent { uint64_t d_ino, d_seekoff; uint16_t d_reclen, d_namlen; uint8_t d_type; char d_name[256]; };
typedef struct { int dd_fd; long dd_seek; char *dd_buf; } DIR;
#define DT_DIR 4
#define DT_REG 8
