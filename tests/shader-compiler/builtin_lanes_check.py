"""Built-in functions read and write the lanes their operands name (builtin-lanes).

A lowering that sets a fixed lane on an operand, or reads one lane of a register
that was written as a vector, compiles with exit 0 and gives a wrong value:
vertex length(t.yzw) was length(t.xyz), log(t) was log(t.x) in every lane,
x % y.z took y.x and pow(max(dot(a, b), k.y), e) took k.x.  Every built-in runs
on selected lanes of inputs and uniforms and is compared with the value
computed here; where the fragment evaluator has no such instruction, programs
that name different lanes must differ.

usage: builtin_lanes_check.py <rsx-cg-compiler>
"""
from itertools import product
from pathlib import Path
import math
import struct
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import fp_eval
from vp_pow_vector_check import evaluate as evaluate_vp

HEAD = 'uniform float4 k; '
FP = HEAD + 'float4 main(float4 t : TEXCOORD0, float4 u : TEXCOORD1) : COLOR { float4 c; %s return c; }'
VP = HEAD + ('void main(float4 p : POSITION, float4 t : TEXCOORD0, float4 u : TEXCOORD1, out float4 op : POSITION, '
             'out float4 c : COLOR0) { op = p; %s }')
# No two lanes are multiples of each other: normalize would hide a lost selection.
U = [0.55, -0.35, 0.8, 1.3]
K = [0.2, 0.45, 1.7, 2.2]


def lanes(v, names):
    return [v['xyzw'.index(n)] for n in names]


def dot(a, b):
    return sum(x * y for x, y in zip(a, b))


def unit(a):
    return [x / math.sqrt(dot(a, a)) for x in a]


def reflect(i, n):
    return [x - 2 * dot(i, n) * y for x, y in zip(i, n)]


def refract(i, n, eta):
    d = dot(i, n)
    q = 1 - eta * eta * (1 - d * d)
    return [0.0] * 3 if q < 0 else [eta * x - (eta * d + math.sqrt(q)) * y for x, y in zip(i, n)]


def cross(a, b):
    return [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]


def smoothstep(a, b, x):
    s = min(1.0, max(0.0, (x - a) / (b - a)))
    return s * s * (3 - 2 * s)


ALL = {}


def form(name, body, value, stages=('fp', 'vp')):
    assert name not in ALL
    ALL[name] = (body, value, stages)


# One vector operand: an input and a uniform, every width.
for source, pick in (('t', lambda t: t), ('k', lambda t: K)):
    for sel in ('yx', 'zw', 'yzw', 'wzy', 'xxy', 'zxy', 'wzyx', 'yxwz'):
        pad = sel + sel[-1] * (4 - len(sel))
        fill = '.' + 'xyzw'[:len(sel)] + 'xyzw'[len(sel) - 1] * (4 - len(sel))
        name = '%s_%s' % (source, sel)
        form('length_' + name, 'c = length(%s.%s);' % (source, sel),
             lambda t, p=pick, s=sel: [math.sqrt(dot(lanes(p(t), s), lanes(p(t), s)))] * 4)
        form('normalize_' + name, 'c = normalize(%s.%s)%s;' % (source, sel, fill),
             lambda t, p=pick, s=sel: (lambda n: n + [n[-1]] * (4 - len(s)))(unit(lanes(p(t), s))))
        # The evaluator has no such fragment instructions: vertex only.
        for call, f in (('log', math.log), ('log10', math.log10), ('log2', math.log2)):
            form('%s_%s' % (call, name), 'c = %s(abs(%s.%s))%s;' % (call, source, sel, fill),
                 lambda t, p=pick, s=pad, f=f: [f(abs(x)) for x in lanes(p(t), s)], ('vp',))
        for call, f in (('exp', math.exp), ('exp2', lambda x: 2.0 ** x)):
            form('%s_%s' % (call, name), 'c = %s(%s.%s)%s;' % (call, source, sel, fill),
                 lambda t, p=pick, s=pad, f=f: [f(x) for x in lanes(p(t), s)], ('vp',))
        for call, f in (('sqrt', math.sqrt), ('rsqrt', lambda x: 1 / math.sqrt(x))):
            form('%s_%s' % (call, name), 'c = %s(abs(%s.%s))%s;' % (call, source, sel, fill),
                 lambda t, p=pick, s=pad, f=f: [f(abs(x)) for x in lanes(p(t), s)], ('vp',))
        for call, f in (('floor', math.floor), ('ceil', math.ceil), ('frac', lambda x: x - math.floor(x)),
                        ('abs', abs), ('sign', lambda x: (x > 0) - (x < 0))):
            form('%s_%s' % (call, name), 'c = %s(%s.%s)%s;' % (call, source, sel, fill),
                 lambda t, p=pick, s=pad, f=f: [f(x) for x in lanes(p(t), s)])

