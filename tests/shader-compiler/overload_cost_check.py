"""Which overload a call takes (overload-cost).

Each row is a call measured on the established compiler: the argument types,
the candidates, and the one it takes (None: the call is ambiguous).  Every
candidate returns its own constant, so the program shows which one was called.

usage: overload_cost_check.py <rsx-cg-compiler>
"""
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import fp_eval

CALLS = [
    ('bool/float/bool', 'fixed/float/fixed|fixed/int/half|half/half/half', 0),
    ('bool/float/int', 'int/int/float|fixed/float/fixed|fixed/fixed/fixed', 1),
    ('bool/half', 'bool/bool|float/unsigned int', 0),
    ('bool/half', 'float/int|float/half', 1),
    ('bool/half', 'half/float|half/int', 0),
    ('bool/half', 'short/half|short/fixed', 0),
    ('bool/int', 'short/fixed|bool/short', 1),
    ('bool/short', 'unsigned int/half|float/short', 1),
    ('fixed', 'fixed2|fixed', 1),
    ('fixed', 'float3|float4', 0),
    ('fixed', 'half2|float2', None),
    ('fixed', 'half3|float4', 0),
    ('fixed', 'int2|half4', 1),
    ('fixed', 'int|fixed4', 1),
    ('fixed/bool', 'bool/bool|int/int', 0),
    ('fixed/bool', 'fixed/float|float/float|int/fixed', 0),
    ('fixed/fixed', 'unsigned int/fixed|int/half', 0),
    ('fixed/float/fixed', 'half/half/int|float/half/fixed', 1),
    ('fixed/float3', 'int/fixed|fixed4/fixed', 1),
    ('fixed/short', 'fixed/unsigned int|bool/fixed', 0),
    ('fixed/uint', 'unsigned int/fixed|float/float', 1),
    ('fixed2/int4', 'fixed/float3|half4/fixed2', 0),
    ('fixed3', 'fixed2|float', 0),
    ('fixed3/float', 'float4/int|fixed2/half2', 1),
    ('fixed3/half', 'int3/half2|float/half', 0),
    ('fixed4', 'float3|half4', 1),
    ('fixed4', 'float|fixed4', 1),
    ('fixed4', 'half3|float3', None),
    ('fixed4/fixed3', 'fixed3/fixed|fixed2/half2', None),
    ('float', 'fixed|int4', 0),
    ('float', 'float2|half3', 0),
    ('float', 'half4|fixed3', None),
    ('float/bool', 'int/fixed|short/unsigned int', 1),
    ('float/bool/float', 'half/float/int|int/fixed/float|fixed/float/fixed', 1),
    ('float/fixed/fixed', 'int/float/fixed|float/float/half', 1),
    ('float/fixed4', 'float2/int4|fixed/half3', 0),
    ('float/half', 'fixed/int|short/int', 1),
    ('float/half', 'int/int|half/fixed', 1),
    ('float/half/bool', 'int/int/fixed|half/int/half|half/float/int', 2),
    ('float/half/fixed', 'float/float/float|int/float/fixed|float/int/float', 0),
    ('float/half/half', 'float/float/int|int/int/float', 0),
    ('float/int', 'fixed/half|half/fixed|float/half', 2),
    ('float/int', 'unsigned int/float|short/short', 0),
    ('float/int/half', 'float/int/fixed|half/half/float', 0),
    ('float2', 'fixed|float', None),
    ('float2', 'fixed|int3', 0),
    ('float2', 'half2|int3', 0),
    ('float2', 'half|int', None),
    ('float2/float4', 'float3/int|float2/int3', 1),
    ('float3', 'float2|float3', 1),
    ('float3', 'float|int', None),
    ('float3', 'half2|fixed4', 0),
    ('float3/int3', 'half/half3|float3/int3', 1),
    ('float4', 'half3|float3', None),
    ('float4', 'half4|float4', 1),
    ('float4', 'int|fixed3', 1),
    ('float4/float4', 'int4/int|half2/float2', 0),
    ('float4/half4', 'int4/float4|half2/half4', 0),
    ('half', 'fixed2|int3', 0),
    ('half', 'fixed3|float2', 1),
    ('half', 'half|float2', 0),
    ('half/bool', 'half/fixed|half/half', 1),
    ('half/fixed', 'fixed/half|half/unsigned int', 1),
    ('half/fixed', 'fixed/int|fixed/half', 1),
    ('half/fixed', 'fixed3/fixed4|fixed3/half2', 1),
    ('half/float/fixed', 'int/float/float|half/float/fixed|float/half/float', 1),
    ('half/float/int', 'float/float/half|fixed/fixed/int|fixed/float/int', 2),
    ('half/float4', 'int4/fixed4|int/fixed2', 0),
    ('half/half', 'fixed/fixed|float/fixed', 1),
    ('half/half', 'half/short|int/half', 0),
    ('half/half/bool', 'half/fixed/fixed|float/fixed/int', 0),
    ('half/half/int', 'half/fixed/int|half/fixed/fixed|fixed/int/int', 0),
    ('half/int', 'unsigned int/fixed|int/int', 1),
    ('half/int/fixed', 'fixed/fixed/fixed|int/fixed/fixed', 0),
    ('half/short', 'float/short|bool/bool', 0),
    ('half/short', 'int/float|unsigned int/int', None),
    ('half2', 'fixed3|int', 1),
    ('half2', 'fixed|int', None),
    ('half2', 'half2|float2', 0),
    ('half2/float4', 'half/int3|float3/int3', 0),
    ('half3', 'fixed|float4', 0),
    ('half4', 'float4|fixed2', 0),
    ('half4', 'half4|float3', 0),
    ('half4', 'half|int', None),
    ('half4', 'int4|half3', 0),
    ('int', 'fixed4|fixed', 1),
    ('int', 'float4|half4', 0),
    ('int/bool', 'float/int|fixed/float', 0),
    ('int/bool', 'half/int|float/fixed', 1),
    ('int/bool/float', 'fixed/half/int|fixed/float/float', 1),
    ('int/fixed', 'fixed/fixed|unsigned int/half', 1),
    ('int/fixed2', 'half2/int2|int2/int2', 1),
    ('int/float', 'half/short|float/short', 1),
    ('int/float/fixed', 'fixed/float/fixed|float/float/float', 1),
    ('int/half', 'fixed/int|int/float|float/half', None),
    ('int/half/bool', 'int/fixed/float|half/float/int', 0),
    ('int/half/float', 'half/fixed/fixed|int/float/int|fixed/half/float', 2),
    ('int/int', 'fixed/float|fixed/int|fixed/fixed', 1),
    ('int/int', 'half/int|unsigned int/int', 1),
    ('int/int', 'int/int|int/float', 0),
    ('int/int/float', 'int/half/float|float/fixed/half|fixed/float/float', 0),
    ('int/int/int', 'half/float/fixed|half/float/float', 1),
    ('int/short', 'bool/fixed|short/float', 1),
    ('int/short', 'unsigned int/int|unsigned int/fixed', 0),
    ('int2', 'half|fixed', None),
    ('int2', 'int2|int4', 0),
    ('int3', 'fixed2|half', 0),
    ('int3', 'int|int2', 1),
    ('int4', 'float|half2', 1),
    ('int4', 'half2|fixed3', 1),
    ('int4', 'int2|float2', None),
    ('short/bool', 'half/unsigned int|short/short', 1),
    ('short/float', 'float/float|int/float', None),
    ('short/half', 'float/bool|fixed/float', 0),
    ('short/int', 'fixed/int|unsigned int/int', 1),
    ('short/short', 'fixed/float|unsigned int/bool', 1),
    ('short/short', 'short/fixed|short/short', 1),
    ('short/uint', 'fixed/short|short/int', 1),
    ('short/uint', 'short/short|int/short', 0),
    ('uint/fixed', 'bool/unsigned int|unsigned int/float', 1),
    ('uint/fixed', 'short/fixed|short/bool', 0),
    ('uint/float', 'bool/fixed|short/fixed', None),
    # Three arguments, and sums that differ by one.
    ('float/float/float2', 'fixed/half/half|fixed3/half4/int4|fixed/fixed4/fixed2', 2),
    ('half/half4/int4', 'int2/half4/fixed3|int/fixed4/float4', 0),
    ('fixed/int/half4', 'float4/half/fixed3|float4/fixed3/int|float/half4/float3', None),
    ('fixed/fixed4', 'fixed/int|half/half2', 0),
    ('fixed/float4', 'float/half3|fixed3/int4|int2/int3', 1),
    ('float3/half3', 'float2/half3|half3/float3', 0),
    ('float2/half', 'half/fixed2|int2/fixed4', 1),
    ('fixed3/half', 'int3/half2|float/half', 0),
    ('fixed4/half', 'half4/int4|float3/float', 0),
    ('int3/int', 'fixed3/half4|int2/half', 0),
    ('fixed2/half', 'int/fixed3|int/int2', None),
]
# clamp(half, 0, 1) is the float overload: the two int limits would lose
# something as half, and one half argument is cheap to widen.
SAME = [('clamp(h, 0, 1)', 'clamp(h, 0.0, 1.0)'), ('max(h, 0)', 'max(h, 0.0)')]

