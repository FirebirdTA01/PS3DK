"""The last step of the fragment back end gives finished programs new registers.

For each program: the one the step started from and the one it made hold the
same value at every read (fp_value_flow.py), have the same instructions, and
give the same numbers for negative, fractional and large inputs; the result
needs fewer registers than the program without the step and is not longer.  The
value check itself is run on planted faults, each of which it must report.

The compiler takes that result only where the program before it takes at least
15 percent longer by the count above 17 registers alone.  The rule is written
down here a second time (register_time) and compared with what it did.
"""

import math
import os
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

import fp_eval
import fp_sources as F
import fp_value_flow as V

HEAD = 'float4 main(float4 t : TEXCOORD0, float4 u : TEXCOORD1) : COLOR { '
# name: (source, the registers it may need at most with the step)
SHADERS = {
    'scalar_beside_vector': (HEAD + '''
        float3 a = t.xyz + 0.5; float3 b = u.xyz - 0.25; float p = t.w * 0.5; float q = u.w + 2;
        a = a * b + p; b = b * a + q; p = p * q + a.x; q = q * p + b.y;
        a = a * q + b; b = b * p + a; p = p + q * b.z; q = q * a.z + p;
        return float4(a * p + b * q, p * q); }''', 2),
    'results_of_dots_and_divisions': (HEAD + '''
        float3 a = t.xyz * u.w + 1; float3 b = u.yzx + t.w;
        float p = dot(a, b); float q = a.x / (abs(b.y) + 1); float r = dot(b, b) + 1;
        a = a * p + b; b = b * q + a / r; p = p * q + r; q = dot(a.xy, b.yz) + p; r = r + q / (p * p + 1);
        return float4(a * p + b * r, q + r); }''', 3),
    'select': (HEAD + '''
        float3 a = t.xyz; float3 b = u.xyz; float p = t.w; float q = u.w;
        if (a.x > b.x) p = q * 2; a = a * p + b; if (p > q) q = p - a.y; b = b * q + a;
        p = p + b.z * q; a = a + b * p; q = (p < a.x) ? q * a.z : p;
        return float4(a * q + b, p + q); }''', 3),
    'loop': (HEAD + '''
        float3 a = t.xyz * 0.1; float3 b = u.xyz * 0.1; float p = t.w * 0.1; float q = 0.25;
        for (int i = 0; i < 60; i++) { a = frac(a * b + p); p = frac(p * q + a.y); b = frac(b + a * q); q = frac(q + p * b.x); }
        return float4(a + b * p, q); }''', 2),
    'colours_and_depth': ('''void main(float4 t : TEXCOORD0, float4 u : TEXCOORD1,
        out float4 c0 : COLOR0, out float4 c1 : COLOR1, out float d : DEPTH) {
        float3 a = t.xyz * u.w; float p = t.w + 0.5; float3 b = u.xyz * p; float q = p * u.x;
        a = a * q + b; p = p * a.x + q; b = b * p + a; q = q + p * b.y;
        c0 = float4(a * q, p); c1 = float4(b, q * p); d = p * 0.25 + q; }''', 3),
    'half_colour': ('''half4 main(float4 t : TEXCOORD0, float4 u : TEXCOORD1) : COLOR {
        half3 a = t.xyz; half3 b = u.xyz; half p = t.w; half q = u.w;
        a = a * b + p; b = b * a + q; p = p * q + a.x; q = q * p + b.y; a = a * q + b;
        return half4(a * p + b, q); }''', 4),
}
INPUTS = [([0.25, -0.75, 1.5, -2.125], [-1.25, 0.5, 3.75, 0.125]), ([-3.5, 2.25, -0.0625, 0.875], [0.75, -2.5, 1.125, -1.75]),
          ([17.5, -40.25, 8.0, 3.375], [-12.75, 6.5, -0.5, 21.0]), ([0.0, 1.0, -1.0, 2.0], [1.0, 0.0, 2.0, -1.0]),
          # small enough that the long products stay finite
          ([.01171875, -.015625, .0234375, -.0078125], [.25, .5, -.375, .125])]


