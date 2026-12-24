"""A ?: returns the selected value even when the other arm is infinite, not
the product of an arithmetic blend.

The defect class: the arithmetic blend (d = a - b; dst = cond * d + b) is
not a conditional move - an inf in the untaken arm poisons the join
(0 * inf is NaN).  The fix routes non-finite-arm selects to a predicated
write (a compare and a write under a condition).

Every row is judged by value.  The arm that can be infinite is a constant or
1.0 / b with b = 0, stands first and second, under a float and a float4
condition, for a float4 and for a plain float result.  The inputs must leave
the infinite arm untaken in at least one lane, and take it in one, or the row
fails.
"""
import argparse
import math
import subprocess
import sys
import tempfile
from pathlib import Path

import fp_eval

M = 'float4 main(float4 a : TEXCOORD0, float4 b : TEXCOORD1) : COLOR'

INF = math.inf
CONST = 'float4(1e38 * 1e38, 1e38 * 1e38, 1e38 * 1e38, 1e38 * 1e38)'


def reciprocal(v):
    return INF if v == 0 else fp_eval.f32(1.0 / v)


# (name, condition, arm that can be infinite, its value from a lane of b,
#  True when the four lanes have a condition and arms of their own,
#  True when the result is a plain float copied to all lanes)
KINDS = [
    ('constant, float condition', 'a.x > b.x', CONST, lambda v: INF, False, False),
    ('constant, float4 condition', 'a > b', CONST, lambda v: INF, True, False),
    ('constant, float result', 'a.x > b.x', CONST + '.x', lambda v: INF, False, True),
    ('1/b, float condition', 'a.x > b.x', '(float4(1.0) / b)', reciprocal, False, False),
    ('1/b, float4 condition', 'a > b', '(float4(1.0) / b)', reciprocal, True, False),
    ('1/b, float result', 'a.x > b.x', '(1.0 / b.x)', reciprocal, False, True),
]


def rows():
    """Each kind with the infinite arm first and second: name, shader, and a
    function from the inputs to (expected value, untaken arm is infinite) for
    each lane."""
    for kind, cond, arm, value, lanes, plain in KINDS:
        for first in (True, False):
            other = 'a.x' if plain else 'a'
            pick = '(%s) ? %s : %s' % ((cond, arm, other) if first else (cond, other, arm))
            body = 'float r = %s; return float4(r, r, r, r);' % pick if plain else 'return %s;' % pick

            def judge(a, b, value=value, lanes=lanes, plain=plain, first=first):
                out = []
                for i in range(4):
                    c, n = i if lanes else 0, 0 if plain else i
                    arm_taken = (a[c] > b[c]) == first
                    v = value(b[n])
                    out.append((v if arm_taken else a[n], not arm_taken and math.isinf(v)))
                return out

            yield '%s, %s' % (kind, 'first' if first else 'second'), M + ' { ' + body + ' }', judge


def compile_one(compiler, work, name, text, profile='sce_fp_rsx'):
    src, dst = work / (name + '.cg'), work / (name + '.bin')
    src.write_text(text)
    run = subprocess.run([compiler, '-p', profile, '--emit-container', str(dst), str(src)],
                         capture_output=True, text=True, timeout=60)
    return run.returncode, (dst.read_bytes() if dst.exists() else b''), run.stderr


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('compiler')
    args = ap.parse_args()
    failures = []
    if not fp_eval.self_test():
        failures.append('fp_eval self-test (encoded controls) failed')

    # a = 1, b = 0 and a = 0, b = 0 leave 1 / b infinite and untaken, as the
    # second and as the first arm.  The last two give each lane a condition
    # pattern of its own, so that a condition read from another lane shows.
    inputs = [
        ((1.0, 2.0, 3.0, 4.0), (0.5, 0.5, 0.5, 0.5)),
        ((0.5, 0.5, 0.5, 0.5), (1.0, 2.0, 4.0, 8.0)),
        ((1.0, 0.5, 2.0, 0.5), (0.5, 1.0, 0.5, 2.0)),
        ((1.0, 1.0, 1.0, 1.0), (0.0, 0.0, 0.0, 0.0)),
        ((0.0, 0.0, 0.0, 0.0), (0.0, 0.0, 0.0, 0.0)),
        ((-1.0, 2.0, 3.0, -4.0), (0.0, 0.0, 0.0, 0.0)),
        ((1.0, -2.0, 8.0, -4.0), (0.0, 0.5, 0.25, 0.0)),
    ]

    with tempfile.TemporaryDirectory(prefix='select-untaken-') as tmp:
        for number, (name, text, judge) in enumerate(rows()):
            rc, blob, err = compile_one(args.compiler, Path(tmp), 'row%d' % number, text)
            if rc != 0 or not blob:
                lines = [l for l in err.splitlines() if 'error' in l or 'refusing' in l]
                failures.append('%s: refused (%s)' % (name, lines[0] if lines else rc))
                continue
            wrong = untaken = taken = 0
            try:
                for a, b in inputs:
                    got = fp_eval.evaluate(blob, {'TEX0': list(a), 'TEX1': list(b)})
                    for g, (want, infinite_untaken) in zip(got, judge(a, b)):
                        wrong += g != want      # a NaN is never equal, and never expected
                        untaken += infinite_untaken
                        taken += math.isinf(want)
            except fp_eval.Unmodelled as e:
                failures.append('%s: unjudged (%s)' % (name, e))
                continue
            print('  %-36s %d wrong; infinite arm untaken in %d lanes, taken in %d'
                  % (name, wrong, untaken, taken))
            if wrong:
                failures.append('%s: %d wrong lanes' % (name, wrong))
            if not untaken or not taken:
                failures.append('%s: the inputs do not both take and leave the infinite arm' % name)

    if failures:
        for f in failures:
            print('FAIL: %s' % f, file=sys.stderr)
        sys.exit(1)
    print('select-untaken-infinite-arm: ok')


if __name__ == '__main__':
    main()
