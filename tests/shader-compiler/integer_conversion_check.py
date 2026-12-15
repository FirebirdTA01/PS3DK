"""A float stored in an int loses its fraction (integer-conversion).

`int k = t.x;` kept the fraction of t.x, with exit 0 and no diagnostic: only an
explicit cast converted.  The programs are well formed, so each is compiled,
EXECUTED on chosen inputs and compared with the value computed here:
conversion cuts toward zero.

usage: integer_conversion_check.py <rsx-cg-compiler>
"""
from math import ceil, floor, trunc
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import fp_eval
from vp_pow_vector_check import evaluate as evaluate_vp

TOP = ('int cut(int k) { return k; } float twice(int k) { return k * 2; } int back(float x) { return x; } '
       'int2 pair(float2 x) { return x; } struct S { int k; float f; }; ')
FP = TOP + 'float4 main(float4 t : TEXCOORD0, float4 u : TEXCOORD1) : COLOR { float4 c; %s return c; }'
VP = TOP + ('void main(float4 p : POSITION, float4 t : TEXCOORD0, float4 u : TEXCOORD1, out float4 op : POSITION, '
            'out float4 c : COLOR0) { op = p; %s }')


one = lambda f: lambda t, u: [f(t, u)] * 4
# name: (body writing c, value from t and u)
CONVERSIONS = {
    'initializer': ('int k = t.x; c = k;', one(lambda t, u: trunc(t[0]))),
    'expression': ('int k = t.x * 2 + 0.25; c = k;', one(lambda t, u: trunc(t[0] * 2 + 0.25))),
    'assignment': ('int k; k = t.x; c = k;', one(lambda t, u: trunc(t[0]))),
    'argument': ('c = twice(t.x);', one(lambda t, u: trunc(t[0]) * 2)),
    'returned': ('c = back(t.x);', one(lambda t, u: trunc(t[0]))),
    'returned_vector': ('c = pair(t.xy).xyxy;', lambda t, u: [trunc(t[0]), trunc(t[1])] * 2),
    'vector': ('int3 k = t.xyz; c = float4(k, 1);', lambda t, u: [trunc(x) for x in t[:3]] + [1.0]),
    'arms': ('int k = 0; if (t.z > 2) k = t.x; else if (t.z > 0) k = t.y; else if (t.z > -1) k = 3; c = k;',
             lambda t, u: [trunc(t[0]) if t[2] > 2 else trunc(t[1]) if t[2] > 0 else 3.0 if t[2] > -1 else 0.0] * 4),
    'vector_assignment': ('int4 k = 0; k = t; c = k;', lambda t, u: [trunc(x) for x in t]),
    'component': ('int2 k = 0; k.y = t.x; c = k.xyxy;', lambda t, u: [0, trunc(t[0])] * 2),
    'member': ('S s; s.k = t.x; s.f = t.x; c = float4(s.k, s.f, 0, 1);', lambda t, u: [trunc(t[0]), t[0], 0, 1]),
    'element': ('int a[2]; a[0] = t.x; a[1] = t.y; c = a[0] + a[1];', one(lambda t, u: trunc(t[0]) + trunc(t[1]))),
    'compound_add': ('int k = 2; k += t.x; c = k;', one(lambda t, u: trunc(2 + t[0]))),
    'compound_multiply': ('int k = 3; k *= t.x; c = k;', one(lambda t, u: trunc(3 * t[0]))),
    'from_half': ('half h = t.x; int k = h; c = k;', one(lambda t, u: trunc(t[0]))),
    'ternary': ('int k = t.x > 0 ? t.y : t.z; c = k;', one(lambda t, u: trunc(t[1] if t[0] > 0 else t[2]))),
    'branch': ('int k = 0; if (t.x > 0) k = t.y; c = k;', one(lambda t, u: trunc(t[1]) if t[0] > 0 else 0)),
    'loop': ('int k = 0; for (int n = 0; n < 3; n++) k += t.x; c = k;',
             one(lambda t, u: trunc(trunc(trunc(t[0]) + t[0]) + t[0]))),
    'used_twice': ('int k = t.x; c = float4(k, t.x, k * t.y, 1);', lambda t, u: [trunc(t[0]), t[0], trunc(t[0]) * t[1], 1]),
    'cast': ('c = (int)t.x;', one(lambda t, u: trunc(t[0]))),
    'cast_whole': ('c = float4(int(floor(t.x)), (int2)ceil(t.yz), 1);', lambda t, u: [floor(t[0]), ceil(t[1]), ceil(t[2]), 1]),
    'cast_vector': ('c = float4((int3)t.xyz, 1);', lambda t, u: [trunc(x) for x in t[:3]] + [1.0]),
    'literal': ('int k = 2.75; c = k * u;', lambda t, u: [2 * x for x in u]),
    'negative_literal': ('int k = -2.75; c = k * u;', lambda t, u: [-2 * x for x in u]),
}
# Every way to give a float of width m to an integer of width n: the same width,
# a wider vector (its leading lanes) and a scalar (repeated).
WIDTHS = {}
def width_forms():
    name = lambda kind, n: kind if n == 1 else kind + str(n)
    spread = lambda x, n: {1: x, 2: x + '.xyxy', 3: x + '.xyzx', 4: x}[n]
    for n in range(1, 5):
        for m in range(1, 5):
            if m != 1 and m < n:
                continue
            target, source = name('int', n), {1: 't.y', 2: 't.yx', 3: 't.zxy', 4: 't'}[m]
            lanes = {1: [1], 2: [1, 0], 3: [2, 0, 1], 4: [0, 1, 2, 3]}[m]
            kept = [lanes[0]] * n if m == 1 else lanes[:n]
            order = {1: [0] * 4, 2: [0, 1, 0, 1], 3: [0, 1, 2, 0], 4: [0, 1, 2, 3]}[n]
            value = lambda t, u, kept=kept, order=order: [trunc(t[kept[i]]) * 2 for i in order]
            read = spread('k', n)
            forms = {
                'initializer': ('', '%s k = %s; k = k * 2; c = %s;' % (target, source, read)),
                'assignment': ('', '%s k = 0; k = %s; k = k * 2; c = %s;' % (target, source, read)),
                'argument': ('%s f(%s x) { return x * 2; } ' % (target, target),
                             '%s k = f(%s); c = %s;' % (target, source, read)),
                'returned': ('%s f(%s x) { return x; } ' % (target, name('float', m)),
                             '%s k = f(%s) * 2; c = %s;' % (target, source, read)),
                'member': ('struct M { %s k; }; ' % target, 'M s; s.k = %s; %s k = s.k * 2; c = %s;' % (source, target, read)),
                'element': ('', '%s a[2]; a[0] = 0; a[1] = %s; %s k = a[1] * 2; c = %s;' % (target, source, target, read)),
                'branch': ('', '%s k = 0; if (u.x > 0) k = %s; k = k * 2; c = %s;' % (target, source, read)),
                'out': ('void f(out %s x, float4 t) { x = %s; } ' % (target, source),
                        '%s k; f(k, t); k = k * 2; c = %s;' % (target, read)),
            }
            forms['inout'] = ('void f(inout %s x, float4 t) { x = %s + 0 * x; } ' % (target, source) if m == n else
                              'void f(inout %s x, float4 t) { x = %s; } ' % (target, source),
                              '%s k = 1; f(k, t); k = k * 2; c = %s;' % (target, read))
            for form, (top, body) in forms.items():
                WIDTHS['%s_%d_from_%d' % (form, n, m)] = (top, body, value)
