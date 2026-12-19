#!/usr/bin/env python3
"""Whole-struct assignment and `out` struct parameters, judged by values.

`m = l;` gives every member of m the value l's member has at that moment,
whatever kind of variable m is.  An `out` struct parameter of the entry
function holds, for every member, the value it has where the function ends.
Each case runs in up to four programs: m returned from a vertex entry, m as its
`out` parameter, and m read member by member in a vertex and a fragment entry.
"""
import random
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import fp_eval
from vp_pow_vector_check import evaluate as evaluate_vp

TOP = ('struct D { float4 c : COLOR0; float4 e : TEXCOORD1; }; '
       'D h(float4 q, float4 r) { D k; k.c = q * 2; k.e = r; return k; } '
       'D g(float4 q, float4 r) { D k; k.c = r; k.e = q * 0.5; D n; n = k; return n; } '
       'float4 s(D q) { q.c.x = 7; return q.c + q.e; } ')
LOCAL = 'D l; l.c = a; l.e = b; '


def mul(v, k):
    return [x * k for x in v]


def put(v, **lanes):
    out = list(v)
    for lane, value in lanes.items():
        out['xyzw'.index(lane)] = value
    return out


def loop(a, b):
    for _ in range(2):
        a = [x * 0.5 + y for x, y in zip(a, b)]
    return a


# body (m is declared by the program), value of m.c, value of m.e
CASES = {
    'copy': ('m = l;', lambda a, b: a, lambda a, b: b),
    'call': ('m = h(a, b);', lambda a, b: mul(a, 2), lambda a, b: b),
    'call_copies': ('m = g(a, b);', lambda a, b: b, lambda a, b: mul(a, 0.5)),
    'change_after': ('m = l; m.c.w = 1;', lambda a, b: put(a, w=1.0), lambda a, b: b),
    'member_after': ('m = l; m.e = a * 3;', lambda a, b: a, lambda a, b: mul(a, 3)),
    'source_after': ('m = l; l.c = b;', lambda a, b: a, lambda a, b: b),
    'source_lane_after': ('m = l; l.c.x = 9;', lambda a, b: a, lambda a, b: b),
    'twice': ('m = l; l.c = b; m = l;', lambda a, b: b, lambda a, b: b),
    'self': ('m = l; m = m;', lambda a, b: a, lambda a, b: b),
    'swap': ('m = h(a, b); D n; n = m; m = l; l = n; m.e = l.c;', lambda a, b: a, lambda a, b: mul(a, 2)),
    'chain': ('D n; m = n = l; n.c = b;', lambda a, b: a, lambda a, b: b),
    'chain_call': ('D n; n = m = h(a, b); m.e = n.c;', lambda a, b: mul(a, 2), lambda a, b: mul(a, 2)),
    'if': ('m = l; if (a.x > 0) m = h(a, b);', lambda a, b: mul(a, 2) if a[0] > 0 else a, lambda a, b: b),
    'if_else': ('if (a.x > 0) m = l; else m = g(a, b);', lambda a, b: a if a[0] > 0 else b,
                lambda a, b: b if a[0] > 0 else mul(a, 0.5)),
    'if_member': ('m = l; if (a.x > 0) m.c = b;', lambda a, b: b if a[0] > 0 else a, lambda a, b: b),
    'if_component': ('m = l; if (a.x > 0) m.c.w = 1;', lambda a, b: put(a, w=1.0) if a[0] > 0 else a,
                     lambda a, b: b),
    'if_both': ('m.e = b; if (a.x > 0) m.c = b; else m.c = a * 2;',
                lambda a, b: b if a[0] > 0 else mul(a, 2), lambda a, b: b),
    'nested_if': ('m = l; if (a.x > 0) { m.e = a; if (b.x > 0) m = h(b, a); }',
                  lambda a, b: mul(b, 2) if a[0] > 0 and b[0] > 0 else a, lambda a, b: a if a[0] > 0 else b),
    'loop': ('m = l; for (int i = 0; i < 2; i++) { l.c = l.c * 0.5 + b; m = l; }', loop, lambda a, b: b),
    'components': ('m.c.xyz = a.xyz; m.c.w = b.x; m.e.zw = b.zw; m.e.xy = a.yx;',
                   lambda a, b: put(a, w=b[0]), lambda a, b: [a[1], a[0], b[2], b[3]]),
    'single_components': ('m.c.x = a.y; m.c.y = a.x; m.c.z = 2; m.c.w = b.w; m.e = b;',
                          lambda a, b: [a[1], a[0], 2.0, b[3]], lambda a, b: b),
    'argument': ('m = l; m.e = s(m);', lambda a, b: a, lambda a, b: [x + y for x, y in zip(put(a, x=7.0), b)]),
    'read_back': ('m = l; m.e = m.c * 2; m.c = m.e + b;',
                  lambda a, b: [x * 2 + y for x, y in zip(a, b)], lambda a, b: mul(a, 2)),
    'constructor': ('m = l; D n = m; n.c.y = 4; m = n;', lambda a, b: put(a, y=4.0), lambda a, b: b),
}
VERTEX = 'float4 p : POSITION, float4 a : TEXCOORD0, float4 b : TEXCOORD1, out float4 oP : POSITION'
FRAGMENT = 'float4 a : TEXCOORD0, float4 b : TEXCOORD1'
FORMS = {
    'returned': ('vp', 'D main(%s) { oP = p; %sD m; %%s return m; }' % (VERTEX, LOCAL)),
    'out': ('vp', 'void main(%s, out D m) { oP = p; %s%%s }' % (VERTEX, LOCAL)),
    'out_return': ('vp', 'void main(%s, out D m) { oP = p; %s%%s return; }' % (VERTEX, LOCAL)),
    'read': ('vp', 'void main(%s, out float4 c : COLOR0, out float4 e : TEXCOORD1) '
                   '{ oP = p; %sD m; %%s c = m.c; e = m.e; }' % (VERTEX, LOCAL)),
    'fragment': ('fp', 'float4 main(%s) : COLOR { %sD m; %%s return m.c * 2 + m.e; }' % (FRAGMENT, LOCAL)),
}

