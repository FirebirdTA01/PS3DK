/* SPU late-combine regression fixture (t_lc-spu-fix-a).
 *
 * Keeps a 16-byte value (two doubles) live across clobber() and returns
 * its low double.  clobber() is an extern; it is NOT defined in this file.
 *
 * Per README rule (2), the expected byte offset of an 8-byte narrow part
 * (the (addr & 15) == 4 - size rule is special-cased for size 8) is 0,
 * i.e. byte 0 of the quadword.
 */

extern void clobber (void);

double
f_df (unsigned long long lo, unsigned long long hi)
{
  unsigned long long w[2] = { lo, hi };
  union { unsigned long long i; double d; } u;
  clobber ();
  u.i = w[0];
  return u.d;
}
