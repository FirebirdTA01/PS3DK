/*
 * hello-ppu-libm-sysnames - sample-internal declarations shared between the
 * two translation units.  Not installed; not part of the SDK.
 *
 * The sample is two TUs on purpose:
 *
 *   - main.c includes <simdmath.h> (and <libm_sysnames.h>).  It computes the
 *     reference value of every checked name through the <simdmath.h> static
 *     inline (A1/A2) or the newlib / archive function (A1b/A3), stores them in
 *     the msys_ref_* arrays below, and runs the A1b/A3 bit-exact checks.
 *
 *   - extern_a1a2.c does NOT include <simdmath.h> or <libm_sysnames.h>.  It
 *     declares the 60 A1/A2 names `extern` itself — the way code built against
 *     the system C maths library sees them — calls them, and compares each
 *     result, lane for lane and bit for bit, against the msys_ref_* array that
 *     main.c filled from the <simdmath.h> inline.  Because the archive's bodies
 *     ARE those inlines, the two must agree exactly; a mismatch is a real
 *     failure.  This TU is what forces the 60 external symbols, proving the
 *     archive provides them (a simdmath-including TU would not: the header's
 *     static inline wins over the archive member, C11 6.2.2p5).
 *
 * The msys_failures / msys_checks counters are owned by main.c and incremented
 * by both TUs.
 */
#ifndef HELLO_LIBM_SYSNAMES_INTERNAL_H
#define HELLO_LIBM_SYSNAMES_INTERNAL_H

#include <altivec.h>
#include <stdint.h>
#include <string.h>

/* The bits of one 32-bit lane.  Copied with memcpy: reading a vector through
 * a uint32_t pointer breaks the aliasing rule, and GCC -O3 then compares
 * values that were never stored. */
static inline uint32_t msys_lane(const void *vec, int lane)
{
    uint32_t bits;
    memcpy(&bits, (const char *)vec + 4 * lane, sizeof bits);
    return bits;
}

/* Counters owned by main.c. */
extern int msys_failures;
extern int msys_checks;

/* Inputs shared by both TUs so the extern and inline results are of the same
 * expression.  Chosen so every function is in its documented domain. */
extern const vector float msys_xv;   /* {0.25, 0.5, -0.5, 0.75} one-arg input */
extern const vector float msys_ya;   /* {0.5, -0.5, 0.25, 0.75} two-arg first  */
extern const vector float msys_yb;   /* {0.5, 0.5, -0.25, -0.75} two-arg second */
extern const vector signed int msys_ei; /* {2, 3, -1, 4} integer second arg */

/* ---- A1 reference values, computed by main.c through the <simdmath.h>
 * static inline (the un-underscored f4fast forms).  Indexed to match the
 * extern_a1a2.c tables. ---- */
extern vector float msys_ref_a1_one[17][4];  /* acosf4fast … tanf4fast, one-arg */
extern vector float msys_ref_a1_two[3][4];   /* atan2f4fast divf4fast powf4fast */
extern vector float msys_ref_a1_sin[4];      /* sincosf4fast sin lanes */
extern vector float msys_ref_a1_cos[4];      /* sincosf4fast cos lanes */

/* ---- A2 reference values, computed by main.c through the <simdmath.h>
 * static inline (the underscore accurate twins). ---- */
extern vector float msys_ref_a2_one[23][4];  /* _acosf4 … _truncf4, one-arg */
extern vector float msys_ref_a2_two[10][4];  /* _atan2f4 … _remainderf4 */
extern vector float msys_ref_a2_fma[4];      /* _fmaf4 */
extern vector signed int msys_ref_a2_frexp_e[4];
extern vector float msys_ref_a2_frexp_m[4];
extern vector float msys_ref_a2_modf_frac[4];   /* _modff4 return (fraction) */
extern vector float msys_ref_a2_modf_iptr[4];   /* _modff4 stored integral part */
extern vector float msys_ref_a2_ldexp[4];
extern vector signed int msys_ref_a2_ilogb[4];
extern vector float msys_ref_a2_sincos_sin[4];
extern vector float msys_ref_a2_sincos_cos[4];

void extern_a1a2_check(void);
void extern_g4_check(void);

#endif /* HELLO_LIBM_SYSNAMES_INTERNAL_H */