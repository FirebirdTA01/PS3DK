#!/usr/bin/env python3
"""Copies between registers are taken out of the finished fragment program,
equal operations on several lanes become one, and fixed values are read in place.

Every case is compiled twice: with RSX_FP_COPIES=0, which keeps the copies,
and as a user runs it.  Checked for each:

  - the program without copies is shorter by at least the number given, and
    declares no more registers;
  - both give the same colours for the same inputs;
  - every place the container names for a uniform is still an inline constant,
    each instruction reads the same uniform as before, and loops still end
    where they ended (`patched`, `loop`);
  - cases whose copy is needed keep it (`kept_*`).
"""
import os
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

import fp_eval
import fp_sources as F

HEAD = 'float4 main(float4 t : TEXCOORD0, float4 u : TEXCOORD1) : COLOR { '
# name: (source, instructions saved at least)
CASES = {
    # the value goes from a full register to a half one, lane by lane
    'to_half': ('half4 main(float4 t : TEXCOORD0, float4 u : TEXCOORD1) : COLOR { half4 c = half4(u); '
                'for (int i = 0; i < 3; i++) { float3 x = c.xyz * t.x + u.yzx; c.xyz = half3(x); c.w = half(c.w + t.y); } return c; }', 3),
    # float lanes under a half constructor: the MAD writes the half register
    'half_constructor': ('half4 main(float4 t : TEXCOORD0, float4 u : TEXCOORD1) : COLOR { return half4(cross(t.xyz, u.zyx), t.w); }', 1),
    # other values leave the copy's register for one that is free there
    'exchange': (HEAD + 'float4 a = u; if (t.z > 0.5) a = t; float4 b = u * a; float4 c = b; c.xyz = cross(b.xyz, a.xyz); '
                 'float4 d = b; d.y = c.x + b.y; return c * d + d; }', 1),
    'exchange_twice': (HEAD + 'float4 a = float4(t.w, u.z, t.xy); float4 b = t.z > 0.25 ? a : t * 2.0; float4 c = a; '
                       'c.xyz = cross(a.xyz, u.xyz); float4 d = float4(t.y, b.w, t.xy); return d * d + c; }', 4),
    # a value computed ahead and copied under a condition
    'guarded': (HEAD + 'float4 c = u; float m = t.x * t.y; if (t.z > 0.5) c.x = m; float k = t.w * u.x; if (t.y > 0.25) c.y = k; return c; }', 1),
    'chained': (HEAD + 'bool a = t.x > 0.5; bool b = t.y > 0.25; float4 p = a ? u : t; float4 q = b ? p : u; return q; }', 1),
    # the constants move when instructions before them go
    'patched': ('half4 main(float4 t : TEXCOORD0, float4 u : TEXCOORD1, uniform float4 k, uniform float3 m) : COLOR { half4 c = half4(u); '
                'for (int i = 0; i < 3; i++) { float3 x = c.xyz * k.xyz + u.yzx; c.xyz = half3(x); float y = c.w * m.y + t.z; c.w = half(y); } return c * k.w; }', 3),
    # the same operation on each lane: one instruction
    'lanes': (HEAD + 'float4 c = t * u; for (int i = 0; i < 4; i++) c[i] += 0.25; for (int i = 0; i < 4; i++) c[i] -= 0.5; return c; }', 6),
    # with another fixed value on each lane: one block of constants
    'lanes_values': (HEAD + 'float4 c = t * u; c.x += 0.25; c.y += 0.5; c.z += 1.5; c.w += 2.0; return c; }', 3),
    # a matrix of fixed values
    'matrix': (HEAD + 'float4x4 m = float4x4(1, 2, 0, 4, 0.5, 0, 1, 0, 3, 1, 0.25, 0, 0, 0, 2, 1); return mul(m, t * u); }', 4),
    # fixed values with a minus sign
    'negated': ('float4 tone(float a, float b) { float p = pow(0.25, a); float4 r; r.x = a; r.y = (-p) + b; r.z = (-p) * b + p; '
                'r.w = 1.0 - p; return r; } ' + HEAD + 'float4 k = tone(1.0, 0.5); return t * k + u * k.wzyx; }', 2),
    # a result written again before anything reads it
    'unread': (HEAD.replace(') : COLOR {', ', out float4 c : COLOR) {').replace('float4 main', 'void main') +
               'c = 0.0; c += t; c += u; c += t.yxwz; c += u.wzyx; c /= 8.0; }', 3),
    # Work that the instruction before or after can do as well: limit, scale,
    # division, also one reciprocal for several products.
    'result_limit': (HEAD + 'float d = saturate(dot(t.xyz, -u.xyz)); return float4(d, t.x, d, 1); }', 1),
    'result_scale': (HEAD + 'float d = max(t.x, u.y); float e = d * 0.5; return float4(e, e * t.y, 0, 1); }', 3),
    'result_scale_up': (HEAD + 'float d = max(t.x, u.y); float e = d * 2.0; return float4(e, e * t.y, 0, 1); }', 3),
    'divide': (HEAD + 'float4 p = t * u; float r = 1.0 / p.w; return float4(p.xyz * r, 1); }', 1),
    'divide_twice': (HEAD + 'float4 p = t * u; float r = 1.0 / p.w; half3 a = p.xyz * r; half3 b = t.xyz * -r; return half4(a + b.yzx, 1); }', 1),
    'fixed_limit': (HEAD + 'float s = saturate(3.0); return float4(t.xyz * s, u.x); }', 0),
    # a product with one minus a value
    'one_minus': (HEAD + 'float4 a = t * u; float4 b = t + u; return (1 - a.x) * b + a.x * t; }', 1),
    'one_minus_twice': (HEAD + 'float4 a = t * u; float4 b = t + u; float r = 1 - a.y; return float4(-r * b.xyz, r * a.w); }', 1),
    'one_minus_both': (HEAD + 'float4 a = saturate(t * u); float4 b = t + u; float4 c = a * b; return c + (1 - a) * t; }', 1),
    # two uniforms must not share a block
    'uniform_lanes': (HEAD.replace(') : COLOR', ', uniform float4 k, uniform float3 m) : COLOR') +
                      'float4 c = t * u; c.x += k.x; c.y += m.y; c.z += k.z; c.w += m.x; return c; }', 2),
}
# Instructions with an effect beside their register: a kill, the condition code,
# the other colour targets and depth.  name: (source, colour targets)
ARGS = 'float4 t : TEXCOORD0, float4 u : TEXCOORD1'
EFFECTS = {
    'kill': (HEAD + 'float4 c = t; float k = t.x * u.y; if (k < 0.0) discard; c.x = c.x * 0.5; c.y = c.y * 0.5; c.z += 0.25; c.w += 0.5; return c; }', 1),
    'kill_only': (HEAD + 'float k = t.w; float m = k; if (m > 0.5) discard; return u; }', 1),
    'condition': (HEAD + 'float4 c = u; float a = t.x; float b = a; if (b > 0.25) c = t.wzyx; float d = b; if (d * t.y > 0.0) c.xy = u.zw; return c; }', 1),
    'targets': ('void main(' + ARGS + ', out float4 a : COLOR0, out float4 b : COLOR1, out float4 c : COLOR2, out float4 d : COLOR3) '
                '{ float4 m = t * u; a = m; b = m; c = m.wzyx; d = t; b.x += 0.5; b.y += 0.25; }', 4),
    'targets_same': ('void main(' + ARGS + ', out float4 a : COLOR0, out float4 b : COLOR1) { float4 m = t + u; a = m; b = m; }', 2),
    'depth': ('void main(' + ARGS + ', out float4 a : COLOR0, out float z : DEPTH) { float m = t.x * u.x; float n = m; a = t * u; a.x += 0.5; a.y += 0.5; z = n; }', 1),
    'depth_alone': ('void main(' + ARGS + ', out float4 a : COLOR0, out float z : DEPTH) { float m = t.y; a = u; z = m; }', 1),
}
EFFECT_INPUTS = [([.5, -.5, 1., -1.], [-1., .5, 1., .5]), ([-.5, 1., -1., 1.], [1., -1., .5, -.5]), ([1., 1., .5, -1.], [-.5, .5, 1., 1.]),
                 ([0., 1., -1., .75], [1., 0., 1., -1.]), ([1., .5, 1., 1.], [.5, 1., -1., 1.]), ([-1., .25, .5, .25], [.5, .25, .75, 1.])]
