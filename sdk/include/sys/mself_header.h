/*
 * PS3 Custom Toolchain — sdk/include/sys/mself_header.h
 *
 * The MSELF (multi-ELF) file header constants: the magic value, the
 * current format version, and the reserve sizes the MSELF loader uses.
 * Each name is guarded so including this header together with the other
 * system headers is fine.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef __PS3DK_SYS_MSELF_HEADER_H__
#define __PS3DK_SYS_MSELF_HEADER_H__

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef MSELF_MAGIC
#define MSELF_MAGIC                  0x4d534600
#endif
#ifndef MSELF_CURRENT_FORMAT_VERSION
#define MSELF_CURRENT_FORMAT_VERSION 1
#endif
#ifndef MSELF_ENTRY_NAME_SIZE
#define MSELF_ENTRY_NAME_SIZE        32
#endif
#ifndef MSELF_ENTRY_RESERVE_SIZE
#define MSELF_ENTRY_RESERVE_SIZE     16
#endif
#ifndef MSELF_HEADER_RESERVE_SIZE
#define MSELF_HEADER_RESERVE_SIZE    40
#endif

#ifdef __cplusplus
}
#endif

#endif /* __PS3DK_SYS_MSELF_HEADER_H__ */