# Two and three operands, with a selection on each.
for a, b in product(('yzw', 'wzy', 'xxy'), ('zyx', 'yxw')):
    n = '_%s_%s' % (a, b)
    tu = lambda f, a=a, b=b: lambda t: f(lanes(t, a), lanes(U, b))
    w = lambda f: lambda p, q: f(p, q) + [1.0]
    form('dot' + n, 'c = dot(t.%s, u.%s);' % (a, b), tu(lambda p, q: [dot(p, q)] * 4))
    form('reflect' + n, 'c = float4(reflect(t.%s, u.%s), 1);' % (a, b), tu(w(reflect)))
    form('refract' + n, 'c = float4(refract(t.%s, u.%s, 0.75), 1);' % (a, b),
         tu(w(lambda p, q: refract(p, q, 0.75))), ('vp',))
    form('cross' + n, 'c = float4(cross(t.%s, u.%s), 1);' % (a, b), tu(w(cross)))
    form('min_max' + n, 'c = float4(min(t.%s, u.%s) + 2 * max(t.%s, u.%s), 1);' % (a, b, a, b),
         tu(lambda p, q: [min(x, y) + 2 * max(x, y) for x, y in zip(p, q)] + [1.0]))
    form('step' + n, 'c = float4(step(t.%s, u.%s), 1);' % (a, b),
         tu(lambda p, q: [float(y >= x) for x, y in zip(p, q)] + [1.0]), ('vp',))   # fragment: colour-bank-flag
    form('lerp' + n, 'c = float4(lerp(t.%s, u.%s, t.%s), 1);' % (a, b, b),
         lambda t, a=a, b=b: [x + s * (y - x) for x, y, s in zip(lanes(t, a), lanes(U, b), lanes(t, b))] + [1.0])
    form('clamp' + n, 'c = float4(clamp(t.%s, k.x, k.y), 1);' % (a if b == 'zyx' else b),
         lambda t, s=a if b == 'zyx' else b: [min(K[1], max(K[0], x)) for x in lanes(t, s)] + [1.0]) if n not in (
        '_wzy_yxw', '_xxy_yxw') else None
for y in 'xyzw':
    v = 'xyzw'.index(y)
    form('fmod_' + y, 'c = fmod(t.wzyx, u.%s);' % y, lambda t, v=v: [math.fmod(x, U[v]) for x in lanes(t, 'wzyx')])
    form('max_dot_' + y, 'c = max(dot(u.xyz, t.yzw), k.%s);' % y, lambda t, v=v: [max(dot(U[:3], t[1:]), K[v])] * 4)
    form('pow_' + y, 'c = pow(abs(t.wzyx), k.%s);' % y, lambda t, v=v: [abs(x) ** K[v] for x in lanes(t, 'wzyx')], ('vp',))
    form('pow_base_' + y, 'c = pow(abs(t.%s), k.yxwz);' % y,
         lambda t, v=v: [abs(t[v]) ** x for x in lanes(K, 'yxwz')], ('vp',))
    form('smoothstep_' + y, 'c = smoothstep(k.x, k.w, t.%s);' % y, lambda t, v=v: [smoothstep(K[0], K[3], t[v])] * 4, ('fp',))
    # Whole positive values, so that every compiler state agrees on the result.
    if y in 'yzw':
        form('remainder_' + y, 'int4 d = int4(floor(u * 4 + 3)); int x = floor(abs(t.z) * 9); c = x %% d.%s;' % y,
             lambda t, v=v: [math.floor(abs(t[2]) * 9) % math.floor(U[v] * 4 + 3)] * 4, ('fp',))

