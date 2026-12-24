"""`: C<n>` on a sampler names texture unit n (sampler-c-register).

`uniform sampler2D s : C9;` sampled unit 0: the register was read as a constant
register, which a sampler has none of, and the allocator picked the unit.  The
application binds the texture to the unit the source names.

Each shader is compiled twice, with `C<n>` and with `TEXUNIT<n>` in its place.
The second spelling is checked against the units by sampler_binding_check.py, so
the microcode must be the same, and the records must name the same units.  The
samplers read different coordinates, so exchanged units change the microcode.

usage: sampler_c_register_check.py <rsx-cg-compiler>
"""
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile

UNIT0, UNASSIGNED = 2048, 3256
FP = ('%s float4 main(float2 t : TEXCOORD0, float2 u : TEXCOORD1, float2 v : TEXCOORD2%s) : COLOR { return %s; }')
VP = ('%s void main(float4 p : POSITION, float2 t : TEXCOORD0, float2 u : TEXCOORD1%s, out float4 o : POSITION, '
      'out float4 c : COLOR0) { o = p; c = %s; }')
A, B, C = 'tex2D(a, t)', 'tex2D(b, u)', 'tex2D(c, v)'
LA, LB = 'tex2Dlod(a, float4(t, 0, 0))', 'tex2Dlod(b, float4(u, 0, 0))'

# name: (program, samplers as (name, binding), value, {record: (unit, semantic, referenced, shared)})
CASES = {
    'one': (FP, [('a', 'C9')], A, {'a': (9, 'C9', 1, 1)}),
    'small_letter': (FP, [('a', 'c9')], A, {'a': (9, 'C9', 1, 1)}),
    'leading_zeros': (FP, [('a', 'C009')], A, {'a': (9, 'C009', 1, 1)}),
    'last_unit': (FP, [('a', 'C15')], A, {'a': (15, 'C15', 1, 1)}),
    'register': (FP, [('a', 'register(C9)')], A, {'a': (9, 'C9', 1, 1)}),
    'beside_texunit': (FP, [('a', 'TEXUNIT0'), ('b', 'C9')], A + ' + 2 * ' + B,
                       {'a': (0, 'TEXUNIT0', 1, 0), 'b': (9, 'C9', 1, 1)}),
    'exchanged': (FP, [('a', 'C1'), ('b', 'C0')], A + ' + 2 * ' + B, {'a': (1, 'C1', 1, 1), 'b': (0, 'C0', 1, 1)}),
    'free_sampler': (FP, [('a', ''), ('b', 'C0')], A + ' + 2 * ' + B, {'a': (1, '', 1, 0), 'b': (0, 'C0', 1, 1)}),
    'free_around': (FP, [('a', ''), ('b', 'C0'), ('c', '')], A + ' + ' + B + ' * ' + C,
                    {'a': (1, '', 1, 0), 'b': (0, 'C0', 1, 1), 'c': (2, '', 1, 0)}),
    'same_unit': (FP, [('a', 'C2'), ('b', 'C2')], A + ' + 2 * ' + B, {'a': (2, 'C2', 1, 1), 'b': (2, 'C2', 1, 1)}),
    'unused': (FP, [('a', 'C0'), ('b', '')], B, {'a': (0, 'C0', 0, 0), 'b': (0, '', 1, 0)}),
    'no_number': (FP, [('a', 'C')], A, {'a': (0, 'C', 1, 0)}),
    'vertex': (VP, [('a', 'C2')], LA, {'a': (2, 'C2', 1, 1)}),
    'vertex_register': (VP, [('a', 'register(c2)')], LA, {'a': (2, 'C2', 1, 1)}),
    'vertex_exchanged': (VP, [('a', 'C1'), ('b', 'C0')], LA + ' + 2 * ' + LB,
                         {'a': (1, 'C1', 1, 1), 'b': (0, 'C0', 1, 1)}),
}