def environment(mode):
    """`mode` None: as a user runs it"""
    env = {k: v for k, v in os.environ.items() if k != 'RSX_FP_REASSIGN'}
    # The step that takes out copies runs before this one; without it every mode
    # here starts from the same program.
    env['RSX_FP_COPIES'] = '0'
    # The order step looks at the same programs after this one; this test is about
    # the registers alone.
    env['RSX_FP_FEW_LIVE'] = '0'
    # and the loads of 0 stay, which a later step takes out of the default build
    env['RSX_FP_ZERO_LOADS'] = '0'
    return env if mode is None else dict(env, RSX_FP_REASSIGN=mode)


def conditional_output(n):
    """`n` values that live together, and an output that is written and then written again under a condition"""
    size = lambda i: 'float3' if i % 3 else 'float'
    lanes = lambda i: ('t.xyz', 'u.zxy') if i % 3 else ('t.w', 'u.x')
    v = ''.join('%s v%d = %s * %d.5 + %s; ' % (size(i), i, lanes(i)[0], i + 1, lanes(i)[1]) for i in range(n))
    v += ''.join('v%d = v%d * v%d.x + v%d.x; ' % (i, i, (i + 5) % n, (i + 9) % n) for i in range(n))
    v += 'float3 r = 0; ' + ''.join('r += v%d; ' % (i * 7 % n) for i in range(n))
    return HEAD + v + 'float3 z = r.zxy * v1 + v2; if (v0 > v3) r = z; return float4(r, v0); }'


