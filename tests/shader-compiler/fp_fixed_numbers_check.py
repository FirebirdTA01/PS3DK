#!/usr/bin/env python3
"""Arithmetic on fixed numbers is done at build time.

usage: fp_fixed_numbers_check.py COMPILER
Each case: the number of instructions, and the colour against the same
formula calculated here for several inputs (all numbers are exact in binary32)."""
import pathlib
import subprocess
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import fp_eval
from fp_sources import instructions, ucode_words

HEAD = 'float4 main(float4 t : TEXCOORD0, float4 u : TEXCOORD1) : COLOR { '
# name: (body, instructions at most, colour)
CASES = {
    'sum_of_weights': ('float s = 0.25; s += 0.5; s += 1.25; s += 2.0; return t * s;', 1,
                       lambda t, u: [x * 4.0 for x in t]),
    'product_and_quotient': ('float s = (3.0 * 0.5 - 1.0) / 2.0; return t * -s;', 1,
                             lambda t, u: [x * -0.25 for x in t]),
    'vector_sum': ('float4 s = float4(1, 2, 3, 4) + float4(0.5, 0.5, 0.5, 0.5); return t * s;', 1,
                   lambda t, u: [x * k for x, k in zip(t, (1.5, 2.5, 3.5, 4.5))]),
    'divide_by_zero': ('float z = 1.0 - 1.0; return t.x > 64.0 ? t / z : t;', None, lambda t, u: t),
}
INPUTS = [([1.0, 2.0, 3.0, 0.5], [0.25, 0.5, -1.0, 2.0]), ([-0.5, 0.25, 2.0, -2.0], [1.0, 1.0, 4.0, 1.0]),
          ([0.0, 8.0, -0.125, 4.0], [0.0, -2.0, 0.5, 0.0])]


def build(compiler, body):
    with tempfile.TemporaryDirectory() as tmp:
        src, out = pathlib.Path(tmp) / 's.cg', pathlib.Path(tmp) / 's.fpo'
        src.write_text(HEAD + body + ' }\n')
        r = subprocess.run([compiler, '-p', 'sce_fp_rsx', '--emit-container', str(out), str(src)],
                           capture_output=True, text=True, timeout=60)
        if r.returncode or not out.exists():
            raise SystemExit('FAIL: did not compile: %s: %s' % (body, r.stderr.strip()))
        return out.read_bytes()


def main():
    compiler, errors = sys.argv[1], []
    for name, (body, most, colour) in CASES.items():
        blob = build(compiler, body)
        n = len(list(instructions(ucode_words(blob))))
        if most is not None and n > most:
            errors.append('%s: %d instructions, at most %d expected' % (name, n, most))
        for t, u in INPUTS:
            try:
                got = fp_eval.evaluate(blob, {'TEX0': t, 'TEX1': u})
            except fp_eval.Unmodelled as e:
                errors.append('%s: not calculated: %s' % (name, e))
                break
            if list(got) != list(colour(t, u)):
                errors.append('%s: %r gives %r, not %r' % (name, t, got, colour(t, u)))
        print('%s: %d instructions' % (name, n))
    for e in errors:
        print('FAIL: ' + e)
    print('fp-fixed-numbers: ' + ('FAIL' if errors else 'PASS'))
    return 1 if errors else 0


if __name__ == '__main__':
    sys.exit(main())