width_forms()
# Values that are whole already: the program must not grow.
WHOLE = {
    'floor': ('int k = floor(t.x); c = k;', 'float k = floor(t.x); c = k;'),
    'cast': ('c = int(floor(t.x));', 'c = floor(t.x);'),
    'cast_vector': ('c = (int4)ceil(t);', 'c = ceil(t);'),
    'selected': ('int k = t.x > 0 ? 3 : 5; c = k * u;', 'float k = t.x > 0 ? 3 : 5; c = k * u;'),
    'sum': ('int a = floor(t.x); int b = floor(t.y); int k = a + b * 2; c = k;',
            'float a = floor(t.x); float b = floor(t.y); float k = a + b * 2; c = k;'),
}
# Array indices in a vertex program, k = int(t.x).  A read of u[k] that does not
# count (the other arm of a selection, a weight of 0) says nothing about the
# sign of k, so v[k + 5] needs the complete cut.
INDEXED = ('uniform float4 u[8]; uniform float4 v[16]; void main(float4 p : POSITION, float4 t : TEXCOORD0, '
           'out float4 op : POSITION, out float4 c : COLOR0) { op = p; int k = t.x; %s }')
U, V = (lambda k: [100.0 + k, 0.5, k, 1.0]), (lambda k: [200.0 + k, 0.25, k, 2.0])
INDICES = {
    'offset': ('c = v[k + 5];', lambda t: V(trunc(t[0]) + 5)),
    'offset_below': ('c = v[k + 5] - v[k + 4];', lambda t: [1.0, 0.0, 1.0, 0.0]),
    'ternary': ('c = t.y > 0 ? u[k] : v[k + 5];', lambda t: U(trunc(t[0])) if t[1] > 0 else V(trunc(t[0]) + 5)),
    'if_else': ('if (t.y > 0) c = u[k]; else c = v[k + 5];',
                lambda t: U(trunc(t[0])) if t[1] > 0 else V(trunc(t[0]) + 5)),
    'own_sign': ('c = k < 0 ? v[k + 5] : u[k];', lambda t: U(trunc(t[0])) if trunc(t[0]) >= 0 else V(trunc(t[0]) + 5)),
    'nested': ('c = t.y > 0 ? u[k] : t.z > 0 ? v[k + 5] : v[k + 6];',
               lambda t: U(trunc(t[0])) if t[1] > 0 else V(trunc(t[0]) + (5 if t[2] > 0 else 6))),
    'weight': ('c = lerp(v[k + 5], u[k], step(0.5, t.y));',
               lambda t: U(trunc(t[0])) if t[1] > 0 else V(trunc(t[0]) + 5)),
    'absolute': ('k = abs(t.x); c = v[k + 1];', lambda t: V(trunc(abs(t[0])) + 1)),
}
def vectors():
    for t in ([2.75, 1.5, -0.75, 3.0], [-2.75, -1.5, 0.75, -3.0], [0.0, -0.25, 5.999, -5.999], [0.5, 1000.5, -1000.5, 7.25],
              [-0.5, -7.0, 7.0, 0.0], [3.0, 2.5, -2.5, 1.0]):
        yield t, [0.5, -0.25, 2.0, 1.0]