# A builtin with a fixed argument has a float and a half version here: not ambiguous.
ACCEPTED = ['tex2D(s, x.xy)', 'max(x.x, x.y)', 'abs(x.x)', 'sin(x.x)', 'min(x, x.yxwz)', 'saturate(x)',
            'pack_2half(h)', 'pack_4ubyte(h)']

# Ordinary calls with mixed scalar arguments, and their values: a vector
# version that fits by a broadcast must not compete with the scalar one, and
# a scalar beside vectors takes their width.
VALUES = [
    ('abs(1 - x.x * 3)', 0.5 / 1024), ('abs(h - 1)', 0.5), ('saturate(h - x.z)', 0.0), ('saturate(x.z * 2)', 1.0),
    ('min(h, x.y)', 0.25), ('min(x.z, h)', 0.5), ('max(t.y, x.x)', 0.5), ('min(h, 1)', 0.5),
    ('step(h, 0) + step(1, h)', 0.0), ('step(0, h)', 1.0), ('step(t.x, x.z)', 1.0),
    ('clamp(h, 0, 1)', 0.5), ('clamp(x.z, 0, h)', 0.5), ('clamp(t.y, h, 1)', 0.5),
    ('lerp(h, x.z, 0.5)', 0.625), ('lerp(1, h, t.x)', 0.75),
    ('lerp(v, v.yxz, h)', [0.375, 0.375, 0.75]), ('lerp(v, t.yxz, x.x)', [0.375, 0.375, 0.75]),
    ('lerp(lerp(v, v.yxz, t.x), v, step(h, 0))', [0.375, 0.375, 0.75]),
    ('min(v, h)', [0.5, 0.25, 0.5]), ('max(t.xyz, x.x)', [0.5, 0.5, 0.75]),
    ('clamp(v, 0, h)', [0.5, 0.25, 0.5]), ('pow(h, 2)', 0.25), ('pow(v, 2)', [0.25, 0.0625, 0.5625]),
]

