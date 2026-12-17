#!/usr/bin/env python3
"""Arithmetic on fixed numbers is done at build time, and an addition of a
vector with one component that is not 0 adds only that component.

usage: fp_fixed_zero_check.py COMPILER
Each case: the number of instructions, and the colour against the same
formula calculated here for several inputs (all numbers are exact in binary32)."""
import os
import pathlib
import subprocess
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import fp_eval
from fp_sources import instructions, ucode_words

HEAD = 'float4 main(float4 t : TEXCOORD0, float4 u : TEXCOORD1, uniform sampler2D m : TEXUNIT0) : COLOR { '
def TEXTURE(unit, s, t):   # stands for every texture: shows the coordinate it was read at
    return [s, t, s + 2.0 * t, 1.0]


# name: (body, instructions at most, colour)
CASES = {
    'sum_of_weights': ('float s = 0.25; s += 0.5; s += 1.25; s += 2.0; return t * s;', 1,
                       lambda t, u: [x * 4.0 for x in t]),
    'product_and_quotient': ('float s = (3.0 * 0.5 - 1.0) / 2.0; return t * -s;', 1,
                             lambda t, u: [x * -0.25 for x in t]),
    'vector_sum': ('float4 s = float4(1, 2, 3, 4) + float4(0.5, 0.5, 0.5, 0.5); return t * s;', 1,
                   lambda t, u: [x * k for x, k in zip(t, (1.5, 2.5, 3.5, 4.5))]),
    'add_zero_y': ('float2 a = t.xy + float2(t.z * t.w, 0); return a.xyxy;', None,
                   lambda t, u: [t[0] + t[2] * t[3], t[1]] * 2),
    'add_zero_x': ('float2 a = float2(0, t.z * t.w) + t.xy; return a.xyxy;', None,
                   lambda t, u: [t[0], t[1] + t[2] * t[3]] * 2),
    'subtract_zero': ('float2 a = t.xy - float2(t.z * t.w, 0); return a.xyxy;', None,
                      lambda t, u: [t[0] - t[2] * t[3], t[1]] * 2),
    'subtract_from_zero': ('float2 a = float2(t.z * t.w, 0) - t.xy; return a.xyxy;', None,
                           lambda t, u: [t[2] * t[3] - t[0], -t[1]] * 2),
    'coordinate': ('return tex2D(m, t.xy + float2(t.z * t.w, 0));', 3,
                   lambda t, u: TEXTURE(0, t[0] + t[2] * t[3], t[1])),
    'coordinate_minus': ('return tex2D(m, t.xy - float2(0, t.z * t.w));', 3,
                         lambda t, u: TEXTURE(0, t[0], t[1] - t[2] * t[3])),
    'two_readers': ('float2 o = float2(t.z * t.w, 0); return float4(t.xy + o, t.xy - o);', None,
                    lambda t, u: [t[0] + t[2] * t[3], t[1], t[0] - t[2] * t[3], t[1]]),
    'other_input': ('float2 a = t.xy + float2(u.z * 2, 0); return a.xyxy;', None,
                    lambda t, u: [t[0] + u[2] * 2, t[1]] * 2),
    'not_zero': ('float2 a = t.xy + float2(t.z * t.w, 0.5); return a.xyxy;', None,
                 lambda t, u: [t[0] + t[2] * t[3], t[1] + 0.5] * 2),
    'divide_by_zero': ('float z = 1.0 - 1.0; return t.x > 64.0 ? t / z : t;', None, lambda t, u: t),
}
# the same calculation written so that nothing has to be left out
PLAIN = {'add_zero_y': 'float2 a = float2(t.x + t.z * t.w, t.y); return a.xyxy;',
         'add_zero_x': 'float2 a = float2(t.x, t.y + t.z * t.w); return a.xyxy;',
         'subtract_zero': 'float2 a = float2(t.x - t.z * t.w, t.y); return a.xyxy;'}
INPUTS = [([1.0, 2.0, 3.0, 0.5], [0.25, 0.5, -1.0, 2.0]), ([-0.5, 0.25, 2.0, -2.0], [1.0, 1.0, 4.0, 1.0]),
          ([0.0, 8.0, -0.125, 4.0], [0.0, -2.0, 0.5, 0.0])]


def build(compiler, body):
    # every step on finished programs, also in programs too short to gain from them
    env = dict(os.environ, RSX_FP_COPIES='63')
    with tempfile.TemporaryDirectory() as tmp:
        src, out = pathlib.Path(tmp) / 's.cg', pathlib.Path(tmp) / 's.fpo'
        src.write_text(HEAD + body + ' }\n')
        r = subprocess.run([compiler, '-p', 'sce_fp_rsx', '--emit-container', str(out), str(src)],
                           capture_output=True, text=True, timeout=60, env=env)
        if r.returncode or not out.exists():
            raise SystemExit('FAIL: did not compile: %s: %s' % (body, r.stderr.strip()))
        return out.read_bytes()


def main():
    compiler, errors = sys.argv[1], []
    for name, (body, most, colour) in CASES.items():
        blob = build(compiler, body)
        n = len(list(instructions(ucode_words(blob))))
        if name in PLAIN:
            most = len(list(instructions(ucode_words(build(compiler, PLAIN[name])))))
        if most is not None and n > most:
            errors.append('%s: %d instructions, at most %d expected' % (name, n, most))
        for t, u in INPUTS:
            try:
                got = fp_eval.evaluate(blob, {'TEX0': t, 'TEX1': u}, texture=TEXTURE)
            except fp_eval.Unmodelled as e:
                errors.append('%s: not calculated: %s' % (name, e))
                break
            if list(got) != list(colour(t, u)):
                errors.append('%s: %r gives %r, not %r' % (name, t, got, colour(t, u)))
        print('%s: %d instructions' % (name, n))
    for e in errors:
        print('FAIL: ' + e)
    print('fp-fixed-zero: ' + ('FAIL' if errors else 'PASS'))
    return 1 if errors else 0


if __name__ == '__main__':
    sys.exit(main())
