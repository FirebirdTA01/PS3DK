/* f_scalar_nou.c — the system library's no-underscore scalar "fast" math
 * names (the f_<name> group).
 *
 * Each f_<name> is an out-of-line external symbol that calls the accurate
 * scalar libm function of the same base name (newlib's <math.h>).  A fast
 * form only promises at most reduced accuracy, so returning the accurate
 * result is always valid; faster bodies can follow with measurements.
 *
 * These 32 names are the no-underscore twins of the _f_<name> group in
 * f_scalar.c.  The system library exports both spellings as distinct
 * symbols (different NIDs); the two out-of-line copies are independent and
 * may behave identically — that is fine.
 *
 * Clean room: only the public C standard / newlib interfaces are called;
 * nothing is copied from any other library.
 */

#include <math.h>

/* one-argument forms returning float */
float f_acosf(float x)   { return acosf(x); }
float f_asinf(float x)   { return asinf(x); }
float f_atanf(float x)    { return atanf(x); }
float f_ceilf(float x)    { return ceilf(x); }
float f_cosf(float x)     { return cosf(x); }
float f_exp2f(float x)    { return exp2f(x); }
float f_expf(float x)     { return expf(x); }
float f_floorf(float x)   { return floorf(x); }
float f_log10f(float x)   { return log10f(x); }
float f_log1pf(float x)   { return log1pf(x); }
float f_log2f(float x)    { return log2f(x); }
float f_logf(float x)     { return logf(x); }
float f_nearbyintf(float x) { return nearbyintf(x); }
float f_rintf(float x)    { return rintf(x); }
float f_sinf(float x)     { return sinf(x); }
float f_sqrtf(float x)     { return sqrtf(x); }
float f_tanf(float x)      { return tanf(x); }

/* one-argument forms returning an integer */
long int f_lrintf(float x)       { return lrintf(x); }
long long int f_llrintf(float x) { return llrintf(x); }
long int f_lroundf(float x)      { return lroundf(x); }
long long int f_llroundf(float x) { return llroundf(x); }

/* two-argument forms */
float f_atan2f(float x, float y)    { return atan2f(x, y); }
float f_copysignf(float x, float y) { return copysignf(x, y); }
float f_fdimf(float x, float y)      { return fdimf(x, y); }
float f_fmaxf(float x, float y)      { return fmaxf(x, y); }
float f_fminf(float x, float y)      { return fminf(x, y); }
float f_fmodf(float x, float y)      { return fmodf(x, y); }
float f_hypotf(float x, float y)     { return hypotf(x, y); }
float f_ldexpf(float x, int e)        { return ldexpf(x, e); }

/* frexp: float result, exponent through an int* out-parameter */
float f_frexpf(float x, int *e) { return frexpf(x, e); }

/* three-argument form */
float f_fmaf(float x, float y, float z) { return fmaf(x, y, z); }
float f_powf(float x, float y)            { return powf(x, y); }