# A scalar beside vectors of 2, 3 and 4 lanes, with mixed types: one width
# fits, whichever argument is the scalar and whatever the third one is.
MIXED = [
    ('min(x%s, h)', [0.5, 0.25, 0.5, 0.5]), ('min(h, x%s)', [0.5, 0.25, 0.5, 0.5]),
    ('max(-x%s, -h)', [-0.5, -0.25, -0.5, -0.5]), ('max(-h, -x%s)', [-0.5, -0.25, -0.5, -0.5]),
    ('clamp(-x%s, -h, x.x)', [-0.5, -0.25, -0.5, -0.5]), ('clamp(x%s, x.y, h)', [0.5, 0.25, 0.5, 0.5]),
    ('lerp(x.x, x%s, x.z)', [0.5, 0.3125, 0.6875, 0.875]), ('lerp(x%s, x.x, x.z)', [0.5, 0.4375, 0.5625, 0.625]),
    ('lerp(i.x, i%s, i.y)', [4.0, 0.0, 8.0, 12.0]), ('lerp(i%s, i.x, i.y)', [4.0, 6.0, 2.0, 0.0]),
    ('lerp(t.x, (half4(t))%s, i.y)', [0.5, 0.0, 1.0, 1.5]), ('lerp(t%s, -h, i.y)', [-1.5, -1.25, -1.75, -2.0]),
]
VALUES += [(call % ('.' + 'xyzw'[:n]), want[:n]) for call, want in MIXED for n in (2, 3, 4)]
VALUES += [(call % ('.' + 'xyzw'[:n]), want[n - 2]) for n in (2, 3, 4) for call, want in
           (('dot(x%s, h)', [0.375, 0.75, 1.25]), ('dot(-h, x%s)', [-0.375, -0.75, -1.25]))]

