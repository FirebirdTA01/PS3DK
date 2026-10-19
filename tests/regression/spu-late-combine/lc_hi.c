/* SPU late-combine regression fixture (t_lc-spu-fix-a).
 *
 * Keeps a 64-bit value live across clobber() and returns its low 16 bits
 * as a short.  clobber() is an extern; it is NOT defined in this file.
 *
 * Per README rule (2), the expected byte offset of a 2-byte narrow part
 * inside its 16-byte SPU quadword slot is (4-2) & 15 == 2, i.e. byte 2 of
 * the quadword.
 */

extern void clobber (void);

short
f_hi (unsigned long long b)
{
  clobber ();
  return (short) b;
}
