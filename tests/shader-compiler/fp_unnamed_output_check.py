"""Fragment `out` parameters with no semantic each get their own COLOR (fp-unnamed-output).

Every one of them went to COLOR0: exit 0, no diagnostic, and the last write
replaced the others.  The rule: the lowest free COLOR index in declaration
order, after the return value's and the explicit ones; an output that is never
written gets none.  Each program is EXECUTED on several inputs, negative and
fractional lanes included, and every colour register is compared with the value
computed here from the source.  The container's output records are checked too.

usage: fp_unnamed_output_check.py <rsx-cg-compiler>
"""
from pathlib import Path
import random
import struct
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
from fp_eval import evaluate

COLOR0, UNASSIGNED, TYPE_OUT = 2757, 3256, 0x1002
A, B = lambda a, b: a, lambda a, b: b
mul = lambda f, k: lambda a, b: [x * k for x in f(a, b)]
pick = lambda t, f: lambda a, b: t(a, b) if a[0] > 0 else f(a, b)

# name: (return type, outputs, body, [value of COLOR0, 1, ..], {record: index or None}, declarations)
D = 'struct D { float4 c; float4 e; }; '
N = 'struct D { float4 c : COLOR1; float4 e : COLOR0; }; '
CASES = {
    'one': ('void', 'out float4 c', 'c = a * b;', [lambda a, b: [x * y for x, y in zip(a, b)]], {'c': 0}, ''),
    'two': ('void', 'out float4 c, out float4 e', 'c = a; e = b;', [A, B], {'c': 0, 'e': 1}, ''),
    'two_reversed': ('void', 'out float4 c, out float4 e', 'e = b; c = a;', [A, B], {'c': 0, 'e': 1}, ''),
    'four': ('void', 'out float4 c, out float4 d, out float4 e, out float4 g', 'c = a; d = b; e = a * 2; g = b * 2;',
             [A, B, mul(A, 2), mul(B, 2)], {'c': 0, 'd': 1, 'e': 2, 'g': 3}, ''),
    'explicit_later': ('void', 'out float4 c, out float4 e : COLOR0', 'c = a; e = b;', [B, A], {'c': 1, 'e': 0}, ''),
    'explicit_between': ('void', 'out float4 c, out float4 d : COLOR1, out float4 e', 'c = a; d = b; e = a * 2;',
                         [A, B, mul(A, 2)], {'c': 0, 'd': 1, 'e': 2}, ''),
    'explicit_col': ('void', 'out float4 c, out float4 d : COL0', 'c = a; d = b;', [B, A], {'c': 1, 'd': 0}, ''),
    'return_value': ('float4', 'out float4 e', 'e = b; return a;', [A, B], {'e': 1}, ''),
    'return_and_two': ('float4', 'out float4 e, out float4 g', 'e = b; g = a * 2; return a;', [A, B, mul(A, 2)],
                       {'e': 1, 'g': 2}, ''),
    'first_unwritten': ('void', 'out float4 c, out float4 e', 'e = b;', [B], {'c': None, 'e': 0}, ''),
    'middle_unwritten': ('void', 'out float4 c, out float4 d, out float4 e', 'c = a; e = b;', [A, B],
                         {'c': 0, 'd': None, 'e': 1}, ''),
    'return_unwritten': ('float4', 'out float4 e', 'return a;', [A], {'e': None}, ''),
    'lane_after': ('void', 'out float4 c, out float4 e', 'c = a; e = b; e.w = a.x;', [A, lambda a, b: b[:3] + [a[0]]],
                   {'c': 0, 'e': 1}, ''),
    'lanes_only': ('void', 'out float4 c, out float4 e', 'c = b; e.xy = a.xy; e.zw = b.zw;',
                   [B, lambda a, b: a[:2] + b[2:]], {'c': 0, 'e': 1}, ''),
    'read_back': ('void', 'out float4 c, out float4 e', 'c = a * 2; e = c + b;',
                  [mul(A, 2), lambda a, b: [2 * x + y for x, y in zip(a, b)]], {'c': 0, 'e': 1}, ''),
    'compound': ('void', 'out float4 c, out float4 e', 'c = a; e = b; e *= a;',
                 [A, lambda a, b: [x * y for x, y in zip(a, b)]], {'c': 0, 'e': 1}, ''),
    'if': ('void', 'out float4 c, out float4 e', 'c = a; e = b; if (a.x > 0) e = a;', [A, pick(A, B)], {'c': 0, 'e': 1}, ''),
    'if_else': ('void', 'out float4 c, out float4 e', 'if (a.x > 0) { c = a; e = b; } else { c = b; e = a; }',
                [pick(A, B), pick(B, A)], {'c': 0, 'e': 1}, ''),
    'loop': ('void', 'out float4 c, out float4 e', 'c = a; e = b; for (int i = 0; i < 2; i++) e = e * 0.5 + a;',
             [A, lambda a, b: [(y * 0.5 + x) * 0.5 + x for x, y in zip(a, b)]], {'c': 0, 'e': 1}, ''),
    'helper': ('void', 'out float4 c, out float4 e', 'h(a, c); h(b, e);', [mul(A, 2), mul(B, 2)], {'c': 0, 'e': 1},
               'void h(float4 q, out float4 r) { r = q * 2; } '),
    'helper_inout': ('void', 'out float4 c, out float4 e', 'c = a; h(c); e = b;', [mul(A, 3), B], {'c': 0, 'e': 1},
                     'void h(inout float4 r) { r = r * 3; } '),
    'helper_components': ('void', 'out float4 c, out float4 e', 'c = b; h(a.xy, c.xy); e = b;',
                          [lambda a, b: a[:2] + b[2:], B], {'c': 0, 'e': 1}, 'void h(float2 q, out float2 r) { r = q; } '),
    'loop_only': ('void', 'out float4 c, out float4 e', 'for (int i = 0; i < 3; i++) c = a * i; e = b;', [mul(A, 2), B],
                  {'c': 0, 'e': 1}, ''),
    'chained': ('void', 'out float4 c, out float4 e', 'e = c = a;', [A, A], {'c': 0, 'e': 1}, ''),
    # Members of an `out` struct, with and without a semantic.
    'struct_members': ('void', 'out D d', 'd.c = a; d.e = b;', [A, B], {'d.c': 0, 'd.e': 1}, D),
    'struct_named': ('void', 'out D d', 'd.c = a; d.e = b;', [B, A], {'d.c': 1, 'd.e': 0}, N),
    'struct_copy': ('void', 'out D d', 'D l; l.c = a; l.e = b; d = l; l.c = b;', [A, B], {'d.c': 0, 'd.e': 1}, D),
    'struct_components': ('void', 'out D d', 'd.c.xyz = a.xyz; d.c.w = 1.0; d.e = b;',
                          [lambda a, b: a[:3] + [1.0], B], {'d.c': 0, 'd.e': 1}, D),
    'struct_if': ('void', 'out D d', 'd.c = a; d.e = b; if (a.x > 0) { d.c = b; d.e.x = 2.0; }',
                  [lambda a, b: b if a[0] > 0 else a, lambda a, b: [2.0] + b[1:] if a[0] > 0 else b],
                  {'d.c': 0, 'd.e': 1}, D),
    'struct_beside_output': ('void', 'out float4 c : COLOR0, out D d', 'c = a; d.c = b; d.e = a * 2;',
                             [A, B, mul(A, 2)], {'c': 0, 'd.c': 1, 'd.e': 2}, D),
    'struct_beside_return': ('float4', 'out D d', 'd.c = b; d.e = a * 2; return a;', [A, B, mul(A, 2)],
                             {'d.c': 1, 'd.e': 2}, D),
    'struct_half': ('void', 'out D d', 'd.c = a; d.e = b;', [A, B], {'d.c': 0, 'd.e': 1}, D.replace('float4', 'half4')),
    'struct_early_dead': ('void', 'out D d', 'd.c = a; d.e = b; return; d.c = b;', [A, B], {'d.c': 0, 'd.e': 1}, D),
    # A write that never runs is no write: e is behind c and moves up.
    'only_read': ('void', 'out float4 c, out float4 e', 'float4 l = c; e = b;', [B], {'c': None, 'e': 0}, ''),
    'dead_if': ('void', 'out float4 c, out float4 e', 'if (false) c = a; e = b;', [B], {'c': None, 'e': 0}, ''),
    'dead_if_zero': ('void', 'out float4 c, out float4 e', 'if (0) c = a; e = b;', [B], {'c': None, 'e': 0}, ''),
    'dead_loop': ('void', 'out float4 c, out float4 e', 'for (int i = 0; i < 0; i++) c = a; e = b;', [B],
                  {'c': None, 'e': 0}, ''),
    'dead_after_return': ('void', 'out float4 c, out float4 e', 'e = b; return; c = a;', [B], {'c': None, 'e': 0}, ''),
    'dead_beside_return': ('float4', 'out float4 c, out float4 e', 'if (false) c = a; e = b; return a;', [A, B],
                           {'c': None, 'e': 1}, ''),
}