def register_time(count):
    """Thousandths of a program's own cycles, as measured on the PS3 for 2 to 48 declared registers."""
    return max(1000, 21640 // (384 // max(count, 2)))


def worth_it(before, after):
    return register_time(before) * 100 >= register_time(after) * 115


def wide(n):
    """`n` float3 and `n` float values that all live at the same time"""
    v = ''.join('float3 a%d = t.xyz * %d.5 + u.zxy; float p%d = t.w * %d.25 + u.w; ' % (i, i + 1, i, i + 2) for i in range(n))
    v += ''.join('a%d = a%d * p%d + a%d; p%d = p%d * a%d.x + p%d; ' % (i, i, (i + 1) % n, (i + 3) % n, i, i, (i + 2) % n, (i + 5) % n) for i in range(n))
    return HEAD + v + 'float3 s = 0; float q = 0; ' + ''.join('s += a%d * p%d; q = q * 0.5 + p%d; ' % (i, n - 1 - i, i) for i in range(n)) + 'return float4(s, q); }'


def small_vectors(size, n):
    """`n` float2 or float3 values that all live at the same time"""
    lanes = ('xy yz zw wx' if size == 2 else 'xyz yzw zwx wxy').split()
    v = ''.join('float%d v%d = t.%s * %d.5 + u.%s; ' % (size, i, lanes[i % 4], i + 1, lanes[(i * 3 + 1) % 4]) for i in range(n))
    v += 'float%d r = 0; ' % size
    v += ''.join('r = r * v%d + v%d; ' % (i, (i * 7 + 3) % n) for i in range(n))
    return HEAD + v + 'return r.%s; }' % ('xyyx' if size == 2 else 'xyzx')


def build(compiler, work, text, mode, *more):
    src, out = work / 's.cg', work / 's.bin'
    src.write_text(text, encoding='utf-8')
    return build_file(compiler, src, out, mode, *more)


def build_file(compiler, src, out, mode, *more):
    out.unlink(missing_ok=True)
    p = subprocess.run([compiler, '-p', 'sce_fp_rsx', *more, '--emit-container', str(out), str(src)],
                       capture_output=True, text=True, timeout=120, env=environment(mode))
    assert p.returncode in (0, 1) and (p.returncode == 0) == out.exists(), p.stderr[-400:]
    return out.read_bytes() if out.exists() else None


def counts(blob):
    return (len(V.program(blob)), blob[struct.unpack_from('>I', blob, 20)[0] + 18])


def numbers(blob, inout=()):
    return [fp_eval.evaluate(blob, {'TEX0': t, 'TEX1': u, 'COL1': u}, color=colour)
            for t, u in INPUTS for colour in V.targets(blob, inout)]


def with_words(blob, words):
    at, size = struct.unpack_from('>2I', blob, 24)[::-1]
    return blob[:at] + b''.join(struct.pack('>I', F.unswap(w)) for w in words) + blob[at + size:]


def planted(blob):
    """Every program that differs from `blob` in one register, one read lane or one written lane."""
    words, at = F.ucode_words(blob), 0
    for w, const, _ in V.program(blob):
        op = (w[0] >> 24) & 0x3F
        if not V.branch(w) and op not in V.NONE:
            def change(k, value, what):
                new = list(words)
                new[at + k] = value
                return with_words(blob, new), 'instruction at word %d: %s' % (at, what)
            if V.destination(w):
                yield change(0, w[0] ^ (1 << 1), 'written register')
                lanes = V.destination(w)[2]
                if len(lanes) == 1:
                    yield change(0, (w[0] & ~(0xF << 9)) | 1 << (9 + (lanes[0] + 1) % 4), 'written lane')
                elif len(lanes) < 4:
                    turned = sum(1 << (lane + 1) % 4 for lane in lanes)
                    yield change(0, (w[0] & ~(0xF << 9)) | turned << 9, 'written lanes')
            for slot in range(1, V.arity(op) + 1):
                if w[slot] & 3 == F.TEMP:
                    yield change(slot, w[slot] ^ (1 << 2), 'register of source %d' % slot)
                for _, lane in V.reads(w, slot)[:1]:
                    yield change(slot, w[slot] ^ (1 << (9 + 2 * lane)), 'lane of source %d' % slot)
        at += 4 if const is None else 8


def written(blob, *code):
    """`blob` with this code, which has to be as long as its own."""
    code = [w for one in code for w in one]
    assert len(code) == len(F.ucode_words(blob)), (len(code), len(F.ucode_words(blob)))
    return with_words(blob, code)


IDENTITY = 0xE4 << 9


def op(code, reg, mask, source, *, bits=0, test=7, lanes=0xE4, end=0):
    """One instruction with one source; an input is TEX0 or TEX1 by bits 13 to 16."""
    return [code << 24 | bits | mask << 9 | reg << 1 | end, source | test << 18 | lanes << 21, IDENTITY, IDENTITY]


def by_hand(compiler, work):
    """Faults in shapes that no shader above has."""
    tex0, tex1, reg2 = 1 | IDENTITY, 1 | IDENTITY, 2 << 2 | 0x44 << 9     # R2.xyxy
    y_for_x = 0xE5 << 9
    # A fetch at a coordinate that one path leaves unwritten.
    start = build(compiler, work, 'float4 main(float4 t : TEXCOORD0, uniform sampler2D s) : COLOR'
                                  '{ float2 c = t.xy * t.zw; return tex2D(s, c * c.yx); }', '0')
    none, cc, first, second = 1 << 30, 1 << 8, 4 << 13, 5 << 13
    fetch = [written(start, op(1, 0, 1, tex0, bits=none | cc | first), op(1, 2, 3, tex0, bits=first, test=5, lanes=0),
                     op(0x17, 0, 15, 2 << 2 | s, end=1)) for s in (IDENTITY, y_for_x)]
    # A loop of no pass keeps what was there before it.
    start = build(compiler, work, HEAD + 'float4 a = t * u; a = a * a.yxwz + t; a = a * a.zwxy + u; return a * a.wzyx; }', '0')
    size = len(F.ucode_words(start)) // 4
    loop = lambda count: [3 << 24, IDENTITY, 1 << 31 | 1 << 19 | count << 2, 12]
    loops = [[op(1, 2, 3, 1 | s, bits=first), loop(count), op(1, 2, 3, tex1, bits=second)] for count in (0, 1) for s in (IDENTITY, y_for_x)]
    tail = [op(1, 3, 15, tex0, bits=first)] * (size - 4) + [op(1, 0, 15, reg2, end=1)]
    loops = [written(start, *code, *tail) for code in loops]
    assert V.compare(fetch[0], fetch[0]) == 0 and V.compare(loops[2], loops[2]) == 0
    for what, a, b in (('a coordinate unwritten on one path', *fetch), ('a loop of no pass', *loops[:2])):
        try:
            V.compare(a, b)
        except V.Difference:
            continue
        raise AssertionError('planted fault not seen: ' + what)
    print('PASS: the value check knows a half written coordinate and refuses a loop of no pass')
    # IF: an outer one in instructions 2 to 9 and an inner one in its first part.
    start = build(compiler, work, HEAD + 'float4 a = t * u; ' + 'a = a * a.yxwz + t; a = a * a.zwxy + u; ' * 5 + 'return a; }', '0')
    size = len(F.ucode_words(start)) // 4
    branch = lambda other, end: [0x42 << 24, IDENTITY | 4 << 18, 1 << 31 | other, end]
    fence, test = [0x3E << 24, IDENTITY, IDENTITY, IDENTITY], lambda source: op(1, 0, 1, source, bits=none | cc | (first if source == tex0 else second))

    def ifs(source, outer, inner):
        code = [op(1, 0, 15, 1 | source, bits=first), test(tex0), branch(*outer), fence, op(1, 0, 1, tex1, bits=none | cc | second),
                branch(*inner), fence, op(1, 0, 15, tex1, bits=second), fence, op(1, 0, 15, 1 | 0xAA << 9, bits=first)]
        assert size > len(code) + 1, size
        return written(start, *code, *[op(1, 3, 15, tex0, bits=first)] * (size - len(code) - 1), op(1, 0, 15, IDENTITY, end=1))
    for what, outer, inner in (('leads to the second part around it', (32, 40), (32, 32)), ('leads into an instruction', (33, 40), (32, 32)),
                               ('leads behind the program', (4 * size, 4 * size), (32, 32)),
                               ('crosses the end of its part', (32, 40), (36, 36)), ('has its parts out of order', (40, 32), (28, 28))):
        try:
            V.compare(ifs(IDENTITY, outer, inner), ifs(y_for_x, outer, inner))
        except V.Difference as e:
            assert 'IF' in str(e), '%s: %s' % (what, e)
            continue
        raise AssertionError('not refused: an IF that ' + what)
    # The same with an outer IF of one part: followed, and the fault is seen.
    one = (40, 40), (32, 32)
    assert V.compare(ifs(IDENTITY, *one), ifs(IDENTITY, *one)) == 0
    try:
        V.compare(ifs(IDENTITY, *one), ifs(y_for_x, *one))
    except V.Difference as e:
        assert 'IF' not in str(e), e
    else:
        raise AssertionError('planted fault not seen: a lane that only passes an IF')
    print('PASS: the value check follows IF and refuses five shapes that it does not know')


def undeclared(blob):
    """(instruction, register, half) of every source that is no declared register, or one from 48 on"""
    declared, bad = counts(blob)[1], []
    for i, (w, _, _) in enumerate(V.program(blob)):
        for q in w[1:1 + V.arity((w[0] >> 24) & 63)] if not w[2] >> 31 else ():
            reg, half = (q >> 2) & 63, bool(q & 256)
            if q & 3 == 0 and (reg >= 48 or (reg // 2 if half else reg) >= declared):
                bad.append((i, reg, half))
    return bad


def over_the_limit(compiler, work, n=56):
    """`n` float2 values that live together: more registers than there are in the
    first assignment, which gives each value one, and few after the last step."""
    lanes = 'xy yz zw wx'.split()
    v = ''.join('float2 v%d = t.%s * %.8f + u.%s; ' % (i, lanes[i % 4], (i + 1) / 128, lanes[(i * 3 + 1) % 4]) for i in range(n))
    v += 'float2 r = 0; ' + ''.join('r = r * v%d + v%d; ' % (i, (i * 7 + 3) % n) for i in range(n))
    text = HEAD + v + 'return r.xyyx; }'
    src, out = work / 'over.cg', work / 'over.bin'
    src.write_text(text, encoding='utf-8')
    env = {k: e for k, e in os.environ.items() if not k.startswith('RSX_')}
    results = []
    for more in (dict(RSX_FP_REASSIGN='0'), {}):
        out.unlink(missing_ok=True)
        done = subprocess.run([compiler, '-p', 'sce_fp_rsx', '--emit-container', str(out), str(src)],
                              capture_output=True, text=True, timeout=120, env=dict(env, **more))
        results.append((done.returncode, out.exists(), done.stderr))
    assert results[0][:2] == (1, False) and 'temp register' in results[0][2], 'without the step: %s' % (results[0],)
    assert results[1][:2] == (0, True), 'refused: ' + results[1][2][-300:]
    blob = out.read_bytes()
    for t, u in (((.5, -.25, 1, .75), (.375, .25, .125, -.5)), ((-1, .0625, 0, 0), (0, .5, -.5, .375))):
        at = lambda source, which: [source['xyzw'.index(lane)] for lane in lanes[which % 4]]
        value = [[a * (i + 1) / 128 + b for a, b in zip(at(t, i), at(u, i * 3 + 1))] for i in range(n)]
        want = [0.0, 0.0]
        for i in range(n):
            want = [w * a + b for w, a, b in zip(want, value[i], value[(i * 7 + 3) % n])]
        got = fp_eval.evaluate(blob, {'TEX0': list(t), 'TEX1': list(u)})
        assert all(abs(got[k] - want[(0, 1, 1, 0)[k]]) < 1e-5 * (1 + abs(got[k])) for k in range(4)), (got, want)
    # Coordinates that nothing ever set have no register: refused, with few
    # values and with many, instead of naming one the program does not declare.
    few = HEAD + 'return t; }'
    for body in (few, text):
        src.write_text(body.replace('float4 u : TEXCOORD1)', 'float4 u : TEXCOORD1, uniform sampler2D s)')
                           .replace(': COLOR { ', ': COLOR { float4 c; c.x = t.x; ')
                           .replace('; }', ' + tex2D(s, c.zw); }'), encoding='utf-8')
        out.unlink(missing_ok=True)
        done = subprocess.run([compiler, '-p', 'sce_fp_rsx', '--emit-container', str(out), str(src)],
                              capture_output=True, text=True, timeout=120, env=env)
        assert done.returncode == 1 and not out.exists() and 'fp-unwritten-source' in done.stderr, \
            'coordinates nothing wrote: %d %s' % (done.returncode, done.stderr[-300:])
    # The same with a part that is written and read: the value has a register, and
    # the last step may not leave the read of the other part at its old number.
    # Refused, or every register the program names is one it declares.
    v = ''.join('float2 s%d = t.xy * %d.0 + u.zw; ' % (i, i + 1 if i % 4 < 2 else -i - 1) for i in range(53))
    v += 'float2 r = 0; ' + ''.join('r += s%d; ' % i for i in range(53))
    v += ''.join('r += s%d.yx * 0.5; ' % i for i in reversed(range(53)))
    src.write_text(HEAD.replace('float4 u : TEXCOORD1)', 'float4 u : TEXCOORD1, uniform sampler2D s)') +
                   'float4 c; c.xy = t.xy; float4 a = tex2D(s, c.zw); ' + v + 'return r.xyyx + a + c.xyxy; }', encoding='utf-8')
    out.unlink(missing_ok=True)
    done = subprocess.run([compiler, '-p', 'sce_fp_rsx', '--emit-container', str(out), str(src)],
                          capture_output=True, text=True, timeout=120, env=env)
    assert done.returncode in (0, 1) and (done.returncode == 0) == out.exists(), done.stderr[-300:]
    if out.exists():
        assert not undeclared(out.read_bytes()), 'registers it does not declare: %s' % undeclared(out.read_bytes())[:3]
    else:
        assert 'register' in done.stderr, done.stderr[-300:]
    print('PASS: %d float2 that the first registers do not hold, %d registers' % (n, counts(blob)[1]))


def main(compiler):
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        faults = missed = changed = 0
        for name, (text, most) in SHADERS.items():
            without, start, made = (build(compiler, work, text, mode) for mode in ('0', 'from', '1'))
            assert made, name + ': refused'
            V.compare(start, made)
            a, b = counts(without), counts(made)
            assert b[1] <= most and b[0] <= a[0], '%s: %s became %s, at most %d registers' % (name, a, b, most)
            assert b[1] < a[1], name + ': the step did not lower the register count'
            assert numbers(made) == numbers(without), '%s: %s became %s' % (name, numbers(without), numbers(made))
            assert build(compiler, work, text, '1') == made, name + ': two runs differ'
            assert build(compiler, work, text, '1', '-O0') == build(compiler, work, text, '0', '-O0'), name + ': -O0 runs the step'
            assert V.compare(made, made) == 0
            for blob, what in planted(made):
                faults += 1
                try:
                    V.compare(made, blob)
                except V.Difference:
                    continue
                missed += 1
                print('FAIL: %s: planted fault not seen, %s' % (name, what))
            print('PASS: %s, %d registers instead of %d, %d instructions' % (name, b[1], a[1], b[0]), flush=True)
        assert not missed and faults > 200, '%d of %d planted faults not seen' % (missed, faults)
        print('PASS: the value check reports all %d planted faults' % faults)
        by_hand(compiler, work)
        over_the_limit(compiler, work)
        for name in ('COL1', 'COL2', 'COL3', 'COLOR1', 'COLOR01', 'COLOR[1]', 'color1'):
            for kind in ('float4', 'half4'):
                blob = build(compiler, work, 'void main(float4 a : TEXCOORD0, out %s c : COLOR0, out %s d : %s) { c = a; d = a.yxwz; }' % (kind, kind, name), '0')
                assert blob and len(V.targets(blob)) == 2, name + ': the second colour is not known'
                for wrong, what in planted(blob):
                    try:
                        V.compare(blob, wrong)
                    except V.Difference:
                        continue
                    raise AssertionError('%s %s: planted fault not seen, %s' % (kind, name, what))
        for kind in ('float4', 'half4'):
            for value in ('a.yxwz', 'd.yxwz + a'):
                text = 'void main(float4 a : TEXCOORD0, out %s c : COLOR0, inout %s d : COLOR1) { c = a; d = %s; }' % (kind, kind, value)
                blob, extra = build(compiler, work, text, '0'), V.inout_colours(text)
                assert blob and V.targets(blob, extra) == [0, 1] and len(numbers(blob, extra)) == 2 * len(INPUTS), text
                for wrong, what in planted(blob):
                    try:
                        V.compare(blob, wrong, extra)
                    except V.Difference:
                        continue
                    raise AssertionError('%s: planted fault not seen, %s' % (text, what))
        print('PASS: every name of a second colour is followed, inout too')
        for n, less in ((36, 1), (47, 1)):
            os.environ['RSX_FP_PLACE_AGAIN'] = '0'
            once = build(compiler, work, conditional_output(n), '1')
            os.environ['RSX_FP_PLACE_AGAIN'] = '60'
            again = build(compiler, work, conditional_output(n), '1')
            del os.environ['RSX_FP_PLACE_AGAIN']
            assert once and again == build(compiler, work, conditional_output(n), '1'), '60 rounds are the default'
            V.compare(once, again)
            assert counts(again)[1] <= counts(once)[1] - less and numbers(again)[-1] == numbers(once)[-1], (n, counts(once), counts(again))
            print('PASS: %d values, %d registers instead of %d when a value without a place goes first' % (n, counts(again)[1], counts(once)[1]))
        for n in (26, 31, 37):
            start, made = (build(compiler, work, conditional_output(n), mode) for mode in ('from', '1'))
            assert made, 'a conditional output with %d values: refused' % n
            V.compare(start, made)
            assert numbers(made)[-1] == numbers(start)[-1] and all(map(math.isfinite, numbers(made)[-1])), 'a conditional output: other numbers'
            assert counts(made)[1] < counts(start)[1], 'a conditional output with %d values: the step did not run, %s' % (n, counts(made))
            print('PASS: %d values and a conditional output, %d registers instead of %d' % (n, counts(made)[1], counts(start)[1]))

        taken = {}
        for n in range(6, 31, 2):
            without, start, made, used = (build(compiler, work, wide(n), mode) for mode in ('0', 'from', '1', None))
            assert used, 'wide %d: refused' % n
            V.compare(start, made)
            a, b = counts(without), counts(made)
            want = made if worth_it(a[1], b[1]) else without
            print('      wide %d: %d registers, %d with the step, %s' % (n, a[1], b[1], 'taken' if want == made else 'not taken'))
            assert used == want, 'wide %d: the compiler did not follow the rule' % n
            if made != without:
                taken.setdefault(want == made, []).append(n)
        assert len(taken) == 2, 'the rule was not tested both ways: %s' % taken
        print('PASS: new registers only where the rule for the count asks for them: taken for %d programs, left for %d' % (len(taken[True]), len(taken[False])))

        # Two float2 share a register, two float3 do not fit into one.
        for size, n, most in ((2, 36, 19), (2, 44, 23), (3, 28, 29)):
            without, start, made = (build(compiler, work, small_vectors(size, n), mode) for mode in ('0', 'from', '1'))
            V.compare(start, made)
            a, b = counts(without), counts(made)
            assert b[1] <= most and b[0] <= a[0], '%d float%d: %s became %s, at most %d registers' % (n, size, a, b, most)
            assert numbers(made) == numbers(without), '%d float%d: other numbers' % (n, size)
            assert all(map(math.isfinite, numbers(made)[-1])), '%d float%d: no finite number to compare' % (n, size)
            print('PASS: %d float%d, %d registers instead of %d' % (n, size, b[1], a[1]), flush=True)

        corpus = Path(__file__).resolve().parents[2] / 'tools/rsx-cg-compiler/tests/shaders'
        seen = 0
        for src in sorted(corpus.glob('*_f.cg')) + sorted(corpus.glob('*.fcg')):
            without, start, made = (build_file(compiler, src, work / 'c.bin', mode) for mode in ('0', 'from', '1'))
            used = build_file(compiler, src, work / 'c.bin', None)
            assert (without is None) == (made is None) == (start is None) == (used is None), src.name + ': acceptance changed'
            if made is None:
                continue
            assert used == (made if worth_it(counts(without)[1], counts(made)[1]) else without), src.name + ': not the rule'
            seen += 1
            if made == without:
                continue
            changed += 1
            V.compare(start, made, V.inout_colours(src.read_text(encoding='utf-8', errors='replace')))
            a, b = counts(without), counts(made)
            assert b[1] < a[1] and b[0] <= a[0], '%s: %s became %s' % (src.name, a, b)
        assert seen > 100 and changed, (seen, changed)
        print('PASS: %d shaders of the repository, %d with fewer registers, every value followed' % (seen, changed))


if __name__ == '__main__':
    main(sys.argv[1])
