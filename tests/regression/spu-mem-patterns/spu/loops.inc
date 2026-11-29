/* spu-mem-patterns: the copy, move and clear loops under test, compiled twice
 * (loops_off.c / loops_on.c) with -ftree-loop-distribute-patterns forced off
 * and on, under the names off_* and on_*.  Each loop is the plain C a user
 * writes; whether it stays a loop or becomes a mem* call is the compiler's
 * choice and is what the row measures.  Every function is noinline and in its
 * own translation unit, so the harness cannot fold the lengths.
 *
 * Typed loops take pointers to objects of their own type only (see main.c):
 * no misaligned typed access and no aliasing through another type.
 */
#include <stddef.h>
#include <stdint.h>
#include <spu_intrinsics.h>

typedef vector unsigned int mp_qword;

#define MP_NOINLINE __attribute__((noinline, used))

/* restrict: no overlap, so a call can only be memcpy */
MP_NOINLINE void MP_NAME(copy_u8)(uint8_t *restrict d, const uint8_t *restrict s, size_t n)
{
    for (size_t i = 0; i < n; i++)
        d[i] = s[i];
}

/* may overlap: forward element-by-element copy semantics (the reference
 * follows the same semantics for both overlap directions) */
MP_NOINLINE void MP_NAME(move_u8)(uint8_t *d, const uint8_t *s, size_t n)
{
    for (size_t i = 0; i < n; i++)
        d[i] = s[i];
}

MP_NOINLINE void MP_NAME(clear_u8)(uint8_t *d, size_t n)
{
    for (size_t i = 0; i < n; i++)
        d[i] = 0;
}

MP_NOINLINE void MP_NAME(fill_u8)(uint8_t *d, int c, size_t n)
{
    for (size_t i = 0; i < n; i++)
        d[i] = (uint8_t)c;
}

MP_NOINLINE void MP_NAME(copy_u32)(uint32_t *restrict d, const uint32_t *restrict s, size_t n)
{
    for (size_t i = 0; i < n; i++)
        d[i] = s[i];
}

MP_NOINLINE void MP_NAME(clear_u32)(uint32_t *d, size_t n)
{
    for (size_t i = 0; i < n; i++)
        d[i] = 0;
}

MP_NOINLINE void MP_NAME(copy_qw)(mp_qword *restrict d, const mp_qword *restrict s, size_t n)
{
    for (size_t i = 0; i < n; i++)
        d[i] = s[i];
}

MP_NOINLINE void MP_NAME(clear_qw)(mp_qword *d, size_t n)
{
    for (size_t i = 0; i < n; i++)
        d[i] = (mp_qword){0, 0, 0, 0};
}
