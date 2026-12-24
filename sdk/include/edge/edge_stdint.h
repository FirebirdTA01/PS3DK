/* edge/edge_stdint.h - fixed-width integers and 32-bit pointer fields.  */
#ifndef PS3DK_EDGE_STDINT_H
#define PS3DK_EDGE_STDINT_H

#include <stdint.h>

/* Pointer types for structures that both processors read: four bytes.  Tools on
   the build host see a number.  */
#if !defined(__PPU__) && !defined(__SPU__)
typedef uint32_t voidptr32_t, uint16ptr32_t, uint32ptr32_t;
#elif defined(__LP64__)
typedef void     *voidptr32_t   __attribute__((mode(SI)));
typedef uint16_t *uint16ptr32_t __attribute__((mode(SI)));
typedef uint32_t *uint32ptr32_t __attribute__((mode(SI)));
#else
typedef void     *voidptr32_t;
typedef uint16_t *uint16ptr32_t;
typedef uint32_t *uint32ptr32_t;
#endif

#endif
