"""A lane write to a struct entry input must reach every later read (struct-input-lane-store).

`i.pos.w = 1.0;` before any read of i.pos went into a binding no read looks up,
so the program used the untouched attribute, with exit 0 and no diagnostic.
Instruction shapes cannot show that: the program is well formed.  Every case is
therefore compiled, EXECUTED on several input vectors (negative, fractional and
zero lanes included) and compared with the value computed here from the source.

Each case also names what the program computes when the write is lost.  That
wrong answer must differ from the right one on at least one vector, so a case
that could not notice the defect fails the test instead of passing it.

usage: struct_input_lane_store_check.py <rsx-cg-compiler>
"""
from pathlib import Path
import random
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import fp_eval
from vp_pow_vector_check import evaluate as evaluate_vp

# Statements on member `A` of input i (B is its sibling); the program returns
# i.A * i.B + i.A.  The function gives the final value of A from a, b.
def put(v, **lanes):
    out = list(v)
    for lane, value in lanes.items():
        out['xyzw'.index(lane)] = value
    return out


def loop(a, _):
    x = a[0]
    for _n in range(3):
        x = x * 0.5 + 1.0
    return put(a, x=x)


CASES = {
    'one_lane': ('i.A.w = 1.0;', lambda a, b: put(a, w=1.0)),
    'three_lanes': ('i.A.xyz = i.B.wzy;', lambda a, b: put(a, x=b[3], y=b[2], z=b[1])),
    'permuted': ('i.A.zx = i.B.xy;', lambda a, b: put(a, z=b[0], x=b[1])),
    'two_writes': ('i.A.w = 1.0; i.A.x = 0.25;', lambda a, b: put(a, w=1.0, x=0.25)),
    'self_read': ('i.A.w = i.A.x * i.A.y;', lambda a, b: put(a, w=a[0] * a[1])),
    'compound': ('i.A.w *= 2.0;', lambda a, b: put(a, w=a[3] * 2.0)),
    'after_whole': ('i.A = i.A.wzyx; i.A.y = 3.0;', lambda a, b: put(a[::-1], y=3.0)),
    'if_then': ('if (i.B.x > 0) i.A.w = 1.0;', lambda a, b: put(a, w=1.0) if b[0] > 0 else list(a)),
    'if_else': ('if (i.B.x > 0) i.A.w = 1.0; else i.A.y = 0.5;',
                lambda a, b: put(a, w=1.0) if b[0] > 0 else put(a, y=0.5)),
    'nested_if': ('if (i.B.x > 0) { if (i.B.y > 0) i.A.w = 1.0; i.A.x = 2.0; }',
                  lambda a, b: list(a) if b[0] <= 0 else put(a, x=2.0, **({'w': 1.0} if b[1] > 0 else {}))),
    'loop': ('for (int n = 0; n < 3; n++) i.A.x = i.A.x * 0.5 + 1.0;', loop),
    # Components of components: `v.wz.x` is `v.w`.
    'twice_selected': ('i.A.wz.x = 0.5;', lambda a, b: put(a, w=0.5)),
    'twice_permuted': ('i.A.zyx.zx = i.B.xy;', lambda a, b: put(a, x=b[0], z=b[1])),
    'twice_compound': ('i.A.wz.y *= 2.0;', lambda a, b: put(a, z=a[2] * 2.0)),
    'twice_local': ('float4 l = i.A; l.wz.x = 0.5; i.A = l;', lambda a, b: put(a, w=0.5)),
}


# The same inside a loop whose count is an input, so it stays a loop: a member
# first written in the body keeps its write past the loop, and keeps the input
# when no iteration runs.
def each(step):
    def run(a, b, count):
        value = list(a)
        for n in range(count):
            value = step(value, b, n)
        return value
    return run


