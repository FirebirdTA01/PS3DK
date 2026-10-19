/* SPU late-combine regression fixture (t_lc-spu-fix-a) — SI REPRODUCER.
 *
 * Narrow part: low 32 bits of the 64-bit sum accumulator.
 * Big-endian: low int of a byte-0 quadword-slotted 64-bit value = bytes 4-7.
 * A bare lqd needs it at bytes 0-3 ((4-4) & 15 = 0).  4 != 0 -> miscompile.
 * (This is the sp+36 = slot+4 case in the root-cause report.)
 *
 * 56 live values (> 48 SPU callee-saved registers, $80-$127) are kept
 * across clobber() to force local-store spills and a reload that
 * late_combine can fold.  clobber() is an extern; it is NOT defined here.
 */

extern void clobber (void);
extern volatile unsigned long long g_arr[56];

int
f_si (void)
{
  unsigned long long v[56];
  unsigned long long s = 0;
  int i;
  for (i = 0; i < 56; i++)
    v[i] = g_arr[i];
  clobber ();   /* 56 > 48 callee-saved SPU regs -> must spill */
  for (i = 0; i < 56; i++)
    s += v[i];
  return (int) s;
}
