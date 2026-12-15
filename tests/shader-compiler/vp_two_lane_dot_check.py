"""A vertex dot of two components reads two components (vp-two-lane-dot).

`dot(float2, float2)` was emitted as DP3, so the product of the third
components was added.  The programs are EXECUTED with inputs whose third and
fourth components are not zero.

usage: vp_two_lane_dot_check.py <rsx-cg-compiler>
"""
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
from vp_pow_vector_check import evaluate

INPUTS = (([0.5, -1.25, 0.75, 1.5], [0.5, -0.5, 1.0, -2.0]), ([-0.375, 2.0, -4.0, 0.25], [1.5, 0.125, 3.0, 7.0]),
          ([0.0, 0.0, 5.0, -5.0], [-1.0, 2.0, -0.5, 0.5]), ([2.5, -0.75, -0.5, 3.0], [-2.25, -3.0, 0.5, -1.0]))


def compile_shader(compiler, work, stage, text):
    src, out = work / 's.cg', work / 's.bin'
    src.write_text(text, encoding='utf-8')
    out.unlink(missing_ok=True)
    p = subprocess.run([compiler, '-p', 'sce_%s_rsx' % stage, '--emit-container', str(out), str(src)],
                       capture_output=True, text=True, timeout=60)
    assert p.returncode == 0 and out.exists(), '%s refused (rc=%d): %s' % (text, p.returncode, p.stderr.strip()[-300:])
    return out.read_bytes()


def check(name, got, want, a, b):
    assert all(x is not None and abs(x - y) <= 1e-3 * max(1.0, abs(y)) for x, y in zip(got, want)), \
        '%s: a=%s b=%s gives %s, the source says %s' % (name, a, b, got, want)


MAIN = ('void main(float4 p : POSITION, %s a : TEXCOORD0, %s b : TEXCOORD1, out float4 op : POSITION, '
        'out float4 c : COLOR0) { op = p; c = %s; }')
dot = lambda x, y: sum(p * q for p, q in zip(x, y))
one = lambda f: lambda a, b: [f(a, b), 0.0, 0.0, 1.0]
CASES = {
    'declared_two': ('float2', 'float4(dot(a, b), 0, 0, 1)', one(lambda a, b: dot(a[:2], b[:2]))),
    'declared_half': ('half2', 'float4(dot(a, b), 0, 0, 1)', one(lambda a, b: dot(a[:2], b[:2]))),
    'selected': ('float4', 'float4(dot(a.xy, b.xy), 0, 0, 1)', one(lambda a, b: dot(a[:2], b[:2]))),
    'swizzled': ('float4', 'float4(dot(a.zw, b.yx), 0, 0, 1)', one(lambda a, b: a[2] * b[1] + a[3] * b[0])),
    'modified': ('float4', 'float4(dot(-a.wz, abs(b.yx)), 0, 0, 1)', one(lambda a, b: -a[3] * abs(b[1]) - a[2] * abs(b[0]))),
    'repeated': ('float4', 'float4(dot(a.xx, b.yy), 0, 0, 1)', one(lambda a, b: 2 * a[0] * b[1])),
    'literal': ('float4', 'float4(dot(a.xy, float2(0.5, -3.0)), 0, 0, 1)', one(lambda a, b: 0.5 * a[0] - 3 * a[1])),
    'literal_first': ('float4', 'float4(dot(float2(2.0, 0.25), a.wz), 0, 0, 1)', one(lambda a, b: 2 * a[3] + 0.25 * a[2])),
    'literal_same': ('float4', 'float4(dot(a.xy, float2(1.0, 1.0)), 0, 0, 1)', one(lambda a, b: a[0] + a[1])),
    'literal_negated': ('float4', 'float4(dot(-a.yx, -float2(0.5, -3.0)), 0, 0, 1)', one(lambda a, b: 0.5 * a[1] - 3 * a[0])),
    'self': ('float4', 'float4(dot(a.xy, a.xy), 0, 0, 1)', one(lambda a, b: dot(a[:2], a[:2]))),
    'used_wide': ('float4', 'dot(a.xy, b.xy) * a', lambda a, b: [dot(a[:2], b[:2]) * x for x in a]),
    'three_dots': ('float4', 'float4(dot(a.xy, b.xy), dot(a.zw, b.zw), dot(a.yx, b.xy), 1)',
                   lambda a, b: [dot(a[:2], b[:2]), dot(a[2:], b[2:]), a[1] * b[0] + a[0] * b[1], 1.0]),
    'three_components': ('float4', 'float4(dot(a.xyz, b.xyz), 0, 0, 1)', one(lambda a, b: dot(a[:3], b[:3]))),
    'four_components': ('float4', 'float4(dot(a, b), 0, 0, 1)', one(dot)),
}


def main():
    with tempfile.TemporaryDirectory(prefix='ps3dk-vp-two-lane-dot-') as temp:
        for name, (kind, value, want) in CASES.items():
            blob = compile_shader(sys.argv[1], Path(temp), 'vp', MAIN % (kind, kind, value))
            for a, b in INPUTS:
                got = evaluate(blob, {}, inputs={0: [0.5, -0.5, 0.25, 1.0], 8: list(a), 9: list(b)}, binary32=True)[1]
                check(name, got, want(a, b), a, b)
            print('PASS: ' + name, flush=True)
    print('vp-two-lane-dot: PASS')


if __name__ == '__main__':
    main()