LOOP_CASES = {
    'set': ('i.A.w = 1.5;', each(lambda a, b, n: put(a, w=1.5))),
    'counter': ('i.A.w = 0.25 * k + 2.0;', each(lambda a, b, n: put(a, w=0.25 * n + 2.0))),
    'carried': ('i.A.w = i.A.w * 0.5 + 0.25;', each(lambda a, b, n: put(a, w=a[3] * 0.5 + 0.25))),
    'twice_selected': ('i.A.wz.x = i.A.w * 0.5 + 0.25;', each(lambda a, b, n: put(a, w=a[3] * 0.5 + 0.25))),
    'swapped': ('i.A.x = i.A.y + 0.5; i.A.y = 0.25;', each(lambda a, b, n: put(a, x=a[1] + 0.5, y=0.25))),
    'if': ('if (k > 0.5) i.A.w = 1.5;', each(lambda a, b, n: put(a, w=1.5) if n > 0.5 else a)),
    'inner_fixed': ('for (int m = 0; m < 2; m++) i.A.w = i.A.w * 0.5 + 0.25;',
                    each(lambda a, b, n: put(a, w=(a[3] * 0.5 + 0.25) * 0.5 + 0.25))),
    'outer_fixed': ('i.A.w = i.A.w * 0.5 + 0.25;',
                    lambda a, b, count: each(lambda a, b, n: put(a, w=a[3] * 0.5 + 0.25))(a, b, 2 * count)),
    'whole': ('i.A = i.A * 0.5 + i.B;', each(lambda a, b, n: [x * 0.5 + y for x, y in zip(a, b)])),
}
# (struct text, member A, member B) - direct members and members of a nested struct.
VP_FORMS = {
    'direct': ('struct I { float4 p : POSITION; float4 a : TEXCOORD0; float4 b : TEXCOORD1; };', 'a', 'b'),
    'nested': ('struct K { float4 a : TEXCOORD0; float4 b : TEXCOORD1; }; '
               'struct I { float4 p : POSITION; K k; };', 'k.a', 'k.b'),
}
FP_FORMS = {
    'direct': ('struct I { float4 a : TEXCOORD0; float4 b : TEXCOORD1; };', 'a', 'b'),
    'nested': ('struct K { float4 a : TEXCOORD0; float4 b : TEXCOORD1; }; struct I { K k; };', 'k.a', 'k.b'),
}



# Reads that must SEE a component write, each beside a read of `V.xyz` that may
# use the value from before it.  V is an input member or a local copy of it, B
# the other input.  The function gives the result; with w = None the write is
# lost, which must give another result.
def seen(w, a):
    return a[3] if w is None else w


def early(a, rest):
    return [x + r for x, r in zip([a[0], a[1], a[2], a[0]], rest)]


def rounds(a, count, write=True):
    total, w = 0.0, a[3]
    for _n in range(count):
        total += w + a[0]
        if write:
            w = w * 0.5 + 1.0
    return total


WRITTEN_READS = {
    'other_selection': ('V.w = 0.5; float4 e = V.xyzx; return e + V.wxyw;',
                        lambda a, b, w: early(a, [seen(w, a), a[0], a[1], seen(w, a)]), 0.5),
    'same_component': ('V.w = 0.5; float4 e = V.xyzx; return e + V.w;',
                       lambda a, b, w: early(a, [seen(w, a)] * 4), 0.5),
    'mixed_selection': ('V.w = 0.5; float4 e = V.xyzx; return e + V.zwzw;',
                        lambda a, b, w: early(a, [a[2], seen(w, a)] * 2), 0.5),
    'second_write': ('V.w = 0.5; V.x = 3.0; float4 e = V.yyzz; return e + V.xwyw;',
                     lambda a, b, w: [x + y for x, y in zip([a[1], a[1], a[2], a[2]],
                                      [a[0] if w is None else 3.0, seen(w, a), a[1], seen(w, a)])], 0.5),
    'written_twice': ('V.w = 0.5; float4 e = V.xyzx * V.w; V.w = 2.0; return e + V.xyzw;',
                      lambda a, b, w: [x * seen(w, a) + y for x, y in zip([a[0], a[1], a[2], a[0]],
                                       a[:3] + [a[3] if w is None else 2.0])], 0.5),
    'whole_copy': ('V.w = 0.5; float4 e = V.xyzx; float4 m = V; return e + m;',
                   lambda a, b, w: early(a, a[:3] + [seen(w, a)]), 0.5),
    'copy_then_component': ('V.w = 0.5; float4 e = V.xyzx; float4 m = V; m.x = 2.0; return e + m.wwxy;',
                            lambda a, b, w: early(a, [seen(w, a)] * 2 + [2.0, a[1]]), 0.5),
    'helper_argument': ('V.w = 0.5; float4 e = V.xyzx; return e + last(V);',
                        lambda a, b, w: early(a, [seen(w, a) * 2] * 4), 0.5),
    'after_branch': ('if (B.x > 0) V.w = 0.5; float4 e = V.xyzx; return e + V.wxyw;',
                     lambda a, b, w: early(a, [seen(w if b[0] > 0 else None, a), a[0], a[1],
                                               seen(w if b[0] > 0 else None, a)]), 0.5),
    'both_branches': ('if (B.x > 0) V.w = 0.5; else V.w = B.y; float4 e = V.xyzx; return e + V.w;',
                      lambda a, b, w: early(a, [a[3] if w is None else w if b[0] > 0 else b[1]] * 4), 0.5),
    'inside_branch': ('V.w = 0.5; float4 e = V.xyzx; if (B.x > 0) e += V.w; return e;',
                      lambda a, b, w: early(a, [seen(w, a) if b[0] > 0 else 0.0] * 4), 0.5),
    'fixed_loop': ('float4 e = 0; for (int n = 0; n < 3; n++) { e += V.w + V.x; V.w = V.w * 0.5 + 1.0; } return e;',
                   lambda a, b, w: [rounds(a, 3, w is not None)] * 4, 0.5),
    'next_round': ('float4 e = 0; for (float n = 0; n < count; n += 1) { e += V.w + V.x; V.w = V.w * 0.5 + 1.0; } return e;',
                   lambda a, b, w: [rounds(a, 3, w is not None)] * 4, 0.5),
}


