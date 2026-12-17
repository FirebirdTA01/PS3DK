/* SPU: the atomic functions of <cell/atomic.h> under their EDGE_ names.  Empty
   on the PPU. */
#ifndef PS3DK_EDGE_ATOMIC_H
#define PS3DK_EDGE_ATOMIC_H

#ifdef __SPU__
#include <cell/atomic.h>

#define EDGE_ATOMIC_LOCK_LINE_32         cellAtomicLockLine32
#define EDGE_ATOMIC_STORE_CONDITIONAL_32 cellAtomicStoreConditional32
#define EDGE_ATOMIC_LOCK_LINE_64         cellAtomicLockLine64
#define EDGE_ATOMIC_STORE_CONDITIONAL_64 cellAtomicStoreConditional64
#define EDGE_ATOMIC_OR_32                cellAtomicOr32
#define EDGE_ATOMIC_INCR_32              cellAtomicIncr32
#define EDGE_ATOMIC_DECR_32              cellAtomicDecr32
#define EDGE_ATOMIC_ADD_32               cellAtomicAdd32
#define EDGE_ATOMIC_SUB_32               cellAtomicSub32
#endif

#endif