# The copy must stay: its source is needed later beside a changed copy, or the
# target keeps bits that the half register dropped.
KEPT = {
    'kept_both': HEAD + 'float4 a = t * u; float4 b = a; b.x = a.y * 3; return a * b.yxwz + b; }',
    'kept_rounded': HEAD + 'half3 h = half3(t.xyz * u.xyz); float3 f = h; f = f * 4097; return float4(f - t.xyz, 1); }',
    'kept_order': HEAD + 'float4 c = t * u; c.x += 0.5; c.y += c.x; c.z += c.y; c.w += c.z; return c; }',
    'kept_five': HEAD + 'float4 c = t * u; c.x = c.x * 0.5 + 1.0; c.y = c.y * 2.0 + 1.5; c.z = c.z * 4.0 + 0.25; return c; }',
    'kept_fetch': 'float4 main(float4 t : TEXCOORD0, uniform sampler2D s) : COLOR { float4 a = tex2D(s, t.xy); float4 b = tex2D(s, a.yx); return a.wzyx * b; }',
}
WORK = ''.join('c = c.yzwx * t + u; c = c * u.wzyx + t.yxwz; ' for _ in range(12))
RULE = {
    # One read and little work.
    'rule_read': ('float4 main(float4 p : TEXCOORD0, float4 k : COLOR0, uniform sampler2D s) : COLOR { float4 c = tex2D(s, p.xy); float4 r; if (c.w > 0.5) r = k; else r = float4(0, 0, 0, 0); return r; }', False),
    # The same copies and no read.
    'rule_no_read': (HEAD + 'float4 c = t * u; float4 r; if (c.w > 0.5) r = t; else r = float4(0, 0, 0, 0); return r; }', True),
    # One instruction of a long program.
    'rule_gain': (HEAD + 'float4 c = t * u; ' + WORK * 2 + 'float4 r; if (c.w > 0.5) r = t; else r = c; return r; }', False),
}
# With every step it has 8 cycles for its one read, with the first three 9: the
# default takes the first three, not the program with its copies.
FEWER_STEPS = ('float4 main(half3 n : TEXCOORD0, half2 p : TEXCOORD1, uniform half3 d, uniform sampler2D s) : COLOR '
               '{ half l = saturate(dot(normalize(n), -d)); l = 0.2 + 0.8 * l * l; return half4(l, l, l, 1) * tex2D(s, p); }')
