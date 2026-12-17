"""v - v, v / v, v * 0 and pow(v, 0) set every component of the result (vector-identity).

The result of such an expression is a vector constant with one value.  Fragment
programs read only its first component as that value and the others as 0, so
`return t / t;` gave 1, 0, 0, 0 with exit 0 and no diagnostic.
Every case is compiled for both profiles, EXECUTED on two inputs and compared
with the value computed here: each operation as float2, float3 and float4, read
straight, through a swizzle and after a masked write, with a scalar as control.
LENGTH holds programs in which the identity must still cost nothing.

usage: vector_identity_check.py <rsx-cg-compiler> [compiler option]...
"""
from pathlib import Path
import math
import struct
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import fp_eval
from vp_pow_vector_check import evaluate as evaluate_vp

INPUTS = (([1.0, 2.0, 3.0, 4.0], [0.5, 0.25, 2.0, 8.0]),
          ([-1.5, 0.5, -4.0, 0.125], [2.0, -8.0, 0.5, 1.0]))
LANES = 'xyzw'
OPERATIONS = (('v / v', 1.0), ('v - v', 0.0), ('v * 0', 0.0), ('0 * v', 0.0), ('pow(v * v, 0)', 1.0))


def cases():
    for expression, k in OPERATIONS:
        for n in (1, 2, 3, 4):
            kind = 'float%s' % (n if n > 1 else '')
            head = '%s v = t.%s; %s r = %s; ' % (kind, LANES[:n], kind, expression)
            name = '%s as %s' % (expression, kind)
            if n == 1:
                yield name, head + 'return float4(r + b.x, b.yzw);', lambda t, b, k=k: [k + b[0]] + b[1:]
                continue
            rest = ''.join(', b.%s' % LANES[i] for i in range(n, 4))
            yield (name, head + 'return float4(r%s);' % rest if rest else head + 'return r;',
                   lambda t, b, k=k, n=n: [k] * n + b[n:])
            yield (name + ', times b', head + 'r = r * b.%s; return float4(r%s);' % (LANES[:n], rest),
                   lambda t, b, k=k, n=n: [k * x for x in b[:n]] + b[n:])
            # The components in reverse order, so that none is read in its own place.
            swizzle = LANES[:n][::-1]
            yield (name + ', swizzle', head + '%s q = r.%s + b.%s; return float4(q%s);' % (kind, swizzle, LANES[:n], rest),
                   lambda t, b, k=k, n=n: [k + x for x in b[:n]] + b[n:])
            yield (name + ', last component', head + 'return float4(r.%s, b.yzw);' % LANES[n - 1],
                   lambda t, b, k=k: [k] + b[1:])
            # Only the components after the first are written into b.
            mask = LANES[1:n]
            yield (name + ', write mask', head + 'float4 q = b; q.%s = r.%s; return q;' % (mask, mask),
                   lambda t, b, k=k, n=n: [b[0]] + [k] * (n - 1) + b[n:])
    yield 'half3', 'half3 v = (half3)t.xyz; half3 r = v / v; return float4(r.zyx, b.w);', lambda t, b: [1, 1, 1, b[3]]
    yield ('float3 (v - v) + scalar', 'float3 v = t.xyz; return float4((v - v) + t.y, b.x);',
           lambda t, b: [t[1], t[1], t[1], b[0]])
    yield ('float3 (v / v) * scalar', 'float3 v = t.xyz; return float4((v / v) * t.y, b.x);',
           lambda t, b: [t[1], t[1], t[1], b[0]])
    yield ('float2x2 m / m', 'float2x2 m = float2x2(t.xy, b.xy); float2x2 q = m / m; '
           'return float4(q[1][1], q[1][0], q[0][1], b.x);', lambda t, b: [1, 1, 1, b[0]])
    yield ('float3x3 m - m', 'float3x3 m = float3x3(t.xyz, b.xyz, t.yzw); float3x3 q = m - m; '
           'return float4(q[2] + t.xyz, 1);', lambda t, b: t[:3] + [1])

    yield ('float4x4 m / m', 'float4x4 m = float4x4(t, b, t, b); float4x4 q = m / m; return q[3] * t + q[1].wzyx;',
           lambda t, b: [x + 1 for x in t])
    yield ('int3 v - v', 'int3 v = (int3)t.xyz; int3 r = v - v; return float4(float3(r.zyx) + b.xyz, b.w);',
           lambda t, b: b)