def compile_shader(compiler, work, name, text):
    src, out = work / (name + '.cg'), work / (name + '.fpo')
    src.write_text(text, encoding='utf-8')
    p = subprocess.run([compiler, '-p', 'sce_fp_rsx', '--emit-container', str(out), str(src)],
                       capture_output=True, text=True, timeout=120)
    return p, out.read_bytes() if out.exists() else b''


def records(blob):
    count, table = struct.unpack_from('>2I', blob, 12)
    text = lambda o: blob[o:blob.index(0, o)].decode() if o else ''
    found = {}
    for i in range(count):
        _, res, _, _, name, _, _, semantic, direction, _, referenced = struct.unpack_from('>11I', blob, table + 48 * i)
        if direction == TYPE_OUT:
            found[text(name)] = (res, text(semantic), referenced)
    return found


def vectors():
    rng = random.Random(20261215)
    for sign in (1, -1, 1, -1):              # both arms of every branch
        a = [rng.randrange(-40, 41) / 16.0 for _ in range(4)]
        b = [rng.randrange(-40, 41) / 16.0 for _ in range(4)]
        a[0] = sign * (abs(a[0]) + 0.5)
        yield a, b


def program(result, outs, body, top=''):
    return '%s%s main(float4 a : TEXCOORD0, float4 b : TEXCOORD1, %s)%s { %s }' % (
        top, result, outs, '' if result == 'void' else ' : COLOR', body)


