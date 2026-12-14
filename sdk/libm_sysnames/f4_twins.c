/* f4_twins.c — the system library's underscore vector float4 names.
 *
 * Each _<name>f4 is an out-of-line external symbol.  Our libsimdmath already
 * provides the accurate vector forms as static inlines: the public name
 * (e.g. acosf4) is a static inline in <simdmath.h> that forwards to the
 * _name inline (e.g. _acosf4) in <simdmath/_name.h>.  The system library
 * exports those _name symbols as real functions; newlib libm does not, so
 * they had no provider in our tree.
 *
 * Mechanism: each _name is #defined to a private __msys_ alias BEFORE
 * <simdmath.h> is included, so the header's own static inline definition of
 * _name is compiled under the private name; the #undef restores _name, and
 * the out-of-line definition below provides the external _name symbol by
 * calling the private inline.  A user file that includes <simdmath.h> still
 * gets the header's static inline (which the compiler prefers over the
 * archive member), so there is no ODR clash and no behaviour change for
 * existing code.
 *
 * Clean room: the bodies are OUR existing libsimdmath inlines, reached through
 * the public <simdmath.h> interface.  Nothing is copied from any other
 * library.  The documented per-function domains and accuracies carry over
 * unchanged.
 */

#define _acosf4 __msys_acosf4
#define _asinf4 __msys_asinf4
#define _atan2f4 __msys_atan2f4
#define _atanf4 __msys_atanf4
#define _cbrtf4 __msys_cbrtf4
#define _ceilf4 __msys_ceilf4
#define _copysignf4 __msys_copysignf4
#define _cosf4 __msys_cosf4
#define _divf4 __msys_divf4
#define _exp2f4 __msys_exp2f4
#define _expf4 __msys_expf4
#define _expm1f4 __msys_expm1f4
#define _fabsf4 __msys_fabsf4
#define _fdimf4 __msys_fdimf4
#define _floorf4 __msys_floorf4
#define _fmaf4 __msys_fmaf4
#define _fmaxf4 __msys_fmaxf4
#define _fminf4 __msys_fminf4
#define _fmodf4 __msys_fmodf4
#define _frexpf4 __msys_frexpf4
#define _hypotf4 __msys_hypotf4
#define _ilogbf4 __msys_ilogbf4
#define _ldexpf4 __msys_ldexpf4
#define _log10f4 __msys_log10f4
#define _log1pf4 __msys_log1pf4
#define _log2f4 __msys_log2f4
#define _logbf4 __msys_logbf4
#define _logf4 __msys_logf4
#define _modff4 __msys_modff4
#define _negatef4 __msys_negatef4
#define _powf4 __msys_powf4
#define _recipf4 __msys_recipf4
#define _remainderf4 __msys_remainderf4
#define _rsqrtf4 __msys_rsqrtf4
#define _sincosf4 __msys_sincosf4
#define _sinf4 __msys_sinf4
#define _sqrtf4 __msys_sqrtf4
#define _tanf4 __msys_tanf4
#define _truncf4 __msys_truncf4

#include <simdmath.h>

#undef _acosf4
#undef _asinf4
#undef _atan2f4
#undef _atanf4
#undef _cbrtf4
#undef _ceilf4
#undef _copysignf4
#undef _cosf4
#undef _divf4
#undef _exp2f4
#undef _expf4
#undef _expm1f4
#undef _fabsf4
#undef _fdimf4
#undef _floorf4
#undef _fmaf4
#undef _fmaxf4
#undef _fminf4
#undef _fmodf4
#undef _frexpf4
#undef _hypotf4
#undef _ilogbf4
#undef _ldexpf4
#undef _log10f4
#undef _log1pf4
#undef _log2f4
#undef _logbf4
#undef _logf4
#undef _modff4
#undef _negatef4
#undef _powf4
#undef _recipf4
#undef _remainderf4
#undef _rsqrtf4
#undef _sincosf4
#undef _sinf4
#undef _sqrtf4
#undef _tanf4
#undef _truncf4

/* ---- A2: underscore accurate vector twins, out-of-line ---- */
vector float _acosf4(vector float x) { return __msys_acosf4(x); }
vector float _asinf4(vector float x) { return __msys_asinf4(x); }
vector float _atan2f4(vector float y, vector float x) { return __msys_atan2f4(y, x); }
vector float _atanf4(vector float x) { return __msys_atanf4(x); }
vector float _cbrtf4(vector float x) { return __msys_cbrtf4(x); }
vector float _ceilf4(vector float x) { return __msys_ceilf4(x); }
vector float _copysignf4(vector float x, vector float y) { return __msys_copysignf4(x, y); }
vector float _cosf4(vector float x) { return __msys_cosf4(x); }
vector float _divf4(vector float x, vector float y) { return __msys_divf4(x, y); }
vector float _exp2f4(vector float x) { return __msys_exp2f4(x); }
vector float _expf4(vector float x) { return __msys_expf4(x); }
vector float _expm1f4(vector float x) { return __msys_expm1f4(x); }
vector float _fabsf4(vector float x) { return __msys_fabsf4(x); }
vector float _fdimf4(vector float x, vector float y) { return __msys_fdimf4(x, y); }
vector float _floorf4(vector float x) { return __msys_floorf4(x); }
vector float _fmaf4(vector float x, vector float y, vector float z) { return __msys_fmaf4(x, y, z); }
vector float _fmaxf4(vector float x, vector float y) { return __msys_fmaxf4(x, y); }
vector float _fminf4(vector float x, vector float y) { return __msys_fminf4(x, y); }
vector float _fmodf4(vector float x, vector float y) { return __msys_fmodf4(x, y); }
vector float _frexpf4(vector float x, vector signed int *e) { return __msys_frexpf4(x, e); }
vector float _hypotf4(vector float x, vector float y) { return __msys_hypotf4(x, y); }
vector signed int _ilogbf4(vector float x) { return __msys_ilogbf4(x); }
vector float _ldexpf4(vector float x, vector signed int e) { return __msys_ldexpf4(x, e); }
vector float _log10f4(vector float x) { return __msys_log10f4(x); }
vector float _log1pf4(vector float x) { return __msys_log1pf4(x); }
vector float _log2f4(vector float x) { return __msys_log2f4(x); }
vector float _logbf4(vector float x) { return __msys_logbf4(x); }
vector float _logf4(vector float x) { return __msys_logf4(x); }
vector float _modff4(vector float x, vector float *iptr) { return __msys_modff4(x, iptr); }
vector float _negatef4(vector float x) { return __msys_negatef4(x); }
vector float _powf4(vector float x, vector float y) { return __msys_powf4(x, y); }
vector float _recipf4(vector float x) { return __msys_recipf4(x); }
vector float _remainderf4(vector float x, vector float y) { return __msys_remainderf4(x, y); }
vector float _rsqrtf4(vector float x) { return __msys_rsqrtf4(x); }
void _sincosf4(vector float x, vector float *s, vector float *c) { __msys_sincosf4(x, s, c); }
vector float _sinf4(vector float x) { return __msys_sinf4(x); }
vector float _sqrtf4(vector float x) { return __msys_sqrtf4(x); }
vector float _tanf4(vector float x) { return __msys_tanf4(x); }
vector float _truncf4(vector float x) { return __msys_truncf4(x); }
