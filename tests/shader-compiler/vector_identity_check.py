"""Simplified vector expressions keep the value of every component (vector-identity).

`v / v` and `pow(v, 0)` became a constant with only its first component set, so
`return t / t;` gave 1, 0, 0, 0 with exit 0.  Each case is compiled alone and
behind 24 further identities: the clean-up has a limited number of rounds, and a
case that came too late for them used to be left as it was written.

usage: vector_identity_check.py <rsx-cg-compiler>
"""
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import fp_eval

INPUTS = (([1.0, 2.0, 3.0, 4.0], [0.5, 0.25, 2.0, 8.0]), ([-1.5, 0.5, -4.0, 0.125], [2.0, -8.0, 0.5, 1.0]))
CASES = {
    'return t / t;': lambda t, b: [1, 1, 1, 1],
    'float2 a = t.xy / t.xy; return float4(a.y, a.x, a.y, b.x);': lambda t, b: [1, 1, 1, b[0]],
    'float2 a = t.xy / t.xy; return float4(a, a) * b;': lambda t, b: b,
    'float3 a = pow(b.xyz * b.xyz, 0); return float4(a.z, a.y, a.x, t.y);': lambda t, b: [1, 1, 1, t[1]],
    'float3 a = t.xyz - t.xyz; return float4(a.z + b.x, a.y + b.y, a.x + b.z, 1);': lambda t, b: [b[0], b[1], b[2], 1],
    'float3 a = t.xyz * 0; return float4(a.z + 1, a.y + b.y, a.x + 2, 1);': lambda t, b: [1, b[1], 2, 1],
    'float3 a = b.xyz / b.xyz; return float4(a * t.xyz, a.z);': lambda t, b: t[:3] + [1],
    'float3 o = float3(1, 1, 1); return float4(o * t.y, b.x);': lambda t, b: [t[1], t[1], t[1], b[0]],
    'float3 o = b.xyz / b.xyz; return float4(o * t.y, b.x);': lambda t, b: [t[1], t[1], t[1], b[0]],
    'float3 z = t.xyz - t.xyz; return float4(z + t.y, b.x);': lambda t, b: [t[1], t[1], t[1], b[0]],
    'half3 a = (half3)t.xyz / (half3)t.xyz; return float4(a.z, a.y, a.x, b.w);': lambda t, b: [1, 1, 1, b[3]],
    'float2x2 m = float2x2(t.xy, b.xy); float2x2 q = m / m; return float4(q[1][1], q[1][0], q[0][1], b.x);': lambda t, b: [1, 1, 1, b[0]],
    'float2x3 m = float2x3(t.xyz, b.xyz); float2x3 q = m / m; return float4(q[1], t.x);': lambda t, b: [1, 1, 1, t[0]],
    'float3x2 m = float3x2(t.xy, b.xy, t.zw); float3x2 q = m / m; return float4(q[2], q[1]);': lambda t, b: [1, 1, 1, 1],
    'float4x4 m = float4x4(t, b, t, b); float4x4 q = m / m; return q[3];': lambda t, b: [1, 1, 1, 1],
    'float2x2 m = float2x2(t.xy, b.xy); float2x2 q = m - m; return float4(q[1] + t.xy, q[0] + b.xy);': lambda t, b: [t[0], t[1], b[0], b[1]],
    'float3x3 m = float3x3(t.xyz, b.xyz, t.yzw); float3x3 q = m * 0; return float4(q[2] + t.xyz, 1);': lambda t, b: t[:3] + [1],
    'return ((t * 1 + 0) / 1 - 0) * 1;': lambda t, b: t,
    'return float4(1, 1, 1, 0) * t;': lambda t, b: t[:3] + [0],
    'return float4(0, 0, 0, 1) + t;': lambda t, b: t[:3] + [t[3] + 1],
}
LANES = 'xyzw'
PADDING = 'float p = 0; ' + ' '.join('p += (t.%s * 1.0 + 0.0) * (b.%s / 1.0);' % (LANES[i % 4], LANES[(i // 4) % 4])
                                     for i in range(24))


def main():
    compiler, failed, ran = sys.argv[1], 0, 0
    with tempfile.TemporaryDirectory(prefix='ps3dk-vector-identity-') as temp:
        src, out = Path(temp) / 's.cg', Path(temp) / 's.bin'
        for padded in (False, True):
            for body, value in CASES.items():
                name = body + (' (behind 24 identities)' if padded else '')
                # The comparison keeps the padding in the program without changing the value.
                text = '%s float4 r = f(t, b); return p > -100000 ? r : t;' % PADDING if padded else 'return f(t, b);'
                src.write_text('float4 f(float4 t, float4 b) { %s }\n'
                               'float4 main(float4 t : TEXCOORD0, float4 b : TEXCOORD1) : COLOR { %s }\n' % (body, text),
                               encoding='utf-8')
                out.unlink(missing_ok=True)
                p = subprocess.run([compiler, '-p', 'sce_fp_rsx', '--emit-container', str(out), str(src)],
                                   capture_output=True, text=True, timeout=60)
                if p.returncode or not out.exists():
                    failed += 1
                    print('FAIL: %s: rc=%d %s' % (name, p.returncode, p.stderr.strip()[-160:]))
                    continue
                ran += 1
                for t, b in INPUTS:
                    want = value(t, b)
                    try:
                        got = fp_eval.evaluate(out.read_bytes(), {'TEX0': t, 'TEX1': b})
                    except fp_eval.Unmodelled as error:
                        failed += 1
                        print('FAIL: %s: %s' % (name, error))
                        break
                    if any(abs(g - w) > 1e-3 for g, w in zip(got, want)):
                        failed += 1
                        print('FAIL: %s at %s, %s is %s, expected %s' % (name, t, b, got, want))
                        break
    if failed:
        raise SystemExit('vector-identity: FAIL %d of %d programs' % (failed, len(CASES) * 2))
    print('vector-identity: PASS %d programs' % ran)


if __name__ == '__main__':
    main()
