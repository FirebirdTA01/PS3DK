"""A vertex `out` with no semantic is bound to the lowest free TEXCOORD (vp-implicit-output).

`out float4 v` (or a member of an `out` struct) was never written: exit 0, no
diagnostic, and the fragment program read a varying nothing wrote.  Each program
is EXECUTED on several input vectors, negative and fractional lanes included,
and every output register is compared with the value computed here from the
source.  The container's output records and its output mask are checked too:
they are what a loader programs the hardware from.

usage: vp_implicit_output_check.py <rsx-cg-compiler>
"""
from pathlib import Path
import random
import struct
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
from vp_pow_vector_check import evaluate

TEXCOORD0, UNASSIGNED, TYPE_OUT = 3220, 3256, 0x1002
D = 'struct D { float2 t; float4 u; float s; }; '
T = 'struct T { float4 t; float4 u; }; '
N = T + 'struct E { T n; }; '
HELPERS = ('void ho(float4 q, out float4 r) { r = q * 2; } void hi(inout float4 r) { r = r * 3; } '
           'void hn(float4 q, out float4 r) { ho(q, r); } void h2(float2 q, out float2 r) { r = q; } ')
mul = lambda a, k: [x * k for x in a]

# name: (declarations, out parameters, body, {TEXCOORD index: f(a, b)}, {record: index or None})
# A function returns the lanes the source defines, None for the others.
CASES = {
    'one': ('', 'out float4 v', 'v = a;', {0: lambda a, b: a}, {'v': 0}),
    'lane': ('', 'out float4 v', 'v = a; v.w = 1.0;', {0: lambda a, b: a[:3] + [1.0]}, {'v': 0}),
    'lanes_only': ('', 'out float4 v', 'v.xy = a.xy; v.zw = b.zw;', {0: lambda a, b: a[:2] + b[2:]}, {'v': 0}),
    'widths': ('', 'out float3 v, out float2 w, out float x', 'v = a.xyz; w = b.zw; x = a.w * b.x;',
               {0: lambda a, b: a[:3] + [None], 1: lambda a, b: b[2:] + [None, None],
                2: lambda a, b: [a[3] * b[0], None, None, None]}, {'v': 0, 'w': 1, 'x': 2}),
    'around_explicit': ('', 'out float4 v, out float4 t : TEXCOORD1, out float4 w', 'v = a; t = a * 2; w = a * 3;',
                        {0: lambda a, b: a, 1: lambda a, b: mul(a, 2), 2: lambda a, b: mul(a, 3)}, {'v': 0, 't': 1, 'w': 2}),
    'explicit_later': ('', 'out float4 w, out float4 t : TEXCOORD0', 'w = a; t = b;',
                       {0: lambda a, b: b, 1: lambda a, b: a}, {'w': 1, 't': 0}),
    'first_unwritten': ('', 'out float4 v, out float4 w', 'w = a;', {0: lambda a, b: a}, {'v': None, 'w': 0}),
    'if': ('', 'out float4 v', 'v = a; if (a.x > 0) v = b;', {0: lambda a, b: b if a[0] > 0 else a}, {'v': 0}),
    'if_lane': ('', 'out float4 v', 'v = a; if (a.x > 0) v.y = b.x;',
                {0: lambda a, b: [a[0], b[0], a[2], a[3]] if a[0] > 0 else a}, {'v': 0}),
    'if_else': ('', 'out float4 v', 'if (a.x > 0) v = a; else v = b;', {0: lambda a, b: a if a[0] > 0 else b}, {'v': 0}),
    'read_back': ('', 'out float4 v, out float4 w', 'v = a * 2; w = v + b;',
                  {0: lambda a, b: mul(a, 2), 1: lambda a, b: [2 * x + y for x, y in zip(a, b)]}, {'v': 0, 'w': 1}),
    'compound': ('', 'out float4 v', 'v = a; v *= b; v.x += 1;',
                 {0: lambda a, b: [a[0] * b[0] + 1] + [x * y for x, y in zip(a[1:], b[1:])]}, {'v': 0}),
    'helper_argument': ('void h(float4 q, out float4 r) { r = q * 2; } ', 'out float4 v', 'h(a, v);',
                        {0: lambda a, b: mul(a, 2)}, {'v': 0}),
    'struct': (D, 'out D d', 'd.t = a.xy; d.u = b; d.s = a.w;',
               {0: lambda a, b: a[:2] + [None, None], 1: lambda a, b: b, 2: lambda a, b: [a[3], None, None, None]},
               {'d.t': 0, 'd.u': 1, 'd.s': 2}),
    'struct_whole': (D, 'out D d', 'd = D(a.xy, b, a.w);',
                     {0: lambda a, b: a[:2] + [None, None], 1: lambda a, b: b, 2: lambda a, b: [a[3], None, None, None]},
                     {'d.t': 0, 'd.u': 1, 'd.s': 2}),
    'struct_then_plain': (D, 'out D d, out float4 w', 'd.t = a.xy; d.u = b; d.s = 1; w = a;',
                          {0: lambda a, b: a[:2] + [None, None], 1: lambda a, b: b,
                           2: lambda a, b: [1.0, None, None, None], 3: lambda a, b: a}, {'d.t': 0, 'd.u': 1, 'd.s': 2, 'w': 3}),
    'struct_twice': (D, 'out D d, out D e', 'd.t = a.xy; d.u = b; d.s = 1; e.t = b.xy; e.u = a; e.s = 2;',
                     {0: lambda a, b: a[:2] + [None, None], 1: lambda a, b: b, 2: lambda a, b: [1.0, None, None, None],
                      3: lambda a, b: b[:2] + [None, None], 4: lambda a, b: a, 5: lambda a, b: [2.0, None, None, None]},
                     {'d.t': 0, 'd.u': 1, 'd.s': 2, 'e.t': 3, 'e.u': 4, 'e.s': 5}),
    # The inner structs of two parameters: each has its own slots.
    'nested_twice': (N, 'out E d, out E e', 'd.n.t = a; d.n.u = b; e.n.t = a * 2; e.n.u = b * 2;',
                     {0: lambda a, b: a, 1: lambda a, b: b, 2: lambda a, b: mul(a, 2), 3: lambda a, b: mul(b, 2)},
                     {'d.n.t': 0, 'd.n.u': 1, 'e.n.t': 2, 'e.n.u': 3}),
    'nested_twice_parts': (N, 'out E d, out E e', 'd.n.u = a; e.n.t = b;',
                           {0: lambda a, b: a, 1: lambda a, b: b}, {'d.n.u': 0, 'e.n.t': 1}),
    'nested_deep_twice': (N + 'struct F { E m; }; ', 'out F d, out F e', 'd.m.n.t = a; e.m.n.t = b;',
                          {0: lambda a, b: a, 1: lambda a, b: b}, {'d.m.n.t': 0, 'e.m.n.t': 1}),
    # What counts as written: w is behind v, so a wrong answer moves its index.
    'helper_out': (HELPERS, 'out float4 v, out float4 w', 'ho(a, v); w = b;',
        {0: lambda a, b: mul(a, 2), 1: lambda a, b: b}, {'v': 0, 'w': 1}),
    'helper_inout': (HELPERS, 'out float4 v, out float4 w', 'v = a; hi(v); w = b;',
        {0: lambda a, b: mul(a, 3), 1: lambda a, b: b}, {'v': 0, 'w': 1}),
    'helper_nested': (HELPERS, 'out float4 v, out float4 w', 'hn(a, v); w = b;',
        {0: lambda a, b: mul(a, 2), 1: lambda a, b: b}, {'v': 0, 'w': 1}),
    'helper_components': (HELPERS, 'out float4 v, out float4 w', 'h2(a.xy, v.xy); w = b;',
        {0: lambda a, b: a[:2] + [None, None], 1: lambda a, b: b}, {'v': 0, 'w': 1}),
    'helper_member': (T + HELPERS, 'out T d, out float4 w', 'ho(a, d.t); ho(b, d.u); w = b;',
        {0: lambda a, b: mul(a, 2), 1: lambda a, b: mul(b, 2), 2: lambda a, b: b}, {'d.t': 0, 'd.u': 1, 'w': 2}),
    'helper_second_member': (T + HELPERS, 'out T d, out float4 w', 'ho(a, d.u); w = b;',
        {0: lambda a, b: mul(a, 2), 1: lambda a, b: b}, {'d.u': 0, 'w': 1}),
    'components': ('', 'out float4 v, out float4 w', 'v.xy = a.xy; w = b;',
        {0: lambda a, b: a[:2] + [None, None], 1: lambda a, b: b}, {'v': 0, 'w': 1}),
    'last_component': ('', 'out float4 v, out float4 w', 'v.w = a.x; w = b;',
        {0: lambda a, b: [None, None, None, a[0]], 1: lambda a, b: b}, {'v': 0, 'w': 1}),
    'both_branches': ('', 'out float4 v, out float4 w', 'if (a.x > 0) v = a; else v = b; w = b;',
        {0: lambda a, b: a if a[0] > 0 else b, 1: lambda a, b: b}, {'v': 0, 'w': 1}),
    'loop_only': ('', 'out float4 v, out float4 w', 'for (int i = 0; i < 3; i++) v = a * i; w = b;',
        {0: lambda a, b: mul(a, 2), 1: lambda a, b: b}, {'v': 0, 'w': 1}),
    'chained': ('', 'out float4 v, out float4 w', 'w = v = a;',
        {0: lambda a, b: a, 1: lambda a, b: a}, {'v': 0, 'w': 1}),
    'only_read': ('', 'out float4 v, out float4 w', 'float4 l = v; w = b;',
        {0: lambda a, b: b}, {'v': None, 'w': 0}),
    'dead_if': ('', 'out float4 v, out float4 w', 'if (false) v = a; w = b;',
        {0: lambda a, b: b}, {'v': None, 'w': 0}),
    'dead_if_zero': ('', 'out float4 v, out float4 w', 'if (0) v = a; w = b;',
        {0: lambda a, b: b}, {'v': None, 'w': 0}),
    'dead_loop': ('', 'out float4 v, out float4 w', 'for (int i = 0; i < 0; i++) v = a; w = b;',
        {0: lambda a, b: b}, {'v': None, 'w': 0}),
    'dead_after_return': ('', 'out float4 v, out float4 w', 'w = b; return; v = a;',
        {0: lambda a, b: b}, {'v': None, 'w': 0}),
    # Ten indices, eleven outputs, one of them dead.
    'eleven_one_dead': ('', ', '.join('out float4 v%d' % i for i in range(11)),
        'if (false) v0 = a; ' + ' '.join('v%d = a * %d;' % (i, i) for i in range(1, 11)),
        {i: (lambda a, b, k=i + 1: mul(a, k)) for i in range(10)},
        dict([('v0', None)] + [('v%d' % (i + 1), i) for i in range(10)])),
    # A member written by components is written: the next one keeps its index.
    'member_components': (T, 'out T d', 'd.t.xyz = a.xyz; d.t.w = 1.0; d.u = b;',
        {0: lambda a, b: a[:3] + [1.0], 1: lambda a, b: b}, {'d.t': 0, 'd.u': 1}),
    'member_one_component': (T, 'out T d', 'd.t.y = a.x; d.u = b;',
        {0: lambda a, b: [None, a[0], None, None], 1: lambda a, b: b}, {'d.t': 0, 'd.u': 1}),
    # A copy writes the whole struct, also the member its source never got.
    'copied_unwritten_member': (T, 'out T d', 'T l; l.u = b; d = l;',
        {0: lambda a, b: [0.0] * 4, 1: lambda a, b: b}, {'d.t': 0, 'd.u': 1}),
    'copied_between_locals': (T, 'out T d, out float4 w', 'T l; l.u = b; T m = l; T n; n = m; d.u = n.u; w = a;',
        {0: lambda a, b: b, 1: lambda a, b: a}, {'d.u': 0, 'w': 1}),
    'member_branch_components': (T, 'out T d', 'd.t = b; if (a.x > 0) d.t.w = 1.0; d.u = a;',
        {0: lambda a, b: b[:3] + [1.0] if a[0] > 0 else b, 1: lambda a, b: a}, {'d.t': 0, 'd.u': 1}),
    'dead_member': (T, 'out T d, out float4 w', 'if (false) d.t = a; d.u = b; w = a;',
        {0: lambda a, b: b, 1: lambda a, b: a}, {'d.u': 0, 'w': 1}),
    'dead_beside_explicit': ('', 'out float4 v, out float4 w, out float4 x : TEXCOORD0', 'if (false) v = a; w = b; x = a;',
        {0: lambda a, b: a, 1: lambda a, b: b}, {'v': None, 'w': 1, 'x': 0}),
    'struct_mixed': ('struct D { float2 t; float4 u : TEXCOORD0; float4 s; }; ', 'out D d', 'd.t = a.xy; d.u = b; d.s = b * 2;',
                     {0: lambda a, b: b, 1: lambda a, b: a[:2] + [None, None], 2: lambda a, b: mul(b, 2)},
                     {'d.t': 1, 'd.u': 0, 'd.s': 2}),
}


