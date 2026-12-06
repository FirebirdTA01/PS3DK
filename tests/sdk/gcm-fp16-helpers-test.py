#!/usr/bin/env python3
"""cellGcmGetFloatToHalf / cellGcmGetHalfToFloat / cellGcmSwap16Float32 (cell/gcm.h),
checked exhaustively on the host against an independent reference.

The three definitions are extracted from sdk/include/cell/gcm.h into a host C
program, which compares:
  - every finite half (63488 patterns) decoded, against m * 2^(e-25) computed
    with ldexp (exact in double), sign included;
  - EVERY finite float bit pattern (2^32 minus Inf/NaN) encoded, against the
    documented contract plus the measured rounding: truncate toward zero,
    magnitudes below 2^-14 give 0x0000 (unsigned), above 65504 clamp to
    +-65504; the reference uses frexp, not bit manipulation;
  - Swap16 on 65536 patterns.
A self-check plants a round-to-nearest encoder and requires the comparison to
fail.  Needs a host C compiler (cc, or $CC).

usage: gcm-fp16-helpers-test.py
"""
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

root = Path(__file__).resolve().parents[2]
hdr = (root / 'sdk/include/cell/gcm.h').read_text(encoding='utf-8')


def extract(name):
    m = re.search(r'static inline \w+ ' + name + r'\(', hdr)
    if not m:
        sys.exit(f'gcm-fp16-helpers-test: {name} not found in cell/gcm.h')
    i = hdr.index('{', m.end())
    depth, j = 1, i + 1
    while depth:
        depth += {'{': 1, '}': -1}.get(hdr[j], 0)
        j += 1
    return hdr[m.start():j]


FUNCS = '\n\n'.join(extract(n) for n in ('cellGcmGetFloatToHalf', 'cellGcmGetHalfToFloat', 'cellGcmSwap16Float32'))
CHECK = r'''
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
FUNCS_HERE
static uint32_t fb(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
static float bf(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }
static uint16_t ref_enc(float x)
{
    double a = fabs((double)x);
    uint16_t s = signbit(x) ? 0x8000 : 0;
    if (a < ldexp(1.0, -14)) return 0;
    if (a > 65504.0) return (uint16_t)(s | 0x7bff);
    int e; double m = frexp(a, &e);            /* a = m * 2^e, 0.5 <= m < 1 */
    e -= 1; m *= 2.0;                          /* 1 <= m < 2 */
    unsigned mant = (unsigned)floor((m - 1.0) * 1024.0);
    return (uint16_t)(s | ((unsigned)(e + 15) << 10) | mant);
}
int main(void)
{
    unsigned long long bad = 0, n = 0;
    for (uint32_t h = 0; h < 65536; h++) {
        unsigned e = (h >> 10) & 31, m = h & 1023;
        if (e == 31) continue;
        double v = e ? ldexp(1024.0 + m, (int)e - 25) : ldexp((double)m, -24);
        if (h & 0x8000) v = -v;
        float got = cellGcmGetHalfToFloat((uint16_t)h);
        if ((double)got != v || !!signbit(got) != !!signbit(v)) { if (bad++ < 3) printf("HALF %04x got %08x\n", (unsigned)h, (unsigned)fb(got)); }
        n++;
    }
    printf("half->float: %llu of %llu exact\n", n - bad, n);
    unsigned long long fbad = 0, fn = 0;
    uint32_t u = 0;
    do {
        if (((u >> 23) & 0xff) != 0xff) {
            float x = bf(u);
            uint16_t got = cellGcmGetFloatToHalf(x), want = PLANT(x);
            if (got != want && fbad++ < 3) printf("FLOAT %08x got %04x want %04x\n", (unsigned)u, got, want);
            fn++;
        }
    } while (++u != 0);
    printf("float->half: %llu of %llu as specified\n", fn - fbad, fn);
    unsigned long long sbad = 0;
    for (uint32_t i = 0; i < 65536; i++) {
        uint32_t w = i * 0x9e3779b1u;
        if (fb(cellGcmSwap16Float32(bf(w))) != ((w << 16) | (w >> 16))) sbad++;
    }
    printf("swap16: %llu mismatches\n", sbad);
    return (bad || fbad || sbad) ? 1 : 0;
}
'''
NEAREST = r'''
static uint16_t planted(float x)    /* round to nearest instead of truncating: must be caught */
{
    double a = fabs((double)x);
    uint16_t s = signbit(x) ? 0x8000 : 0;
    if (a < ldexp(1.0, -14)) return 0;
    if (a > 65504.0) return (uint16_t)(s | 0x7bff);
    int e; double m = frexp(a, &e); e -= 1; m *= 2.0;
    unsigned mant = (unsigned)floor((m - 1.0) * 1024.0 + 0.5);
    if (mant == 1024) { mant = 0; e++; }
    if (e > 15) return (uint16_t)(s | 0x7bff);
    return (uint16_t)(s | ((unsigned)(e + 15) << 10) | mant);
}
'''


def run(plant):
    src = CHECK.replace('FUNCS_HERE', FUNCS + (NEAREST if plant else '')).replace('PLANT(x)', 'planted(x)' if plant else 'ref_enc(x)')
    with tempfile.TemporaryDirectory() as t:
        c, exe = Path(t) / 'fp16.c', Path(t) / 'fp16'
        c.write_text(src, encoding='utf-8')
        cc = os.environ.get('CC', 'cc')
        b = subprocess.run([cc, '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror', '-Wno-unused-function', str(c), '-o', str(exe), '-lm'],
                           capture_output=True, text=True)
        if b.returncode:
            sys.exit('gcm-fp16-helpers-test: compile failed\n' + b.stderr)
        r = subprocess.run([str(exe)], capture_output=True, text=True)
        return r.returncode, r.stdout


rc, out = run(False)
print(out, end='')
print(('  PASS' if rc == 0 else '  FAIL') + ' the helpers match the specification exhaustively')
prc, pout = run(True)
print(('  PASS' if prc != 0 else '  FAIL') + ' self-check: a planted round-to-nearest reference is told apart')
ok = rc == 0 and prc != 0
print('gcm-fp16-helpers-test: ' + ('PASS' if ok else 'FAIL'))
sys.exit(0 if ok else 1)