def compile_shader(compiler, work, stage, text, log=None):
    src, out = work / 's.cg', work / 's.bin'
    src.write_text(text, encoding='utf-8')
    out.unlink(missing_ok=True)
    p = subprocess.run([compiler, '-p', 'sce_%s_rsx' % stage, '--emit-container', str(out), str(src)],
                       capture_output=True, text=True, timeout=60)
    assert p.returncode == 0 and out.exists(), '%s refused (rc=%d): %s' % (text, p.returncode, p.stderr.strip()[-300:])
    if log is not None:
        log.append(p.stderr)
    return out.read_bytes()


def refused(compiler, work, stage, text, message):
    src, out = work / 's.cg', work / 's.bin'
    src.write_text(text, encoding='utf-8')
    out.unlink(missing_ok=True)
    p = subprocess.run([compiler, '-p', 'sce_%s_rsx' % stage, '--emit-container', str(out), str(src)],
                       capture_output=True, text=True, timeout=60)
    assert p.returncode == 1 and not out.exists() and 'C1113: ' + message in p.stderr, '%s: rc=%d %s' % (
        text, p.returncode, p.stderr.strip()[-300:])


def run(stage, blob, t, u):
    if stage == 'fp':
        return fp_eval.evaluate(blob, {'TEX0': list(t), 'TEX1': list(u)})
    return evaluate_vp(blob, {}, inputs={0: [0.5, -0.5, 0.25, 1.0], 8: list(t), 9: list(u)}, binary32=True,
                       predication=True)[1]


def check(label, got, want, shown):
    for lane, (x, y) in enumerate(zip(got, want)):
        assert x is not None and abs(x - y) <= 1e-4 * max(1.0, abs(y)), '%s: %s gives %s in %s, expected %s' % (
            label, shown, x, 'xyzw'[lane], y)