def vectors():
    rng = random.Random(20261215)
    for sign in (1, -1, 1, -1):              # both arms of every branch
        a = [rng.randrange(-40, 41) / 16.0 for _ in range(4)]
        b = [rng.randrange(-40, 41) / 16.0 for _ in range(4)]
        a[0] = sign * (abs(a[0]) + 0.5)
        yield a, b


def compile_shader(compiler, work, name, text):
    src, out = work / (name + '.cg'), work / (name + '.vpo')
    src.write_text(text)
    p = subprocess.run([compiler, '-p', 'sce_vp_rsx', '--emit-container', str(out), str(src)],
                       capture_output=True, text=True, timeout=30)
    return p, (out.read_bytes() if out.is_file() else b'')


def records(blob):
    """{name: (resource, semantic text, referenced)} of the outputs, and the output mask."""
    count, table = struct.unpack_from('>2I', blob, 12)
    text = lambda o: blob[o:blob.index(0, o)].decode() if o else ''
    found = {}
    for i in range(count):
        _, res, _, _, name, _, _, semantic, direction, _, referenced = struct.unpack_from('>11I', blob, table + 48 * i)
        if direction == TYPE_OUT:
            found[text(name)] = (res, text(semantic), referenced)
    return found, struct.unpack_from('>I', blob, struct.unpack_from('>I', blob, 20)[0] + 16)[0]


