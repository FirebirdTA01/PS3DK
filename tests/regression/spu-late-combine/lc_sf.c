/* SPU late-combine regression fixture (t_lc-spu-fix-a).
 *
 * Keeps a 64-bit value live across clobber() and returns its low 32 bits,
 * reinterpreted as a float.  clobber() is an extern; it is NOT defined in
 * this file.
 *
 * Per README rule (2), the expected byte offset of a 4-byte narrow part
 * inside its 16-byte SPU quadword slot is (4-4) & 15 == 0, i.e. byte 0 of
 * the quadword.
 */

extern void clobber (void);

float
f_sf (unsigned long long b)
{
  union { unsigned int i; float f; } u;
  clobber ();
  u.i = (unsigned int) b;
  return u.f;
}
