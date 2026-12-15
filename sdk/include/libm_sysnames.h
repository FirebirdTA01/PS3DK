/* libm_sysnames.h — PS3 SDK umbrella for the system C maths library's
 * remaining export names that <simdmath.h> does NOT already provide, supplied
 * by our libm_sysnames.a archive.
 *
 * The system libm (sys_libm) exports a set of C maths names that the
 * toolchain's newlib libm does not provide.  libm_stub.a's linker script
 * (GROUP(-lm_sysnames -lm)) pulls our archive in after newlib libm, so a
 * reference Makefile's -lm_stub resolves those names without the caller naming
 * libm_sysnames explicitly.
 *
 * Which names live where (the split the reviewer asked us to make explicit):
 *
 *   - The un-underscored vector float4 fast forms (A1: acosf4fast …
 *     tanf4fast, atan2f4fast/divf4fast/powf4fast/sincosf4fast) and the
 *     underscore accurate vector twins (A2: _acosf4 … _truncf4) are already
 *     provided as `static inline` by <simdmath.h> and its <simdmath/_name.h>
 *     per-name headers.  A translation unit that includes <simdmath.h> and
 *     calls one of those names gets the header's inline (internal linkage,
 *     C11 6.2.2p5), never the archive.  This header therefore does NOT
 *     redeclare them; doing so would be dead and would confuse the linkage
 *     story.  Code written against the SYSTEM library — which exports those
 *     names as real functions — declares them `extern` itself (see the sample's
 *     source/extern_a1a2.c) and links the archive through libm_stub.a.
 *
 *   - The underscore fast-form twins (A1b: _acosf4fast … _tanf4fast) and the
 *     underscore scalar fast forms (A3: _f_ceilf … _f_sqrtf) are NOT in
 *     <simdmath.h> at all.  They exist only as the archive's out-of-line
 *     symbols, so this header declares them and code can call them (and take
 *     their address) without linking the archive by hand.
 *
 * The vector forms use the same `vector float` type as <simdmath.h>; the scalar
 * forms use plain float / long.  Nothing here is a copy of any other library's
 * code: the archive's bodies are our own libsimdmath inlines and newlib's public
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

/* ---- A1b: vector float4 fast forms, underscore twins of the A1 inlines ----
 * Not provided by <simdmath.h>; the archive defines these as out-of-line
 * wrappers over the un-underscored A1 forms. */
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

/* ---- A3: scalar fast forms, underscore ----
 * Not provided by <simdmath.h>; the archive defines these as out-of-line
 * wrappers over the accurate scalar newlib libm functions. */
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

/* ---- G4: scalar fast forms, no underscore (the f_<name> group) ----
 * The system library exports these as distinct symbols (different NIDs) from
 * the _f_<name> group above; the archive defines each as an out-of-line
 * wrapper over the accurate scalar newlib libm function of the same base
 * name.  Not provided by <simdmath.h> or <math.h>. */
float f_acosf(float x);
float f_asinf(float x);
float f_atanf(float x);
float f_atan2f(float x, float y);
float f_ceilf(float x);
float f_copysignf(float x, float y);
float f_cosf(float x);
float f_exp2f(float x);
float f_expf(float x);
float f_fdimf(float x, float y);
float f_floorf(float x);
float f_fmaf(float x, float y, float z);
float f_fmaxf(float x, float y);
float f_fminf(float x, float y);
float f_fmodf(float x, float y);
float f_frexpf(float x, int *e);
float f_hypotf(float x, float y);
float f_ldexpf(float x, int e);
long long int f_llrintf(float x);
long long int f_llroundf(float x);
float f_log10f(float x);
float f_log1pf(float x);
float f_log2f(float x);
float f_logf(float x);
long int f_lrintf(float x);
long int f_lroundf(float x);
float f_nearbyintf(float x);
float f_powf(float x, float y);
float f_rintf(float x);
float f_sinf(float x);
float f_sqrtf(float x);
float f_tanf(float x);

#ifdef __cplusplus
}
#endif

#endif /* PS3DK_LIBM_SYSNAMES_H */