# Each first program must not be longer than the second one, which it equals.
LENGTH = (
    ('return (t - t) + b * t;', 'return b * t;'),
    ('return b * t + (t - t);', 'return b * t;'),
    ('return (t / t) * (b + t);', 'return b + t;'),
    ('return (b + t) / (t / t);', 'return b + t;'),
    ('return (b + t) - (t - t);', 'return b + t;'),
    ('return ((t - t) * b) + (b + t);', 'return b + t;'),
    ('float2x2 m = float2x2(t.xy, b.xy); float2x2 q = (m - m) + m; return float4(q[0], q[1]);',
     'float2x2 m = float2x2(t.xy, b.xy); return float4(m[0], m[1]);'),
)
PROFILES = {
    'sce_fp_rsx': 'float4 f(float4 t, float4 b) { %s }\n'
                  'float4 main(float4 t : TEXCOORD0, float4 b : TEXCOORD1) : COLOR { return f(t, b); }\n',
    'sce_vp_rsx': 'float4 f(float4 t, float4 b) { %s }\n'
                  'void main(float4 t : ATTR0, float4 b : ATTR1, out float4 p : POSITION) { p = f(t, b); }\n',
}


def build(compiler, work, profile, body):
    src, out = Path(work) / 's.cg', Path(work) / 's.bin'
    src.write_text(PROFILES[profile] % body, encoding='utf-8')
    out.unlink(missing_ok=True)
    p = subprocess.run([compiler, *sys.argv[2:], '-p', profile, '--emit-container', str(out), str(src)],
                       capture_output=True, text=True, timeout=60)
    if p.returncode or not out.exists():
        raise ValueError('rc=%d %s' % (p.returncode, p.stderr.strip()[-160:]))
    return out.read_bytes()


def run(profile, blob, t, b):
    if profile == 'sce_fp_rsx':
        return fp_eval.evaluate(blob, {'TEX0': t, 'TEX1': b})
    return evaluate_vp(blob, {}, inputs={0: t, 1: b}, binary32=True)[0]


def equal(got, want):
    """Four finite components within the tolerance; NaN, a missing component or a short result is never equal."""
    return (len(got) == len(want) == 4 and
            all(g is not None and math.isfinite(g) and abs(g - w) <= 1e-3 for g, w in zip(got, want)))


def controls():
    want = [1.0, 0.0, 2.0, 8.0]
    assert equal(list(want), want), 'control: the right result is refused'
    for lane in range(4):
        for bad in (math.nan, math.inf, -math.inf, None, want[lane] + 0.5):
            assert not equal(want[:lane] + [bad] + want[lane + 1:], want), 'control: %s in component %d passes' % (bad, lane)
    for bad in ([math.nan] * 4, [], want[:3], want + [0.0]):
        assert not equal(bad, want), 'control: %s passes' % bad


def main():
    controls()
    compiler, failed, ran = sys.argv[1], [], 0
    with tempfile.TemporaryDirectory(prefix='ps3dk-vector-identity-') as work:
        for profile in PROFILES:
            for name, body, value in cases():
                ran += 1
                label = '%s: %s' % (profile, name)
                try:
                    blob = build(compiler, work, profile, body)
                    for t, b in INPUTS:
                        got, want = run(profile, blob, t, b), value(t, b)
                        if not equal(got, want):
                            raise ValueError('at %s, %s is %s, expected %s' % (t, b, got, want))
                except (ValueError, AssertionError, fp_eval.Unmodelled) as error:
                    failed.append(label)
                    print('FAIL: %s: %s' % (label, error))
            for long, short in LENGTH:
                ran += 1
                # The size of the code, word 6 of the container in both profiles.
                a, b = (struct.unpack_from('>I', build(compiler, work, profile, x), 24)[0] for x in (long, short))
                if a > b:
                    failed.append(long)
                    print('FAIL: %s: %s has %d bytes of code, %s has %d' % (profile, long, a, short, b))
    if failed:
        raise SystemExit('vector-identity: FAIL %d of %d checks' % (len(failed), ran))
    print('vector-identity: PASS %d checks' % ran)


if __name__ == '__main__':
    main()
