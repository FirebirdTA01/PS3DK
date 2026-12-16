/*
 * PS3 Custom Toolchain — sdk/include/sys/prx_error.h
 *
 * The PRX loader error codes the platform SDK reports for SPRX/PRX
 * module load failures.  Each name is guarded so including this header
 * together with <cell/error.h> and the other system headers is fine.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef __PS3DK_SYS_PRX_ERROR_H__
#define __PS3DK_SYS_PRX_ERROR_H__

#include <cell/error.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef CELL_PRX_OK
#define CELL_PRX_OK                          0
#endif
#ifndef CELL_PRX_ERROR_ERROR
#define CELL_PRX_ERROR_ERROR                   0x80011001
#endif
#ifndef CELL_PRX_ERROR_ILLEGAL_PERM
#define CELL_PRX_ERROR_ILLEGAL_PERM            0x800110d1
#endif
#ifndef CELL_PRX_ERROR_UNKNOWN_MODULE
#define CELL_PRX_ERROR_UNKNOWN_MODULE          0x8001112e
#endif
#ifndef CELL_PRX_ERROR_ALREADY_STARTED
#define CELL_PRX_ERROR_ALREADY_STARTED         0x80011133
#endif
#ifndef CELL_PRX_ERROR_NOT_STARTED
#define CELL_PRX_ERROR_NOT_STARTED             0x80011134
#endif
#ifndef CELL_PRX_ERROR_ALREADY_STOPPED
#define CELL_PRX_ERROR_ALREADY_STOPPED         0x80011135
#endif
#ifndef CELL_PRX_ERROR_CAN_NOT_STOP
#define CELL_PRX_ERROR_CAN_NOT_STOP            0x80011136
#endif
#ifndef CELL_PRX_ERROR_NOT_REMOVABLE
#define CELL_PRX_ERROR_NOT_REMOVABLE           0x80011138
#endif
#ifndef CELL_PRX_ERROR_LIBRARY_NOT_YET_LINKED
#define CELL_PRX_ERROR_LIBRARY_NOT_YET_LINKED  0x8001113a
#endif
#ifndef CELL_PRX_ERROR_LIBRARY_FOUND
#define CELL_PRX_ERROR_LIBRARY_FOUND           0x8001113b
#endif
#ifndef CELL_PRX_ERROR_LIBRARY_NOTFOUND
#define CELL_PRX_ERROR_LIBRARY_NOTFOUND        0x8001113c
#endif
#ifndef CELL_PRX_ERROR_ILLEGAL_LIBRARY
#define CELL_PRX_ERROR_ILLEGAL_LIBRARY         0x8001113d
#endif
#ifndef CELL_PRX_ERROR_LIBRARY_INUSE
#define CELL_PRX_ERROR_LIBRARY_INUSE           0x8001113e
#endif
#ifndef CELL_PRX_ERROR_ALREADY_STOPPING
#define CELL_PRX_ERROR_ALREADY_STOPPING        0x8001113f
#endif
#ifndef CELL_PRX_ERROR_UNSUPPORTED_PRX_TYPE
#define CELL_PRX_ERROR_UNSUPPORTED_PRX_TYPE    0x80011148
#endif
#ifndef CELL_PRX_ERROR_INVAL
#define CELL_PRX_ERROR_INVAL                   0x80011324
#endif
#ifndef CELL_PRX_ERROR_ILLEGAL_PROCESS
#define CELL_PRX_ERROR_ILLEGAL_PROCESS         0x80011801
#endif
#ifndef CELL_PRX_ERROR_NO_LIBLV2
#define CELL_PRX_ERROR_NO_LIBLV2               0x80011881
#endif
#ifndef CELL_PRX_ERROR_UNDEFINED_SYMBOL
#define CELL_PRX_ERROR_UNDEFINED_SYMBOL        0x80011904
#endif
#ifndef CELL_PRX_ERROR_UNSUPPORTED_RELOCATION_TYPE
#define CELL_PRX_ERROR_UNSUPPORTED_RELOCATION_TYPE 0x80011905
#endif
#ifndef CELL_PRX_ERROR_UNSUPPORTED_ELF_TYPE
#define CELL_PRX_ERROR_UNSUPPORTED_ELF_TYPE    0x80011901
#endif
#ifndef CELL_PRX_ERROR_UNSUPPORTED_ELF_CLASS
#define CELL_PRX_ERROR_UNSUPPORTED_ELF_CLASS   0x80011902
#endif
#ifndef CELL_PRX_ERROR_ELF_IS_REGISTERED
#define CELL_PRX_ERROR_ELF_IS_REGISTERED      0x80011910
#endif
#ifndef CELL_PRX_ERROR_NO_EXIT_ENTRY
#define CELL_PRX_ERROR_NO_EXIT_ENTRY           0x80011911
#endif

#ifdef __cplusplus
}
#endif

#endif /* __PS3DK_SYS_PRX_ERROR_H__ */
