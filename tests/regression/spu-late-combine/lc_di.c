/* SPU late-combine regression fixture (t_lc-spu-fix-a) — DI CONTROL.
 *
 * w[2] is a 16-byte value (one SPU quadword slot):
 *   w[0] = bytes 0-7 of the slot (low half)
 *   w[1] = bytes 8-15 of the slot (high half)
 *
 * The narrow part being tested is w[0] (bytes 0-7, offset 0).
 * A bare lqd needs the 8-byte narrow part at byte offset 0.  0 == 0
 * -> a bare lqd here is CORRECT: this is a CONTROL, not a reproducer.
 *
 * Both halves are used after clobber() (w[0] ^ w[1]) to keep the 16-byte
 * slot live (otherwise w[1] is dead and the quadword spill disappears).
 *
 * 54 single values + w[2] = 56 live values (> 48 SPU callee-saved
 * registers, $80-$127), forcing local-store spills.
 * clobber() is an extern; it is NOT defined in this file.
 */

extern void clobber (void);
extern volatile unsigned long long g_arr[56];

long long
f_di (void)
{
  unsigned long long v[54];
  unsigned long long w[2];
  unsigned long long s = 0;
  int i;
  for (i = 0; i < 54; i++)
    v[i] = g_arr[i];
  w[0] = g_arr[54];
  w[1] = g_arr[55];
  clobber ();   /* 56 live values > 48 callee-saved SPU regs -> must spill */
  for (i = 0; i < 54; i++)
    s += v[i];
  return (long long)(w[0] ^ w[1] ^ s);
}
