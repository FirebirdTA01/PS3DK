/* SPU late-combine regression fixture (t_lc-spu-fix-a).
 *
 * Keeps a 64-bit value live across clobber() and returns its low 8 bits as
 * a signed char.  clobber() is an extern; it is NOT defined in this file.
 *
 * Per README rule (2), the expected byte offset of a 1-byte narrow part
 * inside its 16-byte SPU quadword slot is (4-1) & 15 == 3, i.e. byte 3 of
 * the quadword.
 */

extern void clobber (void);

signed char
f_qi (unsigned long long b)
{
  clobber ();
  return (signed char) b;
}