def main():
    compiler = sys.argv[1]
    with tempfile.TemporaryDirectory(prefix='ps3dk-fp-unnamed-output-') as temp:
        work = Path(temp)
        for name, (result, outs, body, values, wanted, top) in CASES.items():
            p, blob = compile_shader(compiler, work, name, program(result, outs, body, top))
            assert p.returncode == 0 and blob, '%s refused (rc=%d): %s' % (name, p.returncode, p.stderr.strip()[-300:])
            found = records(blob)
            for record, index in wanted.items():
                assert record in found, '%s: no output record for %s' % (name, record)
                res, semantic, referenced = found[record]
                want = (UNASSIGNED, 0) if index is None else (COLOR0 + index, 1)
                assert (res, referenced) == want, '%s: %s has resource %d referenced %d, expected %s' % (
                    name, record, res, referenced, want)
                assert bool(semantic) == (record + ' : COL' in outs or top == N), '%s: %s semantic text %r' % (name, record, semantic)
            for a, b in vectors():
                inputs = {'TEX0': list(a), 'TEX1': list(b)}
                for index, value in enumerate(values):
                    got = evaluate(blob, inputs, color=index)
                    for lane, (x, y) in enumerate(zip(got, value(a, b))):
                        assert abs(x - y) <= 2e-3 * max(1.0, abs(y)), '%s: a=%s b=%s COLOR%d.%s is %s, the source says %s' % (
                            name, a, b, index, 'xyzw'[lane], x, y)
            print('PASS:', name, flush=True)
        p, blob = compile_shader(compiler, work, 'five', program('void', ', '.join('out float4 v%d' % i for i in range(5)),
                                 ' '.join('v%d = a;' % i for i in range(5))))
        assert p.returncode == 1 and not blob and 'no semantic' in p.stderr, ('five', p.returncode, p.stderr[-300:])
        print('PASS: refused five', flush=True)
    print('fp-unnamed-output: PASS')


if __name__ == '__main__':
    main()