K = 'struct K { float4 a : TEXCOORD0; float4 b : TEXCOORD1; }; '
VI = K + 'struct I { float4 p : POSITION; K k; }; float4 f(I q) { return q.k.a * q.k.b + q.k.a; } '
FI = K + 'struct I { K k; float4 z : TEXCOORD2; }; float4 f(I q) { return q.k.a * q.k.b + q.k.a; } '
# Input structs: body, expression, the value of member a
INPUTS = {
    'whole': ('I l = i; l.k.a.w = 1;', 'l.k.a * l.k.b + l.k.a', lambda a, b: put(a, w=1.0)),
    'whole_argument': ('I l = i; l.k.a.w = 1;', 'f(l)', lambda a, b: put(a, w=1.0)),
    'whole_assigned': ('I l; l = i; l.k.a.w = 1;', 'f(l)', lambda a, b: put(a, w=1.0)),
    'inner': ('K l = i.k; l.a.w = 1;', 'l.a * l.b + l.a', lambda a, b: put(a, w=1.0)),
    'inner_assigned': ('K l; l = i.k; l.a.x = l.b.y;', 'l.a * l.b + l.a', lambda a, b: put(a, x=b[1])),
    'into_inner': ('I l = i; K n; n.a = i.k.b; n.b = i.k.b; l.k = n;', 'f(l)', lambda a, b: b),
    'input_before': ('i.k.a.w = 5; I l; l = i;', 'f(l)', lambda a, b: put(a, w=5.0)),
    'input_after': ('I l = i; i.k.a.w = 5;', 'f(l)', lambda a, b: a),
}

# A file-scope `static` struct written in a helper: body, value of the color
G = ('struct S { float4 x; float4 y; }; static S g; '
     'void w(float4 v) { g.x = v; } void n(float4 v) { g.x.w = 0.5; g.y = v; } '
     'void c(float4 v) { S k; k.x = v; k.y = v * 3; g = k; } void o(float4 v) { w(v); g.y = g.x * 2; } '
     'float4 l(float4 v) { S g; g.x = v; g.y = v; w(v * 4); return g.x; } ')
STATIC = {
    'member': ('g.x = a; w(b);', 'g.x', lambda a, b: b),
    'component': ('g.x = a; n(b);', 'g.x + g.y', lambda a, b: [x + y for x, y in zip(put(a, w=0.5), b)]),
    'first_use': ('w(b); g.y = a;', 'g.x * 2 + g.y', lambda a, b: [2 * y + x for x, y in zip(a, b)]),
    'copied': ('g.x = a; g.y = a; c(b);', 'g.x + g.y', lambda a, b: mul(b, 4)),
    'nested_call': ('g.x = a; o(b);', 'g.x + g.y', lambda a, b: mul(b, 3)),
    'one_branch': ('g.x = a; if (a.x > 0) w(b);', 'g.x', lambda a, b: b if a[0] > 0 else a),
    'loop': ('g.x = a; for (int i = 0; i < 2; i++) w(g.x * 0.5 + b);', 'g.x', loop),
    'local_in_helper': ('g.x = a; float4 r = l(b);', 'r + g.x', lambda a, b: mul(b, 5)),
    'local_in_entry': ('S g; g.x = a; g.y = a; w(b);', 'g.x', lambda a, b: a),
    'main_copy': ('S k; k.x = a; k.y = b; g = k; g.x.w = 2;', 'g.x + g.y',
                  lambda a, b: [x + y for x, y in zip(put(a, w=2.0), b)]),
}


