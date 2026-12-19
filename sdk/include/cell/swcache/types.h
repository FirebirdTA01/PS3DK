/* cell/swcache/types.h - object states and class attributes. */
#ifndef __PS3DK_CELL_SWCACHE_TYPES_H__
#define __PS3DK_CELL_SWCACHE_TYPES_H__

#include <stddef.h>
#include <stdint.h>

#include <cell/swcache/define.h>

#ifdef __cplusplus
namespace cell {
namespace swcache {

const static unsigned int WRITEBACK_KICKED_SA = 5;
const static unsigned int IS_LOADING_SA       = 18;
const static unsigned int IS_WRITABLE_SA      = 19;
const static unsigned int REFCOUNT_SA         = 20;

enum ObjectAttr {
    CACHED           = 1,
    NOT_CACHED       = 2,
    DMA_COMPLETED    = 3,
    DMA_RUNNING      = 4,
    WRITEBACK_KICKED = 1 << WRITEBACK_KICKED_SA,
    IS_LOADING       = 1 << IS_LOADING_SA,
    IS_WRITABLE      = 1 << IS_WRITABLE_SA
};

enum PatchMode {
    RO_MODE,
    RW_MODE
};

enum ClassAttribute {
    NO_VTABLE,
    HAS_VTABLE
};

} /* namespace swcache */
} /* namespace cell */
#endif /* __cplusplus */

#endif /* __PS3DK_CELL_SWCACHE_TYPES_H__ */