# Here the first three have 8 as well, the plain copies alone 9.
PLAIN_COPIES = ('float4 main(float2 p : TEXCOORD0, float4 t : TEXCOORD1, float4 u : TEXCOORD2, uniform sampler2D s) : COLOR '
                '{ float4 c = tex2D(s, p); c.xyz = c.yzx * t.xyz + u.xyz; float2 q = p; q.x += 0.25; '
                'float2 r = p; r.x += 0.25; r.y = c.y; return float4(q * r, q); }')
# Small enough that every step is exact in half precision: the evaluator does
# not model rounding.
INPUTS = [([0.5, -0.5, 1.0, -2.0], [-1.0, 0.5, 2.0, 0.5]), ([-0.5, 2.0, -1.0, 1.0], [1.0, -2.0, 1.5, -0.5]),
          ([2.0, 1.0, 0.5, -1.0], [-0.5, 1.5, 1.0, 2.0]), ([0.0, 1.0, -1.0, 2.0], [1.0, 0.0, 2.0, -1.0]),
          ([1.0, 0.5, 1.0, 1.0], [0.5, 1.0, -1.0, 2.0])]


def build(compiler, work, text, copies):
    src, out = work / 's.cg', work / 's.bin'
    src.write_text(text, encoding='utf-8')
    out.unlink(missing_ok=True)
    env = {k: v for k, v in os.environ.items() if k not in ('RSX_FP_COPIES', 'RSX_FP_REASSIGN')}
    if copies:
        env['RSX_FP_COPIES'] = copies
    p = subprocess.run([compiler, '-p', 'sce_fp_rsx', '--emit-container', str(out), str(src)],
                       capture_output=True, text=True, timeout=120, env=env)
    assert p.returncode == 0, p.stderr[-400:]
    blob = out.read_bytes()
    # The same again with the loads of 0 kept: it names the parts that `blob`
    # may read without having written them.
    p = subprocess.run([compiler, '-p', 'sce_fp_rsx', '--emit-container', str(out), str(src)],
                       capture_output=True, text=True, timeout=120, env=dict(env, RSX_FP_ZERO_LOADS='0'))
    assert p.returncode == 0, p.stderr[-400:]
    return fp_eval.with_cuts(blob, fp_eval.removed_zero_loads(out.read_bytes(), blob))


