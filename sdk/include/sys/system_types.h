/* sys/system_types.h — catch-all system type forwarder.
 *
 * Included by code that expects the system the platform ABI's roll-up of
 * system type definitions.  Forward to the headers our SDK already
 * provides, avoiding the need for a separate type-definition file.
 */
#ifndef __PS3DK_SYS_SYSTEM_TYPES_H__
#define __PS3DK_SYS_SYSTEM_TYPES_H__

#include <errno.h>
#include <cell/error.h>   /* CELL_OK */

#include <sys/types.h>
#include <sys/sys_types.h>
#include <ppu-types.h>

#endif /* __PS3DK_SYS_SYSTEM_TYPES_H__ */
