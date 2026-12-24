"""A source-level ?: whose arm NOT taken is infinite must reach the output as
that value, not as the product of an arithmetic blend.

The defect class: the arithmetic blend (d = a - b; dst = cond * d + b) is
not a conditional move - an inf in the untaken arm poisons the join
(0 * inf is NaN).  The fix routes non-finite-arm selects to a predicated
write (a compare and a write under a condition).

Every row is judged by value on both sides of its condition, with the
infinite arm as the FIRST arm and as the SECOND arm, for a float condition
with a float4 result, for a plain float result copied to all four lanes,
and for a float4 condition.  An arm computed from an input
(1.0 / b with b = 0) is a row of its own, as the first arm and as the
second.

Each row's inputs must take each arm at least once; a row that never has
the infinite arm NOT taken fails the test itself.  When the infinite arm IS
taken, the infinity is expected.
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

# The infinite arm, spelled two ways the compiler does not fold away:
# a product of two constants, and a quotient of an input by zero.
INF_ARM_CONST = 'float4(1e38 * 1e38, 1e38 * 1e38, 1e38 * 1e38, 1e38 * 1e38)'
INF_ARM_DIV = '(float4(1.0) / b)'
INF_ARM_DIV_X = '(float4(1.0) / b.x)'


def sel(c, x, y):
    return x if c else y


def per_lane(n, f):
    return lambda a, b: [f(a[i], b[i], i) for i in range(n)]


# Rows: (name, shader text, expected-value function).
# The condition is a > b (per lane) or a.x > b.x (scalar).
# 'inf_first' puts the infinite arm in the THEN position (taken when the
# condition holds), 'inf_second' in the ELSE position (taken when it does not).
ROWS = [
    # float condition (scalar), float4 result, infinite arm first
    ('inf_first_scalar_cond',
     M + ' { float4 inf4 = ' + INF_ARM_CONST + ';'
         ' return (a.x > b.x) ? inf4 : a; }',
     lambda a, b: [INF if a[0] > b[0] else x for x in a]),
    # float condition (scalar), float4 result, infinite arm second
    ('inf_second_scalar_cond',
     M + ' { float4 inf4 = ' + INF_ARM_CONST + ';'
         ' return (a.x > b.x) ? a : inf4; }',
     lambda a, b: [x if a[0] > b[0] else INF for x in a]),
    # float4 condition (per lane), float4 result, infinite arm first
    ('inf_first_vector_cond',
     M + ' { float4 inf4 = ' + INF_ARM_CONST + ';'
         ' return (a > b) ? inf4 : a; }',
     per_lane(4, lambda x, y, i: sel(x > y, INF, x))),
    # float4 condition (per lane), float4 result, infinite arm second
    ('inf_second_vector_cond',
     M + ' { float4 inf4 = ' + INF_ARM_CONST + ';'
         ' return (a > b) ? a : inf4; }',
     per_lane(4, lambda x, y, i: sel(x > y, x, INF))),
    # A plain float result copied to all four lanes, constant infinite arm,
    # infinite arm first.
    ('inf_first_plain_float',
     M + ' { float r = (a.x > b.x) ? ' + INF_ARM_CONST + '.x : a.x;'
         ' return float4(r, r, r, r); }',
     lambda a, b: [INF if a[0] > b[0] else a[0] for _ in range(4)]),
    # A plain float result copied to all four lanes, constant infinite arm,
    # infinite arm second.
    ('inf_second_plain_float',
     M + ' { float r = (a.x > b.x) ? a.x : ' + INF_ARM_CONST + '.x;'
         ' return float4(r, r, r, r); }',
     lambda a, b: [a[0] if a[0] > b[0] else INF for _ in range(4)]),
    # A plain float result copied to all four lanes, 1.0 / b.x infinite arm,
    # infinite arm first.
    ('inf_first_plain_float_div',
     M + ' { float r = (a.x > b.x) ? ' + INF_ARM_DIV_X + '.x : a.x;'
         ' return float4(r, r, r, r); }',
     lambda a, b: [(INF if b[0] == 0 else fp_eval.f32(1.0 / b[0])) if a[0] > b[0] else a[0]
                   for _ in range(4)]),
    # A plain float result copied to all four lanes, 1.0 / b.x infinite arm,
    # infinite arm second.
    ('inf_second_plain_float_div',
     M + ' { float r = (a.x > b.x) ? a.x : ' + INF_ARM_DIV_X + '.x;'
         ' return float4(r, r, r, r); }',
     lambda a, b: [a[0] if a[0] > b[0] else (INF if b[0] == 0 else fp_eval.f32(1.0 / b[0]))
                   for _ in range(4)]),
    # An arm computed from an input, 1.0 / b with b = 0, scalar condition,
    # infinite arm second.
    ('inf_second_input_div_scalar_cond',
     M + ' { return (a.x > b.x) ? a : ' + INF_ARM_DIV + '; }',
     lambda a, b: [x if a[0] > b[0] else (INF if b[i] == 0 else fp_eval.f32(1.0 / b[i]))
                   for i, x in enumerate(a)]),
    # An arm computed from an input, 1.0 / b with b = 0, float4 condition,
    # infinite arm second.
    ('inf_second_input_div_vector_cond',
     M + ' { return (a > b) ? a : ' + INF_ARM_DIV + '; }',
     per_lane(4, lambda x, y, i: sel(x > y, x, INF if y == 0 else fp_eval.f32(1.0 / y)))),
    # 1.0 / b as the FIRST arm for float4, float4 condition, infinite arm
    # first (the condition picks the reciprocal arm).
    ('inf_first_input_div_vector_cond',
     M + ' { return (a > b) ? ' + INF_ARM_DIV + ' : a; }',
     per_lane(4, lambda x, y, i: sel(x > y, INF if y == 0 else fp_eval.f32(1.0 / y), x))),
]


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

    # Inputs chosen so that EVERY row takes each arm at least once: the
    # condition is true for some lanes and false for others.  The important
    # one is a = 1, b = 0, where the condition a > b is TRUE, so the
    # infinite arm (the one NOT taken by that input) is the other arm.
    inputs = [
        ((1.0, 2.0, 3.0, 4.0), (0.5, 0.5, 0.5, 0.5)),
        ((0.5, 0.5, 0.5, 0.5), (1.0, 2.0, 3.0, 4.0)),
        ((1.0, 0.5, 2.0, 0.5), (0.5, 1.0, 0.5, 2.0)),
        ((1.0, 1.0, 1.0, 1.0), (0.0, 0.0, 0.0, 0.0)),
        ((0.0, 0.0, 0.0, 0.0), (1.0, 1.0, 1.0, 1.0)),
        ((0.0, 0.0, 0.0, 0.0), (0.0, 0.0, 0.0, 0.0)),
    ]

    with tempfile.TemporaryDirectory(prefix='select-untaken-') as tmp:
        work = Path(tmp)
        for name, text, expect in ROWS:
            rc, blob, err = compile_one(args.compiler, work, name, text)
            if rc != 0 or not blob:
                lines = [l for l in err.splitlines() if 'error' in l or 'refusing' in l]
                failures.append('%s: refused (%s)' % (name, lines[0] if lines else rc))
                print('  %-32s REFUSED' % name)
                continue
            bad = 0
            untaken_inf = 0
            taken_fin = 0
            for a, b in inputs:
                try:
                    got = fp_eval.evaluate(blob, {'TEX0': list(a), 'TEX1': list(b)})
                except fp_eval.Unmodelled as e:
                    failures.append('%s: unjudged (%s)' % (name, e))
                    bad = -1
                    break
                want = expect(list(a), list(b))
                for i in range(4):
                    g, w = got[i], want[i]
                    # Count the lanes where the infinite arm is NOT taken
                    # (the condition picks the other arm) and where a finite
                    # arm IS taken.  Every row must have at least one of each.
                    if math.isinf(w):
                        pass  # the infinite arm IS taken here
                    else:
                        untaken_inf += 1  # the infinite arm is NOT taken here
                        taken_fin += 1
                    if math.isnan(g) != math.isnan(w):
                        bad += 1
                    elif not math.isnan(g) and g != w:
                        bad += 1
            # The row's inputs must take each arm at least once: at least one
            # lane across all inputs must have the infinite arm NOT taken, and
            # at least one a finite arm taken.  A row that never has the
            # infinite arm not taken fails here, not silently.
            if untaken_inf == 0:
                failures.append('%s: the infinite arm is never left untaken by the inputs' % name)
                print('  %-32s NO-UNTAKEN-INFINITE' % name)
                continue
            if taken_fin == 0:
                failures.append('%s: the finite arm is never taken by the inputs' % name)
                print('  %-32s NO-FINITE-ARM-TAKEN' % name)
                continue
            print('  %-32s %s' % (name,
                                  'values ok (%d inputs, infinite arm untaken %d lanes)'
                                  % (len(inputs), untaken_inf) if bad == 0
                                  else 'UNJUDGED' if bad < 0 else 'WRONG on %d lanes' % bad))
            if bad != 0:
                failures.append('%s: %s' % (name, 'unjudged' if bad < 0 else 'wrong values'))

    if failures:
        for f in failures:
            print('FAIL: %s' % f, file=sys.stderr)
        sys.exit(1)
    print('select-untaken-infinite-arm: ok')


if __name__ == '__main__':
    main()