# No scalar version here, and the vector versions have other values.
REFUSED = ['reflect(x.x, x.y)']


def argument(name):
    kind, width = (name[:-1], int(name[-1])) if name[-1].isdigit() else (name, 1)
    if kind == 'bool':
        return 't.x > 0'
    cast = {'float': '', 'uint': '(unsigned int)'}.get(name, '(%s)' % name)
    return cast + 't.' + 'xyzw'[:width]


def build(compiler, work, text):
    src, out = work / 'o.cg', work / 'o.bin'
    src.write_text(text, encoding='utf-8')
    out.unlink(missing_ok=True)
    p = subprocess.run([compiler, '-p', 'sce_fp_rsx', '--emit-container', str(out), str(src)],
                       capture_output=True, text=True, timeout=60)
    return p.returncode, p.stdout + p.stderr, out.read_bytes() if out.exists() else None


def main():
    compiler, failed = sys.argv[1], 0
    with tempfile.TemporaryDirectory(prefix='ps3dk-overload-cost-') as temp:
        work = Path(temp)
        for arguments, candidates, taken in CALLS:
            text = ''.join('float f(%s) { return %d; }\n' % (
                ', '.join('%s a%d' % (t, n) for n, t in enumerate(c.split('/'))), 10 + k)
                for k, c in enumerate(candidates.split('|')))
            text += 'float4 main(float4 t : TEXCOORD0) : COLOR { return f(%s); }\n' % ', '.join(
                argument(a) for a in arguments.split('/'))
            rc, log, blob = build(compiler, work, text)
            if blob is None:
                got = None if rc == 1 and 'ambiguous overloaded function' in log else 'rc=%d %s' % (rc, log.strip()[-200:])
            else:
                got = int(fp_eval.evaluate(blob, {'TEX0': [0.5, 0.25, 0.75, 1.0]})[0]) - 10
            if got != taken:
                failed += 1
                print('FAIL: f(%s) with %s takes %s, expected %s' % (arguments, candidates, got, taken))
        form = ('uniform sampler2D s; float4 main(float4 t : TEXCOORD0) : COLOR '
                '{ half h = t.x; half3 v = t.xyz; fixed4 x = t; int4 i = t * 8; return %s; }')
        for call in ACCEPTED:
            if build(compiler, work, form % call)[0] != 0:
                failed += 1
                print('FAIL: %s is refused' % call)
        for call, want in VALUES:
            lanes = len(want) if isinstance(want, list) else 1
            want = want if lanes > 1 else [want]
            result = {1: '(%s).xxxx', 2: 'float4(%s, 0, 1)', 3: 'float4(%s, 1)', 4: '%s'}[lanes] % call
            rc, log, blob = build(compiler, work, form % result)
            got = blob and fp_eval.evaluate(blob, {'TEX0': [0.5, 0.25, 0.75, 1.0]})[:lanes]
            if not got or any(abs(g - w) > 2e-3 for g, w in zip(got, want)):
                failed += 1
                print('FAIL: %s is %s, expected %s' % (call, got or log.strip()[-160:], want))
        for call in REFUSED:
            rc, log, blob = build(compiler, work, form % call)
            if blob is not None or rc != 1 or 'ambiguous overloaded function' not in log:
                failed += 1
                print('FAIL: %s is not refused as ambiguous (rc=%d)' % (call, rc))
        for call, other in SAME:
            a, b = (build(compiler, work, form % x)[2] for x in (call, other))
            assert a is not None and b is not None, call
            size, off = (int.from_bytes(a[n:n + 4], 'big') for n in (24, 28))
            if a[off:off + size] != b[off:off + size]:
                failed += 1
                print('FAIL: %s is not %s' % (call, other))
    assert not failed, '%d of %d calls differ' % (failed, len(CALLS) + len(ACCEPTED) + len(VALUES) + len(REFUSED) + len(SAME))
    print('overload-cost: PASS %d calls' % (len(CALLS) + len(ACCEPTED) + len(VALUES) + len(REFUSED) + len(SAME)))


if __name__ == '__main__':
    main()
