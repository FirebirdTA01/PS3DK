"""A half select whose else value dies there is computed in that value's register.

`half4 r = p; if (c) r = q;` is a default write of p and a predicated move of
q.  When p is not read again the select takes p's half register over and the
default write, a self-copy, is left out - as for full-precision values.

Each row is judged by value on both sides of its condition and by its count
of unpredicated register-to-register MOVs, one of which is the program's
closing MOV of H0 onto itself.  The count is taken without the last step of the
back end (RSX_FP_COPIES=0), which takes out copies of any origin; the values are
judged with it and without it.  The keep rows need the select's copy: the
else value is read again, or is also what the select moves in, through another
swizzle.  The widened (full result, half else value) and saturated rows are
there for their values.  In the mixed rows a half value dies into a full
result while other full values are live: the half register's number must not
be taken as a full register's.
"""
import itertools
import os
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

from fp_eval import Unmodelled, evaluate
from fp_sources import TEMP, instructions, ucode_words


def f32(x):
    return struct.unpack('<f', struct.pack('<f', x))[0]


def clamp(x):
    return min(max(x, 0.0), 1.0)


P = lambda t, u: [a * b for a, b in zip(t, u)]
Q = lambda t, u: [a + b for a, b in zip(t, u)]


def chain(t, u):
    r = P(t, u)
    if t[0] > 0.5:
        r = Q(t, u)
    if t[1] > 0.5:
        r = [2 * v for v in r]
    return [v + 1 for v in r]


def live(t, u):
    p, q = P(t, u), Q(t, u)
    r = q if t[0] > 0.5 else p
    return [a * 2 + b for a, b in zip(r, p)]


def swizzled(t, u):
    p = P(t, u)
    r = [p[3], p[2], p[1], p[0]] if t[0] > 0.5 else p
    return [v + 1 for v in r]


def widened(t, u):
    r = Q(t, u) if t[0] > 0.5 else P(t, u)
    return [v + 1 for v in r]


def saturated(t, u):
    r = Q(t, u) if t[0] > 0.5 else P(t, u)
    return [clamp(v) + 1 for v in r]


def mixed_sum(t, u):
    f0 = P(t, u)
    return [(x - y) + (x + f) + f + 2 * x for x, y, f in zip(t, u, f0)]


def mixed_product(t, u):
    f1 = P(t, u)
    return [f + 2 * y + f * x + (x + y) for x, y, f in zip(t, u, f1)]


# half locals and a half result keep the arithmetic in half registers
HEAD = 'half4 a = t; half4 b = u; half4 p = a * b; half4 q = a + b; '
# name, body, copies allowed (inclusive range), expected colour
ROWS = [
    ('select', HEAD + 'half4 r = p; if (t.x > 0.5) r = q; return r + 1;', (1, 1), widened),
    ('chain', HEAD + 'half4 r = p; if (t.x > 0.5) r = q; if (t.y > 0.5) r = r * 2; return r + 1;', (1, 1), chain),
    ('keep_live', HEAD + 'half4 r = p; if (t.x > 0.5) r = q; return r * 2 + p;', (2, 9), live),
    ('keep_swizzled', HEAD + 'half4 r = p; if (t.x > 0.5) r = p.wzyx; return r + 1;', (2, 9), swizzled),
    ('widened', HEAD + 'float4 r = p; if (t.x > 0.5) r = q; return r + 1;', (0, 9), widened),
    ('saturated', HEAD + 'half4 r = saturate(t.x > 0.5 ? q : p); return r + 1;', (0, 9), saturated),
    ('mixed_sum', 'half4 a = t; half4 b = u; float4 f0 = t * b; half4 h1 = a - b; half4 h2 = a + a;'
                  ' float4 f3 = t + f0; return h1 + f3 + f0 + h2;', (0, 9), mixed_sum),
    ('mixed_product', 'half4 a = t; half4 b = u; half4 h0 = b + b; float4 f1 = t * b; float4 f2 = f1 * a;'
                      ' half4 h3 = a + b; return f1 + h0 + f2 + h3;', (0, 9), mixed_product),
]
MOV = 0x01


def copies(blob):
    n = 0
    for w, _ in instructions(ucode_words(blob)):
        always = (w[1] >> 18) & 7 == 7
        if (w[0] >> 24) & 0x3F == MOV and always and not (w[0] >> 30) & 1 and w[1] & 3 == TEMP:
            n += 1
    return n


def main():
    compiler = sys.argv[1]
    failures = 0
    with tempfile.TemporaryDirectory(prefix='fp-half-select-') as tmp:
        for (name, body, (low, high), expected), last_step in itertools.product(ROWS, (False, True)):
            env = {k: v for k, v in os.environ.items() if k != 'RSX_FP_COPIES'}
            if last_step:
                low, high = 0, high
            else:
                env['RSX_FP_COPIES'] = '0'
            src = Path(tmp) / (name + '.cg')
            dst = Path(tmp) / (name + '.fpo')
            src.write_text('half4 main(float4 t : TEXCOORD0, float4 u : TEXCOORD1) : COLOR { ' + body + ' }\n')
            run = subprocess.run([compiler, '-p', 'sce_fp_rsx', '-e', 'main', '--emit-container', str(dst), str(src)],
                                 capture_output=True, text=True, timeout=60, env=env)
            if run.returncode != 0 or not dst.is_file():
                print('FAIL %s: did not compile (exit %d) %s' % (name, run.returncode, run.stderr.strip()[:200]))
                failures += 1
                continue
            blob = dst.read_bytes()
            n = copies(blob)
            why = None
            if not low <= n <= high:
                why = '%d register copies, want %d..%d' % (n, low, high)
            for x, y in itertools.product((0.25, 0.75), repeat=2):
                t, u = [x, y, 0.5, -1.5], [1.5, -0.5, 2.0, 0.25]
                try:
                    got = evaluate(blob, {'TEX0': t, 'TEX1': u})
                except Unmodelled as e:   # among them: a register read before it was written
                    got = 'not evaluated: %s' % e
                good = [f32(v) for v in expected(t, u)]
                if got != good:
                    why = why or 'value at %r: %r, want %r' % (t, got, good)
                    break
            if why:
                print('FAIL %s: %s' % (name, why))
                failures += 1
            else:
                print('ok   %s%s (%d register copies)' % (name, ', last step' if last_step else '', n))
    print('fp-half-select-in-place: %s' % ('PASS' if not failures else '%d failure(s)' % failures))
    return 1 if failures else 0


if __name__ == '__main__':
    raise SystemExit(main())
