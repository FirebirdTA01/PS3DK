/* SPU late-combine regression fixture (t_lc-spu-fix-a) — DF REPRODUCER (8-byte).
 *
 * w[2] is a 16-byte value (one SPU quadword slot):
 *   w[0] = bytes 0-7 of the slot (low half)
 *   w[1] = bytes 8-15 of the slot (high half)
 *
 * The narrow part being tested is w[1], reinterpreted as a double
 * (bytes 8-15, offset 8).  A bare lqd needs the 8-byte narrow part at
 * byte offset 0.  8 != 0 -> a bare lqd here is WRONG: 8-byte REPRODUCER.
 *
 * Both halves are used after clobber() (w[0] ^ w[1]) to keep the 16-byte
 * slot live.  56 live values force local-store spills.
 * clobber() is an extern; it is NOT defined in this file.
 */

extern void clobber (void);
extern volatile unsigned long long g_arr[56];

double
f_df_hi (void)
{
  unsigned long long v[54];
  unsigned long long w[2];
  unsigned long long s = 0;
  union { unsigned long long i; double d; } u;
  int i;
  for (i = 0; i < 54; i++)
    v[i] = g_arr[i];
  w[0] = g_arr[54];
  w[1] = g_arr[55];
  clobber ();   /* 56 live values > 48 callee-saved SPU regs -> must spill */
  for (i = 0; i < 54; i++)
    s += v[i];
  u.i = (w[0] ^ w[1]) ^ s;
  return u.d;
}