def vectors():
    rng = random.Random(20261215)
    yield [0.0, 0.0, 0.0, 0.0], [0.0, 0.0, 0.0, 0.0]
    for sx, sy in ((1, 1), (1, -1), (-1, 1), (-1, -1)):   # both arms of every branch
        # multiples of 1/16 stay exact through every operation used here
        a = [rng.randrange(-40, 41) / 16.0 for _ in range(4)]
        b = [rng.randrange(-40, 41) / 16.0 for _ in range(4)]
        b[0], b[1] = sx * (abs(b[0]) + 0.5), sy * (abs(b[1]) + 0.25)
        yield a, b


def compile_shader(compiler, work, name, profile, text):
    src, out = work / (name + '.cg'), work / (name + '.bin')
    src.write_text(text)
    p = subprocess.run([compiler, '-p', profile, '--emit-container', str(out), str(src)],
                       capture_output=True, text=True, timeout=30)
    assert p.returncode == 0 and out.is_file() and out.stat().st_size, \
        '%s refused (rc=%d): %s' % (name, p.returncode, p.stderr.strip()[-300:])
    return out.read_bytes()


def result(a, b):
    return [x * y + x for x, y in zip(a, b)]


def struct_u32(blob, at):
    return int.from_bytes(blob[at:at + 4], 'big')


def same(got, want):
    return all(x is not None and abs(x - y) <= 1e-5 * max(1.0, abs(y)) for x, y in zip(got, want))


def run_vp(blob, a, b, count=0):
    # TEXCOORD0 / 1 / 2 are attributes 8 / 9 / 10; COLOR0 is output 1.
    return evaluate_vp(blob, {}, inputs={0: [0.5, -0.5, 0.25, 2.0], 8: list(a), 9: list(b),
                                         10: [float(count), 0.0, 0.0, 1.0]},
                       binary32=True, predication=True, branches=True)[1]


def run_fp(blob, a, b, count=0):
    return fp_eval.evaluate(blob, {'TEX0': list(a), 'TEX1': list(b), 'TEX2': [float(count), 0.0, 0.0, 1.0]},
                            zero_temps=True)


def judge(label, blob, run, final, lost, right=None, dropped=None, must_tell=True):
    discriminates = False
    for a, b in vectors():
        want = right(a, b) if right else result(final(a, b), b)
        wrong = dropped(a, b) if dropped else result(lost(a, b), b)
        got = run(blob, a, b)
        assert same(got, want), '%s: a=%s b=%s gives %s, the source says %s%s' % (
            label, a, b, got, want, ' (the write is lost)' if same(got, wrong) else '')
        discriminates |= not same(want, wrong)
    assert discriminates or not must_tell, label + ': no vector can tell a lost write from a kept one'
    print('PASS:', label, flush=True)