# Fragment programs that name another lane must be other programs.
DIFFER = {
    'specular_limit': 'float p = pow(max(dot(t.xyz, u.xyz), k.%s), 8.5); c = float4(p, p, p, 1);',
    'specular_exponent': 'float p = pow(max(dot(t.xyz, u.xyz), 0.1), k.%s); c = float4(p, p, p, 1);',
    'lit_exponent': 'c = lit(t.x, u.y, k.%s);', 'lit_diffuse': 'c = lit(t.%s, u.y, k.x);', 'lit_specular': 'c = lit(t.x, u.%s, k.x);',
    'log': 'c = log(k.%s);', 'exp': 'c = exp(k.%s);', 'sin': 'c = sin(k.%s);', 'tan': 'c = tan(k.%s);',
    'atan2': 'c = atan2(t.%s, u.x);',
}


def compile_shader(compiler, work, stage, body):
    src, out = work / 's.cg', work / 's.bin'
    text = (FP if stage == 'fp' else VP) % body
    src.write_text(text, encoding='utf-8')
    out.unlink(missing_ok=True)
    p = subprocess.run([compiler, '-p', 'sce_%s_rsx' % stage, '--emit-container', str(out), str(src)],
                       capture_output=True, text=True, timeout=60)
    assert p.returncode == 0 and out.exists(), '%s refused (rc=%d): %s' % (text, p.returncode, p.stderr.strip()[-300:])
    return out.read_bytes()


def patched(blob):
    """The fragment program with k written into its embedded constants."""
    u = lambda off: struct.unpack_from('>I', blob, off)[0]
    out, code = bytearray(blob), u(28)
    for base in range(u(16), u(16) + 48 * u(12), 48):
        name = blob[u(base + 16):blob.index(0, u(base + 16))]
        if name == b'k' and u(base + 24):
            at = u(base + 24)
            for n in range(u(at)):
                for lane in range(4):
                    raw = struct.pack('>f', K[lane])
                    where = code + u(at + 4 + 4 * n) + 4 * lane
                    out[where:where + 4] = raw[2:] + raw[:2]
    return bytes(out)


def run(stage, blob, t):
    if stage == 'fp':
        return fp_eval.evaluate(patched(blob), {'TEX0': list(t), 'TEX1': list(U)}, zero_temps=True)
    return evaluate_vp(blob, {'k': K}, inputs={0: [0.5, -0.5, 0.25, 1.0], 8: list(t), 9: list(U)}, binary32=True,
                       predication=True)[1]


def main():
    compiler, bad, ran, skipped = sys.argv[1], 0, 0, 0
    vectors = list(product((-1.5, 0.3, 2.7), repeat=4))[::4] + [(0.3, -0.7, 1.9, 2.3), (-2.1, 0.9, 0.4, 1.7)]
    with tempfile.TemporaryDirectory(prefix='ps3dk-builtin-lanes-') as temp:
        work = Path(temp)
        for name, (body, value, stages) in ALL.items():
            for stage in stages:
                blob, wrong = compile_shader(compiler, work, stage, body), []
                for t in vectors:
                    try:
                        got = run(stage, blob, t)
                    except fp_eval.Unmodelled as reason:
                        assert stage == 'fp' and name.startswith(('length', 'normalize', 'smoothstep', 'fmod')), (name, reason)
                        skipped += 1
                        break
                    want = value(t)
                    if any(x is None or not abs(x - y) <= 2e-3 * max(1.0, abs(y)) for x, y in zip(got, want)):
                        wrong.append('t=%s gives %s, expected %s' % (t, got, want))
                ran += 1
                if wrong:
                    bad += 1
                    print('FAIL: %s_%s %d of %d, %s' % (stage, name, len(wrong), len(vectors), wrong[0]), flush=True)
        for name, body in DIFFER.items():
            blobs = [compile_shader(compiler, work, 'fp', body % lane) for lane in 'xyzw']

            ucode = {patched(b)[struct.unpack_from('>I', b, 28)[0]:][:struct.unpack_from('>I', b, 24)[0]] for b in blobs}
            ran += 1
            if len(ucode) != 4:
                bad += 1
                print('FAIL: fp_%s: %d different programs for the four lanes' % (name, len(ucode)), flush=True)
    assert not bad, '%d of %d programs wrong' % (bad, ran)
    print('builtin-lanes: PASS %d programs, %d of them fragment programs the evaluator cannot run' % (ran, skipped))


if __name__ == '__main__':
    main()