def program(blob):
    return list(F.instructions(F.ucode_words(blob)))


def uniforms(blob):
    """name -> offsets of its inline constants in the ucode"""
    count, table = struct.unpack_from('>2I', blob, 12)
    found = {}
    for i in range(count):
        entry = struct.unpack_from('>12I', blob, table + 48 * i)
        name = blob[entry[4]:blob.index(b'\0', entry[4])].decode()
        if entry[6]:
            n, = struct.unpack_from('>I', blob, entry[6])
            found[name] = struct.unpack_from('>%dI' % n, blob, entry[6] + 4)
    return found


def constant_places(blob):
    at, places = 0, []
    for _, const in program(blob):
        if const is not None:
            places.append(at + 16)
        at += 32 if const is not None else 16
    return places


def with_uniforms(blob, values):
    """the program as it is after the uniforms were set"""
    start, data = struct.unpack_from('>I', blob, 28)[0], bytearray(blob)
    for name, offsets in uniforms(blob).items():
        for o in offsets:
            for lane, v in enumerate(values[name]):
                raw = struct.unpack('>I', struct.pack('>f', v))[0]
                struct.pack_into('>I', data, start + o + 4 * lane, (raw >> 16 | raw << 16) & 0xFFFFFFFF)
    return fp_eval.with_cuts(bytes(data), blob.zero_parts)     # no instruction moved


def colours(blob):
    return [fp_eval.evaluate(blob, {'TEX0': t, 'TEX1': u}, zero_parts=blob.zero_parts) for t, u in INPUTS]


def depth_as_colour(blob):
    """the program with MOV R0, R1.zzzz behind it: the evaluator reads colours"""
    rows, start = program(blob), struct.unpack_from('>I', blob, 28)[0]
    words = []
    for i, (w, const) in enumerate(rows):
        w = list(w)
        if i == len(rows) - 1:
            w[0] &= ~1
        words += w + (list(const) if const is not None else [])
    words += fp_eval._ins(1, 0, 0xF, [0 | (1 << 2) | (0xAA << 9)], end=1)
    code = b''.join(struct.pack('>I', (x >> 16 | x << 16) & 0xFFFFFFFF) for x in words)
    data = bytearray(blob)
    data[struct.unpack_from('>I', blob, 20)[0] + 19] = 0
    size = [at for at in range(0, 20, 4) if struct.unpack_from('>I', blob, at)[0] == len(blob)]
    assert len(size) == 1, 'the size field of the header'
    struct.pack_into('>I', data, size[0], start + len(code))
    struct.pack_into('>I', data, 24, len(code))
    return bytes(data[:start]) + code


def effects(blob, targets, depth):
    """every colour target, None for a killed pixel, and depth"""
    # the depth is a result of the program: no cut may fill R1 in its view
    cuts = fp_eval.ZeroLoadCuts(x for x in blob.zero_parts if (x[0], x[1]) not in (('R', 1), ('H', 2), ('H', 3)))
    views = [(blob, n, blob.zero_parts) for n in range(targets)] + ([(depth_as_colour(blob), 0, cuts)] if depth else [])
    # the view of the depth has one instruction more at the end: the places of the cuts stay
    return [fp_eval.evaluate(b, {'TEX0': t, 'TEX1': u}, scalar_kill=True, color=n, zero_parts=z)
            for b, n, z in views for t, u in EFFECT_INPUTS]


