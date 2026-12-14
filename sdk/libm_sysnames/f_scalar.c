/* f_scalar.c — the system library's underscore scalar "fast" math names.
 *
 * Each _f_<name> is an out-of-line external symbol that calls our accurate
 * scalar libm function of the same base name (newlib's <math.h>).  A fast
 * form only promises at most reduced accuracy, so returning the accurate
 * result is always valid; faster bodies can follow with measurements.
 *
 * Clean room: only the public C standard / newlib interfaces are called;
 * nothing is copied from any other library.
 */

#include <math.h>

/* one-argument forms returning float */
float _f_ceilf(float x)      { return ceilf(x); }
float _f_cosf(float x)       { return cosf(x); }
float _f_exp2f(float x)      { return exp2f(x); }
float _f_expf(float x)       { return expf(x); }
float _f_floorf(float x)     { return floorf(x); }
float _f_log10f(float x)     { return log10f(x); }
float _f_log2f(float x)      { return log2f(x); }
float _f_logf(float x)       { return logf(x); }
float _f_sinf(float x)       { return sinf(x); }
float _f_sqrtf(float x)      { return sqrtf(x); }

/* one-argument forms returning an integer */
long int _f_lrintf(float x)  { return lrintf(x); }
long long int _f_llrintf(float x) { return llrintf(x); }

/* one-argument rounding forms returning float */
float _f_nearbyintf(float x) { return nearbyintf(x); }
float _f_rintf(float x)      { return rintf(x); }

/* two-argument forms */
float _f_copysignf(float x, float y) { return copysignf(x, y); }
float _f_fdimf(float x, float y)      { return fdimf(x, y); }
float _f_fmaxf(float x, float y)      { return fmaxf(x, y); }
float _f_fminf(float x, float y)      { return fminf(x, y); }
float _f_fmodf(float x, float y)      { return fmodf(x, y); }
float _f_hypotf(float x, float y)     { return hypotf(x, y); }

/* three-argument form */
float _f_fmaf(float x, float y, float z) { return fmaf(x, y, z); }