def main():
    compiler = sys.argv[1]
    with tempfile.TemporaryDirectory(prefix='ps3dk-struct-input-lane-') as temp:
        work = Path(temp)
        for case, (statement, final) in CASES.items():
            for form, (struct, a, b) in VP_FORMS.items():
                body = statement.replace('i.A', 'i.' + a).replace('i.B', 'i.' + b)
                text = ('%s void main(I i, out float4 op : POSITION, out float4 c : COLOR0) '
                        '{ %s op = i.p; c = i.%s * i.%s + i.%s; }' % (struct, body, a, b, a))
                label = 'vp_%s_%s' % (form, case)
                judge(label, compile_shader(compiler, work, label, 'sce_vp_rsx', text), run_vp,
                      final, lambda x, y: list(x))
            for form, (struct, a, b) in FP_FORMS.items():
                body = statement.replace('i.A', 'i.' + a).replace('i.B', 'i.' + b)
                text = ('%s float4 main(I i) : COLOR { %s return i.%s * i.%s + i.%s; }'
                        % (struct, body, a, b, a))
                label = 'fp_%s_%s' % (form, case)
                judge(label, compile_shader(compiler, work, label, 'sce_fp_rsx', text), run_fp,
                      final, lambda x, y: list(x))

        head = 'for (float k = 0; k < count; k += 1) { %s } '
        for case, (statement, final) in LOOP_CASES.items():
            for stage, forms, run in (('vp', VP_FORMS, run_vp), ('fp', FP_FORMS, run_fp)):
                for form, (struct, a, b) in forms.items():
                    around = 'for (int m = 0; m < 2; m++) ' if case == 'outer_fixed' else ''
                    body = around + head % statement.replace('i.A', 'i.' + a).replace('i.B', 'i.' + b)
                    tail = 'i.%s * i.%s + i.%s' % (a, b, a)
                    if stage == 'vp':
                        text = ('%s void main(I i, float count : TEXCOORD2, out float4 op : POSITION, '
                                'out float4 c : COLOR0) { %s op = i.p; c = %s; }' % (struct, body, tail))
                    else:
                        text = ('%s float4 main(I i, float count : TEXCOORD2) : COLOR { %s return %s; }'
                                % (struct, body, tail))
                    label = '%s_%s_loop_%s' % (stage, form, case)
                    blob = compile_shader(compiler, work, label, 'sce_%s_rsx' % stage, text)
                    for count in (0, 1, 3):
                        judge('%s x%d' % (label, count), blob,
                              lambda x, a, b, n=count: run(x, a, b, n),
                              lambda a, b, n=count: final(a, b, n), lambda a, b: list(a),
                              must_tell=count > 1)

        # A member the loop writes and nothing reads is dead: it stays
        # unreferenced and adds nothing to the program.
        for stage, struct in (('vp', VP_FORMS['direct'][0]), ('fp', FP_FORMS['direct'][0])):
            blobs = []
            for dead in ('i.a.w = 1.0 + k; ', ''):
                body = 'float4 r = i.b; ' + head % (dead + 'r = r * 0.5 + 0.25;')
                text = ('%s void main(I i, float count : TEXCOORD2, out float4 op : POSITION, out float4 c : COLOR0) '
                        '{ %s op = i.p; c = r; }' if stage == 'vp' else
                        '%s float4 main(I i, float count : TEXCOORD2) : COLOR { %s return r; }') % (struct, body)
                blobs.append(compile_shader(compiler, work, stage + '_unread', 'sce_%s_rsx' % stage, text))
            # u32 24 is the size of the microcode, 28 its offset
            code = [x[struct_u32(x, 28):][:struct_u32(x, 24)] for x in blobs]
            assert code[0] == code[1], '%s: a write nothing reads changes the program (%d and %d bytes)' % (
                stage, len(code[0]), len(code[1]))
            print('PASS: %s_loop_unread' % stage, flush=True)

        for case, (body, value, w) in WRITTEN_READS.items():
            for where in ('input', 'local'):
                code = body.replace('V', 'i.a' if where == 'input' else 'l').replace('B', 'i.b')
                code = ('' if where == 'input' else 'float4 l = i.a; ') + code
                helper = ' float4 last(float4 q) { return q.w * 2.0; } '
                at = code.rindex('return ')
                for stage, run in (('vp', run_vp), ('fp', run_fp)):
                    text = ((VP_FORMS if stage == 'vp' else FP_FORMS)['direct'][0] + helper +
                            ('void main(I i, float count : TEXCOORD2, out float4 op : POSITION, out float4 c : COLOR0) '
                             '{ ' + code[:at] + 'op = i.p; c = ' + code[at + 7:] + ' }' if stage == 'vp' else
                             'float4 main(I i, float count : TEXCOORD2) : COLOR { ' + code + ' }'))
                    label = '%s_%s_sees_%s' % (stage, where, case)
                    judge(label, compile_shader(compiler, work, label, 'sce_%s_rsx' % stage, text),
                          lambda blob, a, b, go=run: go(blob, a, b, 3), None, None,
                          lambda a, b: value(a, b, w), lambda a, b: value(a, b, None))

        # A read of the components a write left alone costs no instruction.
        struct = VP_FORMS['direct'][0]
        for name, write, read in (('input', 'i.a.w = 1.0;', 'i.a.xxyy'), ('local', 'float4 l = i.a; l.w = 1.0;', 'l.xyzz'),
                                  ('two', 'i.a.zw = i.b.xy;', 'i.a.xyxy * i.b'), ('scalar', 'i.a.w = 1.0;', 'i.a.y'),
                                  ('dot', 'i.a.w = 1.0;', 'dot(i.a.xyz, i.b.xyz)')):
            text = struct + ' void main(I i, out float4 op : POSITION, out float4 c : COLOR0) { %s op = i.p; c = %s; }'
            plain = compile_shader(compiler, work, 'plain', 'sce_vp_rsx', text % ('', read.replace('l.', 'i.a.')))
            wrote = compile_shader(compiler, work, 'wrote', 'sce_vp_rsx', text % (write, read))
            code = [x[struct_u32(x, 28):][:struct_u32(x, 24)] for x in (plain, wrote)]
            assert code[0] == code[1], 'vp_untouched_%s: %d and %d bytes' % (name, len(code[0]), len(code[1]))
            print('PASS: vp_untouched_' + name, flush=True)

        # A helper sees the written value, and its own write stays its own.
        struct = VP_FORMS['direct'][0]
        one = lambda a, b: put(a, w=1.0)
        text = struct + (' float4 h(I k) { k.a.x = 7.0; return k.a * k.b + k.a; } '
                         'void main(I i, out float4 op : POSITION, out float4 c : COLOR0) '
                         '{ i.a.w = 1.0; op = i.p; c = h(i); }')
        judge('vp_helper_argument', compile_shader(compiler, work, 'helper', 'sce_vp_rsx', text), run_vp,
              lambda a, b: put(a, w=1.0, x=7.0), lambda a, b: put(a, x=7.0))
        text = struct + (' float4 h(I k) { k.a.x = 7.0; return k.a; } '
                         'void main(I i, out float4 op : POSITION, out float4 c : COLOR0) '
                         '{ i.a.w = 1.0; op = h(i); c = i.a * i.b + i.a; }')
        judge('vp_helper_copy', compile_shader(compiler, work, 'copy', 'sce_vp_rsx', text), run_vp,
              one, lambda a, b: list(a))

        # `.x` of a scalar member is the member.
        text = ('struct I { float4 p : POSITION; float4 a : TEXCOORD0; float s : TEXCOORD1; }; '
                'void main(I i, out float4 op : POSITION, out float4 c : COLOR0) '
                '{ i.s.x = 2.0; op = i.p; c = i.a * i.s + i.a; }')
        judge('vp_scalar_member', compile_shader(compiler, work, 'scalar', 'sce_vp_rsx', text),
              lambda blob, a, b: [x - y for x, y in zip(run_vp(blob, a, b), a)],
              None, None, lambda a, b: [x * 2.0 for x in a], lambda a, b: [x * b[0] for x in a])

        # A file-scope uniform struct is bound lazily too.
        text = ('struct S { float4 a; float4 b; }; uniform S g; '
                'void main(float4 p : POSITION, out float4 op : POSITION, out float4 c : COLOR0) '
                '{ g.a.w = 1.0; op = p; c = g.a * g.b + g.a; }')
        judge('vp_uniform_struct', compile_shader(compiler, work, 'uniform', 'sce_vp_rsx', text),
              lambda blob, a, b: evaluate_vp(blob, {'g.a': list(a), 'g.b': list(b)}, binary32=True)[1],
              one, lambda a, b: list(a))
    print('struct-input-lane-store: PASS')


if __name__ == '__main__':
    main()
