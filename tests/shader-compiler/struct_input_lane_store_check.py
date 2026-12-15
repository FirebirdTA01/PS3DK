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


def same(got, want):
    return all(x is not None and abs(x - y) <= 1e-5 * max(1.0, abs(y)) for x, y in zip(got, want))


def run_vp(blob, a, b):
    # TEXCOORD0 / TEXCOORD1 are attributes 8 / 9; COLOR0 is output 1.
    return evaluate_vp(blob, {}, inputs={0: [0.5, -0.5, 0.25, 2.0], 8: list(a), 9: list(b)},
                       binary32=True, predication=True)[1]


def run_fp(blob, a, b):
    return fp_eval.evaluate(blob, {'TEX0': list(a), 'TEX1': list(b)})


def judge(label, blob, run, final, lost, right=None, dropped=None):
    discriminates = False
    for a, b in vectors():
        want = right(a, b) if right else result(final(a, b), b)
        wrong = dropped(a, b) if dropped else result(lost(a, b), b)
        got = run(blob, a, b)
        assert same(got, want), '%s: a=%s b=%s gives %s, the source says %s%s' % (
            label, a, b, got, want, ' (the write is lost)' if same(got, wrong) else '')
        discriminates |= not same(want, wrong)
    assert discriminates, label + ': no vector can tell a lost write from a kept one'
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
