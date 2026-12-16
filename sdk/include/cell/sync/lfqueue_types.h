/* cell/sync/lfqueue_types.h - PPU forwarder for the Cell OS include path.
 *
 * An SPU compile finds the SPU tree's header of this name next on the
 * include path (the in-tree SPU libraries list this PPU tree first).
 */
#ifndef PS3TC_CELL_SYNC_LFQUEUE_TYPES_H
#define PS3TC_CELL_SYNC_LFQUEUE_TYPES_H
#ifdef __SPU__
#include_next <cell/sync/lfqueue_types.h>
#else
#include <cell/sync/lfqueue.h>
#endif
#endif  /* PS3TC_CELL_SYNC_LFQUEUE_TYPES_H */
