/* math.h wrapper -- chains to newlib via #include_next.  Cell OS code
 * uses M_PI in strict language modes, where newlib hides it; the SDK math.h
 * always defines it, as a single-precision constant.  A definition newlib
 * already made (double) is kept.
 *
 * On the SPU the platform <math.h> also declares the SIMD math functions
 * (sincosf4, sqrtf4, ... - the vector forms of the scalar library), so code
 * that includes only <math.h> can call them; they come from simdmath, which
 * the SDK installs beside this header.  Define _PS3DK_MATH_NO_SIMDMATH to
 * get the scalar library alone. */

/* Outside of the guard: with two copies of this header on the path, the first
 * one reaches newlib through the second one. */
#include_next <math.h>

#ifndef _PS3DK_MATH_WRAPPER_H
#define _PS3DK_MATH_WRAPPER_H

#ifndef M_PI
#define M_PI 3.141592653589793f
#endif

#if defined(__SPU__) && !defined(_PS3DK_MATH_NO_SIMDMATH)
#if defined(__has_include)
#if __has_include(<simdmath/simdmath.h>)
#include <simdmath/simdmath.h>
#endif
#endif
#endif

#endif /* _PS3DK_MATH_WRAPPER_H */