def vectors():
    rng = random.Random(20261215)
    for sx, sy in ((1, 1), (1, -1), (-1, 1), (-1, -1)):   # both arms of every branch
        a = [rng.randrange(-40, 41) / 16.0 for _ in range(4)]
        b = [rng.randrange(-40, 41) / 16.0 for _ in range(4)]
        a[0], b[0] = sx * (abs(a[0]) + 0.5), sy * (abs(b[0]) + 0.25)
        yield a, b


def compile_shader(compiler, work, name, stage, text):
    src, out = work / (name + '.cg'), work / (name + '.bin')
    src.write_text(text)
    p = subprocess.run([compiler, '-p', 'sce_%s_rsx' % stage, '--emit-container', str(out), str(src)],
                       capture_output=True, text=True, timeout=30)
    return p, (out.read_bytes() if out.is_file() else b'')


def run(stage, blob, a, b):
    if stage == 'fp':
        return fp_eval.evaluate(blob, {'TEX0': list(a), 'TEX1': list(b)}, zero_temps=True)
    # TEXCOORD0 / 1 are attributes 8 / 9; COLOR0 is output 1, TEXCOORD1 output 8.
    return evaluate_vp(blob, {}, inputs={0: [0.5, -0.5, 0.25, 2.0], 8: list(a), 9: list(b)},
                       binary32=True, predication=True, branches=True)


def check(label, what, a, b, got, want):
    assert got is not None and all(x is not None and abs(x - y) <= 1e-5 * max(1.0, abs(y))
                                   for x, y in zip(got, want)), \
        '%s: a=%s b=%s: %s is %s, the source says %s' % (label, a, b, what, got, want)


def main():
    compiler = sys.argv[1]
    with tempfile.TemporaryDirectory(prefix='ps3dk-struct-value-') as temp:
        work = Path(temp)
        for case, (body, c, e) in CASES.items():
            for form, (stage, program) in FORMS.items():
                label = '%s_%s' % (form, case)
                p, blob = compile_shader(compiler, work, label, stage, TOP + program % body)
                assert p.returncode == 0 and blob, '%s refused (rc=%d): %s' % (
                    label, p.returncode, p.stderr.strip()[-300:])
                for a, b in vectors():
                    got = run(stage, blob, a, b)
                    if stage == 'fp':
                        check(label, 'the color', a, b, got, [x * 2 + y for x, y in zip(c(a, b), e(a, b))])
                    else:
                        check(label, 'm.c', a, b, got.get(1), c(a, b))
                        check(label, 'm.e', a, b, got.get(8), e(a, b))
                print('PASS:', label, flush=True)
        programs = []
        for case, (body, value, final) in INPUTS.items():
            want = lambda a, b, f=final: [x * y + x for x, y in zip(f(a, b), b)]
            programs += [
                ('vp', 'input_' + case, VI + 'void main(I i, out float4 oP : POSITION, out float4 c : COLOR0) '
                                             '{ oP = i.p; %s c = %s; }' % (body, value), want),
                ('fp', 'input_' + case, FI + 'float4 main(I i) : COLOR { %s return %s; }' % (body, value), want)]
        for case, (body, value, want) in STATIC.items():
            programs += [
                ('vp', 'static_' + case, G + 'void main(%s, out float4 r0 : COLOR0) { oP = p; %s r0 = %s; }' % (
                    VERTEX, body, value), want),
                ('fp', 'static_' + case, G + 'float4 main(%s) : COLOR { %s return %s; }' % (
                    FRAGMENT, body, value), want)]
        for stage, case, text, want in programs:
            label = '%s_%s' % (stage, case)
            p, blob = compile_shader(compiler, work, label, stage, text)
            assert p.returncode == 0 and blob, '%s refused (rc=%d): %s' % (
                label, p.returncode, p.stderr.strip()[-300:])
            for a, b in vectors():
                got = run(stage, blob, a, b)
                check(label, 'the color', a, b, got if stage == 'fp' else got.get(1), want(a, b))
            print('PASS:', label, flush=True)

        # A form that is not implemented stops; it never drops the write.
        for name, body in (('ternary', 'm = a.x > 0 ? l : h(a, b);'), ('as_value', 'm.c = (m = l).e;')):
            p, blob = compile_shader(compiler, work, name, 'vp', TOP + FORMS['out'][1] % body)
            assert p.returncode == 1 and not blob and 'struct-value-assignment' in p.stderr, \
                (name, p.returncode, p.stderr[-300:])
            print('PASS: refused', name, flush=True)
    print('struct-value-assignment: PASS')


if __name__ == '__main__':
    main()
