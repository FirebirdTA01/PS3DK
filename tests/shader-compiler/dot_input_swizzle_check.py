"""A dot product reads the lanes its operands name (dot-input-swizzle).

A fragment instruction reads one input, so dot(u.xyz, t.yzw) copies the second
one to a register first.  The copy took xyz whatever the operand named: the
result was dot(u.xyz, t.xyz), with exit 0 and no diagnostic.  Every program is
compiled, EXECUTED on chosen inputs and compared with the value computed here.

usage: dot_input_swizzle_check.py <rsx-cg-compiler>
"""
from itertools import product
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import fp_eval
from vp_pow_vector_check import evaluate as evaluate_vp

FP = 'float4 main(float4 t : TEXCOORD0, float4 u : TEXCOORD1) : COLOR { float4 c; %s return c; }'
VP = ('void main(float4 p : POSITION, float4 t : TEXCOORD0, float4 u : TEXCOORD1, out float4 op : POSITION, '
      'out float4 c : COLOR0) { op = p; %s }')
U = [0.5, -0.25, 0.75, 1.0]

lanes = lambda v, names: [v['xyzw'.index(n)] for n in names]
dot = lambda a, b: sum(x * y for x, y in zip(a, b))
pair = lambda a, b: lambda t: [dot(lanes(U, a), lanes(t, b))] * 4

FORMS = {'%s_%s' % (a, b): ('c = dot(u.%s, t.%s);' % (a, b), pair(a, b))
         for a in ('xyz', 'zyx', 'yzw') for b in ('xyz', 'yzw', 'zyx', 'xyw', 'xxx', 'wzy', 'yxz')}
FORMS.update({
    'four': ('c = dot(u, t.wzyx);', pair('xyzw', 'wzyx')),
    'negated': ('c = dot(u.xyz, -t.yzw);', lambda t: [-dot(U[:3], t[1:])] * 4),
    'absolute': ('c = dot(u.xyz, abs(t.yzw));', lambda t: [dot(U[:3], [abs(x) for x in t[1:]])] * 4),
    'variable': ('float3 b = t.yzw; c = dot(u.xyz, b);', pair('xyz', 'yzw')),
    'condition': ('c = dot(u.xyz, t.yzw) < 0 ? t : -t;', lambda t: [x if dot(U[:3], t[1:]) < 0 else -x for x in t]),
    'both': ('c = dot(u.xyz, t.yzw) + 2 * dot(u.xyz, t.xyz);',
             lambda t: [dot(U[:3], t[1:]) + 2 * dot(U[:3], t[:3])] * 4),
    'matrix': ('c = mul(float3x3(u.xyz, u.yzx, u.zxy), t.yzw).xyzz;',
               lambda t: [dot(lanes(U, r), t[1:]) for r in ('xyz', 'yzx', 'zxy', 'zxy')]),
})
FRAGMENT_ONLY = {
    'faceforward': ('c = float4(faceforward(t.xyz, u.xyz, t.yzw), 1);',
                    lambda t: [x if dot(U[:3], t[1:]) < 0 else -x for x in t[:3]] + [1.0]),
}
# The same number of instruction slots as without the selection.
COST = (('c = dot(u.xyz, t.yzw);', 'c = dot(u.xyz, t.xyz);'), ('c = dot(u.zyx, t.yzw);', 'c = dot(u.zyx, t.xyz);'))


def compile_shader(compiler, work, stage, text):
    src, out = work / 's.cg', work / 's.bin'
    src.write_text(text, encoding='utf-8')
    out.unlink(missing_ok=True)
    p = subprocess.run([compiler, '-p', 'sce_%s_rsx' % stage, '--emit-container', str(out), str(src)],
                       capture_output=True, text=True, timeout=60)
    assert p.returncode == 0 and out.exists(), '%s refused (rc=%d): %s' % (text, p.returncode, p.stderr.strip()[-300:])
    return out.read_bytes()


def run(stage, blob, t):
    if stage == 'fp':
        return fp_eval.evaluate(blob, {'TEX0': list(t), 'TEX1': list(U)})
    return evaluate_vp(blob, {}, inputs={0: [0.5, -0.5, 0.25, 1.0], 8: list(t), 9: list(U)}, binary32=True,
                       predication=True)[1]


def main():
    compiler, bad = sys.argv[1], 0
    with tempfile.TemporaryDirectory(prefix='ps3dk-dot-input-swizzle-') as temp:
        work = Path(temp)
        for stage, form, forms in (('fp', FP, {**FORMS, **FRAGMENT_ONLY}), ('vp', VP, FORMS)):
            for name, (body, value) in forms.items():
                blob, wrong = compile_shader(compiler, work, stage, form % body), []
                for t in product((-1.5, 0.25, 2.5), repeat=4):
                    got, want = run(stage, blob, t), value(t)
                    if any(x is None or abs(x - y) > 1e-4 * max(1.0, abs(y)) for x, y in zip(got, want)):
                        wrong.append('t=%s gives %s, expected %s' % (t, got, want))
                bad += bool(wrong)
                print('%s: %s_%s%s' % ('FAIL' if wrong else 'PASS', stage, name,
                                      ' %d of 81, %s' % (len(wrong), wrong[0]) if wrong else ''), flush=True)
        for named, plain in COST:
            a, b = (struct.unpack_from('>I', compile_shader(compiler, work, 'fp', FP % x), 24)[0] for x in (named, plain))
            bad += a > b
            print('%s: cost %s %d slots, %d without the selection' % ('FAIL' if a > b else 'PASS', named, a // 16, b // 16))
    assert not bad, '%d cases wrong' % bad
    print('dot-input-swizzle: PASS')


if __name__ == '__main__':
    main()
