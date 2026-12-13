/* libm_sysnames.h — PS3 SDK umbrella for the system C maths library's
 * remaining export names, supplied by our libm_sysnames.a archive.
 *
 * The system libm (sys_libm) exports a set of C maths names that the
 * toolchain's newlib libm does not provide: the vector float4 "fast" forms
 * and their underscore twins, the underscore accurate vector twins, and the
 * underscore scalar "fast" forms.  libm_stub.a's linker script
 * (GROUP(-lm_sysnames -lm)) pulls our archive in after newlib libm, so a
 * reference Makefile's -lm_stub resolves these names without the caller
 * naming libm_sysnames explicitly.
 *
 * This header declares the names so code can call them (and take their
 * address) without linking the archive by hand.  The vector forms use the
 * same `vector float` type as <simdmath.h>; the scalar forms use plain
 * float / long.  Nothing here is a copy of any other library's code: the
 * archive's bodies are our own libsimdmath inlines and newlib's public
 * <math.h> functions.
 *
 * Clean room: declarations only; the documented per-function domains and
 * accuracies are those of the APIs the archive wraps (see
 * docs/sdk/libm_sysnames.md).
 */

#ifndef PS3DK_LIBM_SYSNAMES_H
#define PS3DK_LIBM_SYSNAMES_H

#include <simdmath.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- A1: vector float4 fast forms (un-underscored) ---- */
vector float acosf4fast(vector float x);
vector float asinf4fast(vector float x);
vector float atan2f4fast(vector float y, vector float x);
vector float atanf4fast(vector float x);
vector float cbrtf4fast(vector float x);
vector float cosf4fast(vector float x);
vector float divf4fast(vector float n, vector float d);
vector float exp2f4fast(vector float x);
vector float expf4fast(vector float x);
vector float expm1f4fast(vector float x);
vector float log10f4fast(vector float x);
vector float log1pf4fast(vector float x);
vector float log2f4fast(vector float x);
vector float logf4fast(vector float x);
vector float powf4fast(vector float x, vector float y);
vector float recipf4fast(vector float x);
vector float rsqrtf4fast(vector float x);
void sincosf4fast(vector float x, vector float *s, vector float *c);
vector float sinf4fast(vector float x);
vector float sqrtf4fast(vector float x);
vector float tanf4fast(vector float x);

/* ---- A1b: vector float4 fast forms (underscore twins) ---- */
vector float _acosf4fast(vector float x);
vector float _asinf4fast(vector float x);
vector float _atan2f4fast(vector float y, vector float x);
vector float _atanf4fast(vector float x);
vector float _cbrtf4fast(vector float x);
vector float _cosf4fast(vector float x);
vector float _divf4fast(vector float n, vector float d);
vector float _exp2f4fast(vector float x);
vector float _expf4fast(vector float x);
vector float _expm1f4fast(vector float x);
vector float _log10f4fast(vector float x);
vector float _log1pf4fast(vector float x);
vector float _log2f4fast(vector float x);
vector float _logf4fast(vector float x);
vector float _powf4fast(vector float x, vector float y);
vector float _recipf4fast(vector float x);
vector float _rsqrtf4fast(vector float x);
void _sincosf4fast(vector float x, vector float *s, vector float *c);
vector float _sinf4fast(vector float x);
vector float _sqrtf4fast(vector float x);
vector float _tanf4fast(vector float x);

/* ---- A2: accurate vector float4 forms (underscore twins) ---- */
vector float _acosf4(vector float x);
vector float _asinf4(vector float x);
vector float _atan2f4(vector float y, vector float x);
vector float _atanf4(vector float x);
vector float _cbrtf4(vector float x);
vector float _ceilf4(vector float x);
vector float _copysignf4(vector float x, vector float y);
vector float _cosf4(vector float x);
vector float _divf4(vector float x, vector float y);
vector float _exp2f4(vector float x);
vector float _expf4(vector float x);
vector float _expm1f4(vector float x);
vector float _fabsf4(vector float x);
vector float _fdimf4(vector float x, vector float y);
vector float _floorf4(vector float x);
vector float _fmaf4(vector float x, vector float y, vector float z);
vector float _fmaxf4(vector float x, vector float y);
vector float _fminf4(vector float x, vector float y);
vector float _fmodf4(vector float x, vector float y);
vector float _frexpf4(vector float x, vector signed int *e);
vector float _hypotf4(vector float x, vector float y);
vector signed int _ilogbf4(vector float x);
vector float _ldexpf4(vector float x, vector signed int e);
vector float _log10f4(vector float x);
vector float _log1pf4(vector float x);
vector float _log2f4(vector float x);
vector float _logbf4(vector float x);
vector float _logf4(vector float x);
vector float _modff4(vector float x, vector float *frac);
vector float _negatef4(vector float x);
vector float _powf4(vector float x, vector float y);
vector float _recipf4(vector float x);
vector float _remainderf4(vector float x, vector float y);
vector float _rsqrtf4(vector float x);
void _sincosf4(vector float x, vector float *s, vector float *c);
vector float _sinf4(vector float x);
vector float _sqrtf4(vector float x);
vector float _tanf4(vector float x);
vector float _truncf4(vector float x);

/* ---- A3: scalar fast forms (underscore) ---- */
float _f_ceilf(float x);
float _f_copysignf(float x, float y);
float _f_cosf(float x);
float _f_exp2f(float x);
float _f_expf(float x);
float _f_fdimf(float x, float y);
float _f_floorf(float x);
float _f_fmaf(float x, float y, float z);
float _f_fmaxf(float x, float y);
float _f_fminf(float x, float y);
float _f_fmodf(float x, float y);
float _f_hypotf(float x, float y);
long long int _f_llrintf(float x);
float _f_log10f(float x);
float _f_log2f(float x);
float _f_logf(float x);
long int _f_lrintf(float x);
float _f_nearbyintf(float x);
float _f_rintf(float x);
float _f_sinf(float x);
float _f_sqrtf(float x);

#ifdef __cplusplus
}
#endif

#endif /* PS3DK_LIBM_SYSNAMES_H */