def run(compiler, work, name, profile, text):
    src, out = work / (name + '.cg'), work / (name + '.bin')
    src.write_text(text, encoding='utf-8')
    p = subprocess.run([compiler, '-p', profile, '--emit-container', str(out), str(src)],
                       capture_output=True, text=True, timeout=60)
    return p, out.read_bytes() if out.exists() else b''


def accept(compiler, work, name, profile, text):
    p, blob = run(compiler, work, name, profile, text)
    assert p.returncode == 0 and blob, '%s refused (rc=%d): %s' % (name, p.returncode, p.stderr.strip()[-300:])
    return blob


def microcode(blob):
    size, offset = struct.unpack_from('>2I', blob, 24)
    return blob[offset:offset + size]


def records(blob):
    count, table = struct.unpack_from('>2I', blob, 12)
    text = lambda o: blob[o:blob.index(0, o)].decode() if o else ''
    found = {}
    for i in range(count):
        r = struct.unpack_from('>12I', blob, table + 48 * i)
        found[text(r[4])] = (None if r[1] == UNASSIGNED else r[1] - UNIT0, text(r[7]), r[10], r[11])
    return found


def texunit(binding):
    number = re.fullmatch(r'(?:register\()?[Cc](\d+)\)?', binding)
    return 'TEXUNIT%d' % int(number.group(1)) if number else '' if binding == 'C' else binding


def program(form, samplers, value, spelling, parameters):
    declared = ['uniform sampler2D %s%s' % (n, ' : ' + spelling(b) if spelling(b) else '') for n, b in samplers]
    return form % (('', ''.join(', ' + d for d in declared), value) if parameters else
                   (' '.join(d + ';' for d in declared), '', value))


def main():
    compiler = sys.argv[1]
    with tempfile.TemporaryDirectory(prefix='ps3dk-sampler-c-register-') as temp:
        work = Path(temp)
        for name, (form, samplers, value, wanted) in CASES.items():
            profile = 'sce_fp_rsx' if form is FP else 'sce_vp_rsx'
            for parameters in (False, True):
                label = name + ('_parameter' if parameters else '_file')
                blob = accept(compiler, work, label, profile, program(form, samplers, value, str, parameters))
                same = accept(compiler, work, label + '_unit', profile, program(form, samplers, value, texunit, parameters))
                found = records(blob)
                for sampler, want in wanted.items():
                    assert found.get(sampler) == want, '%s: %s is %s, expected %s' % (label, sampler, found.get(sampler), want)
                assert microcode(blob) == microcode(same), '%s: not the microcode of TEXUNIT' % label
                print('PASS:', label, flush=True)

        # Every element of an array names the same unit.
        blob = accept(compiler, work, 'array', 'sce_fp_rsx', FP % (
            'uniform sampler2D s[2] : C4; uniform sampler2D b;', '', 'tex2D(s[0], t) + 2 * tex2D(s[1], u) + ' + C.replace('c,', 'b,')))
        found = records(blob)
        assert (found['s[0]'], found['s[1]'], found['b']) == ((4, 'C4', 1, 1), (4, 'C4', 1, 1), (0, '', 1, 0)), found
        print('PASS: array', flush=True)

        # A constant on the same register number is another resource.
        blob = accept(compiler, work, 'constant', 'sce_vp_rsx', VP % (
            'uniform sampler2D a : C2; uniform float4 k : C2;', '', LA + ' * k'))
        assert records(blob)['a'] == (2, 'C2', 1, 1), records(blob)
        print('PASS: beside_constant', flush=True)

        # The fragment profile has 16 units, the vertex profile 4.
        for label, profile, form, unit, value in (('fragment', 'sce_fp_rsx', FP, 16, A), ('vertex', 'sce_vp_rsx', VP, 4, LA)):
            p, blob = run(compiler, work, 'over', profile, form % ('uniform sampler2D a : C%d;' % unit, '', value))
            assert p.returncode == 1 and not blob and 'texture unit' in p.stderr, (label, p.returncode, p.stderr[-300:])
            print('PASS: refused %s unit %d' % (label, unit), flush=True)
    print('sampler-c-register: PASS')


if __name__ == '__main__':
    main()