def registers(blob):
    return blob[struct.unpack_from('>I', blob, 20)[0] + 18]


def main():
    compiler, failed = str(Path(sys.argv[1]).resolve()), 0

    def check(name, ok, what):
        nonlocal failed
        failed += not ok
        print('%s: %s: %s' % ('PASS' if ok else 'FAIL', name, what))

    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        # Nobody reads its colour, but it can take the pixel away.
        text = ('#pragma alphakill s\nfloat4 main(float2 p : TEXCOORD0, uniform sampler2D s) : COLOR '
                '{ float4 unread = tex2D(s, p); return float4(p, 0, 1); }')
        for copies in ('0', '63'):
            reads = sum((w[0] >> 24) & 63 == 0x17 for w, _ in program(build(compiler, work, text, copies)))
            check('alpha_kill', reads == 1, '%d texture reads with sub-steps %s' % (reads, copies))
        for name, (text, targets) in EFFECTS.items():
            old, new = (effects(build(compiler, work, text, copies), targets, 'depth' in name) for copies in ('0', '63'))
            check(name, old == new, 'the same colours, kills and depth')
            if 'kill' in name:
                check(name, 0 < sum(v is None for v in old) < len(old), 'some pixels are killed and some not')
            else:
                check(name, len({tuple(v) for v in old}) > 2, 'the inputs matter')
        for name, (text, saved) in CASES.items():
            old, new = build(compiler, work, text, '0'), build(compiler, work, text, '63')
            a, b = len(program(old)), len(program(new))
            check(name, b <= a - saved, '%d instructions, %d without copies' % (a, b))
            check(name, registers(new) <= registers(old), '%d registers, %d without copies' % (registers(old), registers(new)))
            if uniforms(old):
                values = {'k': [0.5, 2.0, -1.0, 4.0], 'm': [4.0, -0.5, 1.5, 0.0]}
                check(name, uniforms(old).keys() == uniforms(new).keys() == values.keys(), 'the same uniforms are patched')
                places = constant_places(new)
                check(name, all(o in places for v in uniforms(new).values() for o in v), 'every patched place is an inline constant')
                wrong = dict(values, k=values['m'], m=values['k'])
                check(name, colours(with_uniforms(new, values)) != colours(with_uniforms(new, wrong)), 'the uniforms matter for the colours')
                old, new = with_uniforms(old, values), with_uniforms(new, values)
            check(name, colours(old) == colours(new), 'the same colours')
        for name, text in KEPT.items():
            old, new = build(compiler, work, text, '0'), build(compiler, work, text, '63')
            if 'sampler' in text:
                check(name, len(program(new)) <= len(program(old)), 'fetches still compile')
            else:
                check(name, colours(old) == colours(new), 'the same colours')
        # The default takes the shorter program only with more than 8 cycles for
        # each texture read and a gain of 3 percent.
        for name, (text, changes) in RULE.items():
            old, new, default = (build(compiler, work, text, copies) for copies in ('0', '63', None))
            check(name, len(program(new)) < len(program(old)), '%d instructions, %d without copies' % (len(program(old)), len(program(new))))
            check(name, program(default) == program(new if changes else old), 'the default %s' % ('takes them out' if changes else 'keeps them'))
        old, first, every, default = (program(build(compiler, work, FEWER_STEPS, copies)) for copies in ('0', '7', '63', None))
        check('fewer_steps', len(every) < len(first) < len(old), '%d, %d and %d instructions' % (len(old), len(first), len(every)))
        check('fewer_steps', default == first, 'the default takes the first steps')
        old, plain, first, every, default = (program(build(compiler, work, PLAIN_COPIES, copies))
                                             for copies in ('0', '1', '7', '63', None))
        check('plain_copies', len(every) <= len(first) <= 8 < len(plain) < len(old),
              '%d, %d, %d and %d instructions' % (len(old), len(plain), len(first), len(every)))
        check('plain_copies', default == plain, 'the default takes the plain copies only')
    print('fp-copy-removal: %s' % ('FAIL (%d)' % failed if failed else 'PASS'))
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
