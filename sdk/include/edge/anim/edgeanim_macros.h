/* edge/anim/edgeanim_macros.h - alignment and relative offsets.  */
#ifndef PS3DK_EDGEANIM_MACROS_H
#define PS3DK_EDGEANIM_MACROS_H

#include <stdint.h>

/* OFFSET is a field that counts from its own address; 0 stands for null.  */
#define EDGE_OFFSET_GET_POINTER(type, offset) \
    ((offset) ? (type *)((intptr_t)&(offset) + (intptr_t)(offset)) : (type *)0)

#define EDGE_SIMD_ALIGNMENT 16U

#define EDGE_ALIGN(value, alignment) \
    (((uintptr_t)(value) + ((uintptr_t)(alignment) - 1U)) & ~((uintptr_t)(alignment) - 1U))
#define EDGE_IS_ALIGNED(value, alignment) \
    (((uintptr_t)(value) & ((uintptr_t)(alignment) - 1U)) == 0)
#ifdef _MSC_VER                                 /* for tools */
# define EDGE_ALIGNED(alignment) __declspec(align(alignment))
#else
# define EDGE_ALIGNED(alignment) __attribute__((__aligned__(alignment)))
#endif

/* The same on the PS3, nothing on a host.  */
#if defined(__PPU__) || defined(__SPU__)
# define EDGE_ALIGNED_PS3(alignment)           EDGE_ALIGNED(alignment)
# define EDGE_IS_ALIGNED_PS3(value, alignment) EDGE_IS_ALIGNED(value, alignment)
#else
# define EDGE_ALIGNED_PS3(alignment)
# define EDGE_IS_ALIGNED_PS3(value, alignment) 1
#endif

/* With EDGE_ENABLE_BOOKMARKS an SPU program leaves ID in a trace.  */
#if defined(__SPU__) && defined(EDGE_ENABLE_BOOKMARKS)
# include <spu_intrinsics.h>
# define EDGE_BOOKMARK(id) spu_writech(69, (id))
#else
# define EDGE_BOOKMARK(id)
#endif

#endif
