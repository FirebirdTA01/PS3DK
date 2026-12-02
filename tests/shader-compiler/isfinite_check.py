"""isnan, isinf and isfinite compile and give their definitions' values.

They were declared for a scalar float only and not lowered, so a fragment program
calling one was refused ("unsupported IR op call @isfinite").  They are lowered by
their definitions, per component, for float and half scalars and vectors:
  isnan(x)    = x != x
  isinf(x)    = 2x == x && x != 0
  isfinite(x) = x == x && (2x != x || x == 0)
Each value is computed in the program (t.x / t.y), so NaN and the infinities come
from the arithmetic, not from an input the evaluator might treat specially:
  0/0 -> NaN, 1/0 -> +Inf, -1/0 -> -Inf, 3/2 -> 1.5, 0/2 -> 0.
Boundaries: +/-FLT_MAX in binary32 and +/-65504 in binary16 are finite, and
their double (2x) overflows to an infinity unequal to x, so isinf is false
and isfinite true.  fp_eval models overflow as IEEE round-to-nearest (the
signed infinity), not a measured RSX result.
"""
import subprocess
import sys
import tempfile
from pathlib import Path

import fp_eval

FLT_MAX = 3.4028234663852886e38

SCALAR = """float4 main(float4 t : TEXCOORD0) : COLOR
{
    float a = t.x / t.y;
    return float4(isnan(a), isinf(a), isfinite(a), 1.0);
}
"""
# (input, expected (isnan, isinf, isfinite, 1))
SCALAR_ROWS = [
    ([0.0, 0.0, 0.0, 0.0], [1.0, 0.0, 0.0, 1.0]),
    ([1.0, 0.0, 0.0, 0.0], [0.0, 1.0, 0.0, 1.0]),
    ([-1.0, 0.0, 0.0, 0.0], [0.0, 1.0, 0.0, 1.0]),
    ([3.0, 2.0, 0.0, 0.0], [0.0, 0.0, 1.0, 1.0]),
    ([0.0, 2.0, 0.0, 0.0], [0.0, 0.0, 1.0, 1.0]),
    ([FLT_MAX, 1.0, 0.0, 0.0], [0.0, 0.0, 1.0, 1.0]),
    ([-FLT_MAX, 1.0, 0.0, 0.0], [0.0, 0.0, 1.0, 1.0]),
]

HALF = """half4 main(float4 t : TEXCOORD0) : COLOR
{
    half a = (half)(t.x / t.y);
    return half4(isnan(a), isinf(a), isfinite(a), 1.0);
}
"""
# a = (half)(t.x / t.y); expected (isnan, isinf, isfinite, 1)
HALF_ROWS = [
    ([65504.0, 1.0, 0.0, 0.0], [0.0, 0.0, 1.0, 1.0]),
    ([-65504.0, 1.0, 0.0, 0.0], [0.0, 0.0, 1.0, 1.0]),
    ([0.0, 0.0, 0.0, 0.0], [1.0, 0.0, 0.0, 1.0]),
    ([1.0, 0.0, 0.0, 0.0], [0.0, 1.0, 0.0, 1.0]),
    ([3.0, 2.0, 0.0, 0.0], [0.0, 0.0, 1.0, 1.0]),
]

VECTOR = """float4 main(float4 t : TEXCOORD0) : COLOR
{
    float2 v = t.xy / t.zw;
    bool2 f = isfinite(v);
    bool2 n = isnan(v);
    return float4(f, n);
}
"""
# v = (t.x / t.z, t.y / t.w); expected (isfinite v.x, isfinite v.y, isnan v.x, isnan v.y)
VECTOR_ROWS = [
    ([0.0, 1.0, 0.0, 0.0], [0.0, 0.0, 1.0, 0.0]),   # (NaN, +Inf)
    ([1.0, 0.0, 2.0, 4.0], [1.0, 1.0, 0.0, 0.0]),   # (0.5, 0)
    ([-1.0, 6.0, 0.0, 3.0], [0.0, 1.0, 0.0, 0.0]),  # (-Inf, 2)
]


def compile_and_check(compiler, tmp, name, src, rows, failures):
    s, d = Path(tmp) / (name + '.cg'), Path(tmp) / (name + '.bin')
    s.write_text(src)
    run = subprocess.run([compiler, '-p', 'sce_fp_rsx', '--emit-container', str(d), str(s)],
                         capture_output=True, text=True, timeout=60)
    if run.returncode != 0 or not d.exists():
        failures.append('%s refused: %s' % (name, (run.stderr.strip().splitlines() or ['?'])[0]))
        print('  %-8s refused' % name)
        return
    blob = d.read_bytes()
    for t, want in rows:
        got = fp_eval.evaluate(blob, {'TEX0': t})
        ok = got == want
        print('  %-8s %-26s %s' % (name, t, 'value ok' if ok else 'WRONG %s want %s' % (got, want)))
        if not ok:
            failures.append('%s %s: got %s, want %s' % (name, t, got, want))


def main():
    compiler = sys.argv[1]
    failures = []
    if not fp_eval.self_test():
        failures.append('fp_eval self-test failed')
    with tempfile.TemporaryDirectory(prefix='isfinite-') as tmp:
        compile_and_check(compiler, tmp, 'scalar', SCALAR, SCALAR_ROWS, failures)
        compile_and_check(compiler, tmp, 'vector', VECTOR, VECTOR_ROWS, failures)
        compile_and_check(compiler, tmp, 'half', HALF, HALF_ROWS, failures)
    if failures:
        for f in failures:
            print('FAIL ' + f)
        print('isfinite: FAIL (%d)' % len(failures))
        return 1
    print('isfinite: PASS (%d rows)' % (len(SCALAR_ROWS) + len(VECTOR_ROWS) + len(HALF_ROWS)))
    return 0


if __name__ == '__main__':
    sys.exit(main())