def main():
    compiler = sys.argv[1]
    size = lambda blob: struct.unpack_from('>I', blob, 24)[0] // 16
    with tempfile.TemporaryDirectory(prefix='ps3dk-integer-conversion-') as temp:
        work = Path(temp)
        for stage, form in (('fp', FP), ('vp', VP)):
            for name, (body, value) in CONVERSIONS.items():
                blob = compile_shader(compiler, work, stage, form % body)
                for t, u in vectors():
                    check(stage + '_' + name, run(stage, blob, t, u), value(t, u), 't=%s' % t)
                print('PASS: %s_%s' % (stage, name), flush=True)

            wrong = []
            for name, (top, body, value) in WIDTHS.items():
                try:
                    blob = compile_shader(compiler, work, stage, top + form % body)
                    for t, u in vectors():
                        check(stage + '_' + name, run(stage, blob, t, u), value(t, u), 't=%s' % t)
                except AssertionError as error:
                    wrong.append(str(error))
            assert not wrong, '%d of %d width programs: %s' % (len(wrong), len(WIDTHS), '\n'.join(wrong))
            print('PASS: %s, %d width programs' % (stage, len(WIDTHS)), flush=True)

            for name, (whole, plain) in WHOLE.items():
                a, b = (size(compile_shader(compiler, work, stage, form % x)) for x in (whole, plain))
                assert a <= b, '%s_%s: %d instruction slots, %d with a float' % (stage, name, a, b)
                print('PASS: %s_whole_%s' % (stage, name), flush=True)

        # An out or inout argument of another type is refused (C1113), and the
        # message names both types.  The established compiler refuses the same.
        types = ['float', 'half', 'fixed', 'int', 'short', 'char', 'bool', 'float2', 'half2', 'int2', 'float3x3', 'half3x3']
        shape = lambda t: '3x3' if '3x3' in t else t[-1] if t[-1] == '2' else ''
        for stage, form in (('fp', FP), ('vp', VP)):
            for storage in ('out', 'inout'):
                for given in types:
                    for wanted in types:
                        if shape(given) != shape(wanted) and (given, wanted) != ('float', 'float2'):
                            continue
                        if wanted == 'half3x3':
                            continue    # storing rows of a local half3x3 is refused for another reason
                        body = ('x[0] = 1; x[1] = 1; x[2] = 1;' if shape(wanted) == '3x3' else 'x = 1;')
                        start = 'v[0] = 0; v[1] = 0; v[2] = 0;' if shape(given) == '3x3' else 'v = 0;'
                        read = {'3x3': 'float4(v[0], 1)', '2': 'float4(v, 0, 1)', '': 'v'}[shape(given)]
                        text = 'void f(%s %s x) { %s } ' % (storage, wanted, body) + form % (
                            '%s v; %s f(v); c = %s;' % (given, start, read))
                        if given == wanted:
                            log = []
                            compile_shader(compiler, work, stage, text, log)
                            assert 'C1113' not in log[0], log[0]
                        else:
                            refused(compiler, work, stage, text,
                                    'actual parameter #1 is %s, but the formal out parameter ("x") is %s' % (given, wanted))
            # Also in a function that is never called, for a lane and for a member.
            for top, body in (('float h(float4 t) { float v = t.x; f(v); return v; } ', 'c = t;'),
                              ('', 'c = t; f(c.x);'), ('struct M { float a; }; ', 'M s; s.a = 1; f(s.a); c = s.a;')):
                refused(compiler, work, stage, 'void f(inout int x) { x = 1; } ' + top + form % body,
                        'actual parameter #1 is float, but the formal out parameter ("x") is int')
            print('PASS: %s, each out argument of another type is refused' % stage, flush=True)

        constants = {'%s[%d]' % (n, k): f(k) for n, f, count in (('u', U, 8), ('v', V, 16)) for k in range(count)}
        for name, (body, value) in INDICES.items():
            blob = compile_shader(compiler, work, 'vp', INDEXED % body)
            for x, y in ((2.5, 1), (0.0, 1), (3.0, 1), (2.5, -1), (0.0, -1), (-0.5, -1), (-1.5, -1), (-3.25, -1), (-4.0, -1)):
                for z in (1, -1):
                    t = [x, y, z, 1.0]
                    got = evaluate_vp(blob, constants, inputs={0: [0.5, -0.5, 0.25, 1.0], 8: t}, binary32=True,
                                      predication=True, indexed_constants=True)[1]
                    check('vp_index_' + name, got, value(t), 't=%s' % t)
            print('PASS: vp_index_%s' % name, flush=True)

    print('integer-conversion: PASS')


if __name__ == '__main__':
    main()
