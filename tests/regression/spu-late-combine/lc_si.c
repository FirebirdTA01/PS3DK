/* SPU late-combine regression fixture (t_lc-spu-fix-a).
 *
 * Keeps a 64-bit value live across clobber() and returns its low 32 bits
 * as an int.  clobber() is an extern; it is NOT defined in this file.
 *
 * Per README rule (2), the expected byte offset of a 4-byte narrow part
 * inside its 16-byte SPU quadword slot is (4-4) & 15 == 0, i.e. byte 0 of
 * the quadword.
 */

extern void clobber (void);

int
f_si (unsigned long long b)
{
  clobber ();
  return (int) b;
}
