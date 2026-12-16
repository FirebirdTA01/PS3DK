/* cell/swcache/define.h - common definitions of the SPU software cache.
 *
 * Macros a program may define before it includes a swcache header:
 *   CELL_SWCACHE_DEBUG            print a line for each cache operation
 *   CELL_SWCACHE_ASSERT_VERBOSE   print the reason before a check stops
 *   CELL_SWCACHE_SIZE_CHECK       stop when a hit is smaller than the request
 *   CELL_SWCACHE_SAFE_LV          1 or more: check every Pointer instance
 *   CELL_SWCACHE_NO_ALWAYS_INLINE (also _PPU_ and _SPU_) do not force inlining
 *   CELL_SWCACHE_DMA_WAIT_TAG_STATUS_ALL   the function that waits for DMA
 *   NDEBUG                        leave the checks out
 *   _DEBUG                        wait for each DMA transfer at once
 */
#ifndef __PS3DK_CELL_SWCACHE_DEFINE_H__
#define __PS3DK_CELL_SWCACHE_DEFINE_H__

#include <assert.h>
#include <stdio.h>
#include <stdint.h>
#include <assert.h>
#include <cell/error.h>

#include <cellstatus.h>   /* CELL_OK */
#include <cell/swcache/error.h>

#ifdef __SPU__
#include <spu_printf.h>
#include <spu_intrinsics.h>
#define __CELL_SWCACHE_PRINT(...) spu_printf(__VA_ARGS__)
#else
#define __CELL_SWCACHE_PRINT(...) fprintf(stderr, __VA_ARGS__)
#endif

#if defined(CELL_SWCACHE_DEBUG_1) || defined(CELL_SWCACHE_DEBUG_2) || \
    defined(CELL_SWCACHE_DEBUG_3) || defined(CELL_SWCACHE_DEBUG_4)
#undef CELL_SWCACHE_DEBUG
#define CELL_SWCACHE_DEBUG
#endif

#ifdef CELL_SWCACHE_DEBUG
#define __CELL_SWCACHE_DPRINTF(...) __CELL_SWCACHE_PRINT("swcache: " __VA_ARGS__)
#else
#define __CELL_SWCACHE_DPRINTF(...) ((void)0)
#endif

/* A failed check stops the program, so a wrong address is never used. */
#if defined(NDEBUG)
#define __CELL_SWCACHE_ASSERT(x, ...) ((void)0)
#elif defined(CELL_SWCACHE_ASSERT_VERBOSE)
#define __CELL_SWCACHE_ASSERT(x, ...)                                         \
	((x) ? (void)0                                                        \
	     : ((void)__CELL_SWCACHE_PRINT("swcache check failed, %s:%d: ",   \
	                                   __FILE__, __LINE__),               \
	        (void)__CELL_SWCACHE_PRINT(__VA_ARGS__), __builtin_trap()))
#else
#define __CELL_SWCACHE_ASSERT(x, ...) ((x) ? (void)0 : __builtin_trap())
#endif

#define __CELL_SWCACHE_BEGIN namespace cell { namespace swcache {
#define __CELL_SWCACHE_END   } }
#define __CELL_SWCACHE       ::cell::swcache::

#if defined(CELL_SWCACHE_NO_ALWAYS_INLINE) ||                                 \
    (defined(__SPU__) && defined(CELL_SWCACHE_SPU_NO_ALWAYS_INLINE)) ||       \
    (!defined(__SPU__) && defined(CELL_SWCACHE_PPU_NO_ALWAYS_INLINE))
#define __CELL_SWCACHE_ALWAYS_INLINE inline
#else
#define __CELL_SWCACHE_ALWAYS_INLINE inline __attribute__((always_inline))
#endif

#ifndef CELL_SWCACHE_SAFE_LV
#define CELL_SWCACHE_SAFE_LV 0
#endif

#ifndef CELL_SWCACHE_DMA_WAIT_TAG_STATUS_ALL
#ifdef __SPU__
#include <cell/dma.h>
#endif
#define CELL_SWCACHE_DMA_WAIT_TAG_STATUS_ALL cellDmaWaitTagStatusAll
#endif

#endif /* __PS3DK_CELL_SWCACHE_DEFINE_H__ */
