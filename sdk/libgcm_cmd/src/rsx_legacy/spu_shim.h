/* spu_shim.h - what the legacy emitters take from <ppu_intrinsics.h>,
 * for their SPU build (libgcm_spu.a).  Not installed.
 *
 * The emitters use one intrinsic: __cntlzw, for log2 of the inline
 * transfer destination size (commands_impl.h).  The SPU count-leading-zeros
 * instruction gives 32 for 0, like cntlzw, so 31 - __cntlzw(0) wraps the
 * same way on both.  No barrier intrinsic is provided: the SPU build has
 * none of the code that used them (buffer_impl.h is not built). */
#ifndef PS3TC_RSX_LEGACY_SPU_SHIM_H
#define PS3TC_RSX_LEGACY_SPU_SHIM_H

#include <spu_intrinsics.h>

static inline unsigned int __cntlzw(unsigned int x)
{
	return spu_extract(spu_cntlz(spu_promote(x, 0)), 0);
}

#endif