def main():
    compiler = sys.argv[1]
    with tempfile.TemporaryDirectory(prefix='ps3dk-vp-implicit-output-') as temp:
        work = Path(temp)
        for name, (top, outs, body, values, wanted) in CASES.items():
            p, blob = compile_shader(compiler, work, name,
                '%svoid main(float4 p : POSITION, float4 a : COLOR0, float4 b : TEXCOORD0, '
                'out float4 oP : POSITION, %s) { oP = p; %s }' % (top, outs, body))
            assert p.returncode == 0 and blob, '%s refused (rc=%d): %s' % (name, p.returncode, p.stderr.strip()[-300:])
            found, mask = records(blob)
            for record, index in wanted.items():
                assert record in found, '%s: no output record for %s' % (name, record)
                res, semantic, referenced = found[record]
                want = (UNASSIGNED, 0) if index is None else (TEXCOORD0 + index, 1)
                assert (res, referenced) == want, '%s: %s has resource %d referenced %d, expected %s' % (
                    name, record, res, referenced, want)
                explicit = record + ' : TEXCOORD' in outs or record[0:2] == 'd.' and record[2] + ' : TEXCOORD' in top
                assert bool(semantic) == explicit, '%s: %s semantic text %r' % (name, record, semantic)
            assert mask == sum(1 << (14 + i if i < 8 else 4 + i) for i in values), '%s: output mask %#x' % (name, mask)
            for a, b in vectors():
                got = evaluate(blob, {}, inputs={0: [0.5, -0.5, 0.25, 2.0], 3: list(a), 8: list(b)},
                               binary32=True, predication=True)
                for index, value in values.items():
                    out = got.get(7 + index if index < 9 else 6)   # TEXCOORD9 is result 6
                    assert out is not None, '%s: TEXCOORD%d is never written' % (name, index)
                    for lane, (x, y) in enumerate(zip(out, value(a, b))):
                        assert y is None or (x is not None and abs(x - y) <= 1e-5 * max(1.0, abs(y))), \
                            '%s: a=%s b=%s TEXCOORD%d.%s is %s, the source says %s' % (name, a, b, index, 'xyzw'[lane], x, y)
            print('PASS:', name, flush=True)

        # One struct type for an input and an output: the two bind separately.
        p, blob = compile_shader(compiler, work, 'same_type', T.replace('float4 u;', 'float4 u : TEXCOORD3;') +
            'void main(float4 p : POSITION, T i, out float4 oP : POSITION, out T d) { oP = p; d.t = i.u; d.u = i.u * 2; }')
        assert p.returncode == 0 and blob, 'same_type refused: ' + p.stderr.strip()[-300:]
        found, mask = records(blob)
        assert (found['d.t'], found['d.u'], mask) == ((TEXCOORD0, '', 1), (TEXCOORD0 + 3, 'TEXCOORD3', 1), 0x24000), ('same_type', found, hex(mask))
        print('PASS: same_type', flush=True)

        # An implicit vertex matrix output claims consecutive TEXCOORD slots.
        p, blob = compile_shader(compiler, work, 'matrix',
            'void main(float4 p : POSITION, float4 a : COLOR0, float4 b : TEXCOORD0, '
            'out float4 oP : POSITION, out float4x4 m) { oP = p; m = float4x4(a, b, a, b); }')
        assert p.returncode == 0 and blob, 'matrix refused: ' + p.stderr.strip()[-300:]
        found, mask = records(blob)
        assert mask == 0x3c000, ('matrix', hex(mask))
        assert found['m'] == (TEXCOORD0, '', 1), ('matrix', found)
        for r in range(4):
            assert found['m[%d]' % r] == (TEXCOORD0 + r, '', 1), ('matrix', r, found)
        for a, b in vectors():
            got = evaluate(blob, {}, inputs={0: [0.5, -0.5, 0.25, 2.0], 3: list(a), 8: list(b)},
                           binary32=True, predication=True)
            for r, exp in enumerate((a, b, a, b)):
                assert got.get(7 + r) == list(exp), ('matrix', r, got.get(7 + r), exp)
        print('PASS: matrix', flush=True)

        # What is not implemented is refused, never dropped.
        many = ', '.join('out float4 v%d' % i for i in range(11))
        for name, top, outs, body in (
                ('eleven', '', many, ' '.join('v%d = a;' % i for i in range(11))),
                ('inout', '', 'inout float4 v', 'v = v * 2;')):
            p, blob = compile_shader(compiler, work, name,
                '%svoid main(float4 p : POSITION, float4 a : COLOR0, float4 b : TEXCOORD0, '
                'out float4 oP : POSITION, %s) { oP = p; %s }' % (top, outs, body))
            assert p.returncode == 1 and not blob and 'no semantic' in p.stderr, (name, p.returncode, p.stderr[-300:])
            print('PASS: refused', name, flush=True)
    print('vp-implicit-output: PASS')


if __name__ == '__main__':
    main()
