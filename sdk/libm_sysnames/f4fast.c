/* f4fast.c — out-of-line copies of the system library's vector float4
 * "fast" math forms and their underscore twins.
 *
 * The fast forms promise at most reduced accuracy; our libsimdmath already
 * ships the same forms as static inlines in <simdmath.h> (the f4fast group)
 * and <simdmath/fastf4.h> (the __fm_ layer beneath them).  This file defines
 * the same functions as out-of-line external symbols so that code written
 * against the system library's exported names links against libm_sysnames.a
 * without needing the inline headers.
 *
 * Clean room: the bodies are OUR existing libsimdmath inlines, reached through
 * the public <simdmath.h> interface.  Nothing is copied from any other
 * library.  The documented per-function domains and accuracies therefore carry
 * over unchanged.
 *
 * Mechanism (A1, the un-underscored names): each public name is #defined to a
 * private __inl_ alias BEFORE <simdmath.h> is included, so the header's own
 * static inline definition is compiled under the private name; the #undef
 * restores the public name, and the out-of-line definition below provides the
 * external symbol by calling the private inline.  A user file that includes
 * <simdmath.h> and calls acosf4fast() still gets the header's static inline
 * (which the compiler prefers over the archive member), so there is no ODR
 * clash and no behaviour change for existing code.
 *
 * The underscore twins (A1b) are thin out-of-line wrappers over the
 * un-underscored definitions in this same file.
 */

/* ---- A1: un-underscored f4fast forms, out-of-line copies of the inlines ---- */

#define acosf4fast   __inl_acosf4fast
#define asinf4fast   __inl_asinf4fast
#define atan2f4fast  __inl_atan2f4fast
#define atanf4fast   __inl_atanf4fast
#define cbrtf4fast   __inl_cbrtf4fast
#define cosf4fast    __inl_cosf4fast
#define divf4fast    __inl_divf4fast
#define exp2f4fast   __inl_exp2f4fast
#define expf4fast    __inl_expf4fast
#define expm1f4fast  __inl_expm1f4fast
#define log10f4fast  __inl_log10f4fast
#define log1pf4fast  __inl_log1pf4fast
#define log2f4fast   __inl_log2f4fast
#define logf4fast    __inl_logf4fast
#define powf4fast    __inl_powf4fast
#define recipf4fast  __inl_recipf4fast
#define rsqrtf4fast  __inl_rsqrtf4fast
#define sincosf4fast __inl_sincosf4fast
#define sinf4fast    __inl_sinf4fast
#define sqrtf4fast   __inl_sqrtf4fast
#define tanf4fast    __inl_tanf4fast

#include <simdmath.h>

#undef acosf4fast
#undef asinf4fast
#undef atan2f4fast
#undef atanf4fast
#undef cbrtf4fast
#undef cosf4fast
#undef divf4fast
#undef exp2f4fast
#undef expf4fast
#undef expm1f4fast
#undef log10f4fast
#undef log1pf4fast
#undef log2f4fast
#undef logf4fast
#undef powf4fast
#undef recipf4fast
#undef rsqrtf4fast
#undef sincosf4fast
#undef sinf4fast
#undef sqrtf4fast
#undef tanf4fast

vector float acosf4fast(vector float x)   { return __inl_acosf4fast(x); }
vector float asinf4fast(vector float x)   { return __inl_asinf4fast(x); }
vector float atan2f4fast(vector float y, vector float x) { return __inl_atan2f4fast(y, x); }
vector float atanf4fast(vector float x)   { return __inl_atanf4fast(x); }
vector float cbrtf4fast(vector float x)   { return __inl_cbrtf4fast(x); }
vector float cosf4fast(vector float x)    { return __inl_cosf4fast(x); }
vector float divf4fast(vector float n, vector float d) { return __inl_divf4fast(n, d); }
vector float exp2f4fast(vector float x)   { return __inl_exp2f4fast(x); }
vector float expf4fast(vector float x)    { return __inl_expf4fast(x); }
vector float expm1f4fast(vector float x)  { return __inl_expm1f4fast(x); }
vector float log10f4fast(vector float x)  { return __inl_log10f4fast(x); }
vector float log1pf4fast(vector float x)  { return __inl_log1pf4fast(x); }
vector float log2f4fast(vector float x)   { return __inl_log2f4fast(x); }
vector float logf4fast(vector float x)    { return __inl_logf4fast(x); }
vector float powf4fast(vector float x, vector float y) { return __inl_powf4fast(x, y); }
vector float recipf4fast(vector float x)  { return __inl_recipf4fast(x); }
vector float rsqrtf4fast(vector float x)  { return __inl_rsqrtf4fast(x); }
void sincosf4fast(vector float x, vector float *s, vector float *c) { __inl_sincosf4fast(x, s, c); }
vector float sinf4fast(vector float x)    { return __inl_sinf4fast(x); }
vector float sqrtf4fast(vector float x)   { return __inl_sqrtf4fast(x); }
vector float tanf4fast(vector float x)    { return __inl_tanf4fast(x); }

/* ---- A1b: underscore twins, thin over the un-underscored definitions ---- */

vector float _acosf4fast(vector float x)   { return acosf4fast(x); }
vector float _asinf4fast(vector float x)   { return asinf4fast(x); }
vector float _atan2f4fast(vector float y, vector float x) { return atan2f4fast(y, x); }
vector float _atanf4fast(vector float x)   { return atanf4fast(x); }
vector float _cbrtf4fast(vector float x)   { return cbrtf4fast(x); }
vector float _cosf4fast(vector float x)    { return cosf4fast(x); }
vector float _divf4fast(vector float n, vector float d) { return divf4fast(n, d); }
vector float _exp2f4fast(vector float x)   { return exp2f4fast(x); }
vector float _expf4fast(vector float x)    { return expf4fast(x); }
vector float _expm1f4fast(vector float x)  { return expm1f4fast(x); }
vector float _log10f4fast(vector float x)  { return log10f4fast(x); }
vector float _log1pf4fast(vector float x)  { return log1pf4fast(x); }
vector float _log2f4fast(vector float x)   { return log2f4fast(x); }
vector float _logf4fast(vector float x)    { return logf4fast(x); }
vector float _powf4fast(vector float x, vector float y) { return powf4fast(x, y); }
vector float _recipf4fast(vector float x)  { return recipf4fast(x); }
vector float _rsqrtf4fast(vector float x)  { return rsqrtf4fast(x); }
void _sincosf4fast(vector float x, vector float *s, vector float *c) { sincosf4fast(x, s, c); }
vector float _sinf4fast(vector float x)    { return sinf4fast(x); }
vector float _sqrtf4fast(vector float x)   { return sqrtf4fast(x); }
vector float _tanf4fast(vector float x)    { return tanf4fast(x); }
