"""Whole numbers up to 2048 live in half registers when that saves registers.

Every program holds many such numbers at once.  It must give the same values as
with the step left out (RSX_FP_SMALL_HALF=0), and as the source calculated here.
"""
import contextlib
import io
import os
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

import fp_eval as E
import fp_register_assignment_check as assignment

COUNT = 22
HALF = 1 << 7


def program(value, rest=''):
    """COUNT vectors made by `value`, all live together and each read twice."""
    text = 'float4 main(float4 a:TEXCOORD0,float4 b:TEXCOORD1,uniform float4 u):COLOR{float4 r=0;'
    text += ''.join('float4 s%d=%s;' % (i, value.replace('#', str(i))) for i in range(COUNT)) + rest
    # The second reads run the other way round, so no order ends them early.
    text += ''.join('r=r*.5+s%d*b;' % i for i in range(COUNT))
    text += ''.join('r=r*.5+s%d*b.yzwx;' % ((i * 7 + 3) % COUNT) for i in range(COUNT))
    return text + 'return r;}'


STEP = '(a>#*.0625)'
# name: value, does the step save registers here
CASES = {
    'comparison': ('(float4)%s' % STEP, True),
    'select': ('%s?float4(1,2,3,4):float4(0,-1,-2,-2048)' % STEP, True),
    'product and sum': ('(float4)%s*(float4)(b>#*.03125)+(float4)(a.yzwx<b)' % STEP, True),
    'smallest and largest': ('min((float4)%s*3,(float4)(b>#*.03125)*2)' % STEP, True),
    # 2049 is not a half, .1 is not either, and nothing is known of a uniform.
    'above 2048': ('(float4)%s*1024+(float4)(b>#*.03125)*1025' % STEP, False),
    'a fraction': ('%s?float4(.1,.2,.3,.7):float4(0,1,2,3)' % STEP, False),
    'a uniform': ('%s?u:float4(0,1,2,3)' % STEP, False),
}
# The compared values differ by less than a half can show.
CLOSE = '(float4)(a*(1+#*.0001220703125)>b)'

INPUTS = [
    {'TEX0': [.5, .25, .75, 1.25], 'TEX1': [.125, .5, .25, 1]},
    {'TEX0': [0, 1.5, -.5, .0625], 'TEX1': [1, -.25, .5, .75]},
    {'TEX0': [2, 2, 2, 2], 'TEX1': [.75, .75, .75, .75]},
    {'TEX0': [-1, -1, 1, .3125], 'TEX1': [.5, 1, -1, .25]},
]
NEAR = [{'TEX0': [x, x, x, x], 'TEX1': [y, y, y, y]}
        for x, y in ((1, 1), (1, 1.0010986328125), (1, 1.001220703125), (1, 1.00244140625), (.5, .5005))]


def build(compiler, text, small):
    with tempfile.TemporaryDirectory(prefix='fp-small-half-') as folder:
        source, out = os.path.join(folder, 'p.cg'), os.path.join(folder, 'p.fpo')
        with open(source, 'w') as f:
            f.write(text)
        done = subprocess.run([compiler, '-p', 'sce_fp_rsx', '--emit-container', out, source], text=True,
                              capture_output=True, timeout=60, env=dict(os.environ, RSX_FP_SMALL_HALF=small))
        if done.returncode or not os.path.exists(out):
            raise SystemExit('not built: ' + done.stderr[-400:])
        with open(out, 'rb') as f:
            return f.read()


def registers(blob):
    return blob[int.from_bytes(blob[20:24], 'big') + 18]


def half_writes(blob):
    """Writes of a half register, and the comparisons among them that are not full precision."""
    found = rounded = 0
    for words, _ in E.instructions(E.ucode_words(blob)):
        if words[2] >> 31 or words[0] >> 30 & 1 or not words[0] & HALF:
            continue
        found += 1
        rounded += 0x0A <= (words[0] >> 24) & 63 <= 0x0F and (words[0] >> 22) & 3 != 0
    return found, rounded


def values(blob, inputs):
    # The hardware gets a uniform as constants written into the program.
    start, block = int.from_bytes(blob[28:32], 'big'), struct.pack('>4f', .25, 5000.5, -.75, 3)
    blob = bytearray(blob)
    for at in E._patched_blocks(bytes(blob)):
        blob[start + at:start + at + 16] = b''.join(block[k + 2:k + 4] + block[k:k + 2] for k in range(0, 16, 4))
    blob, out = bytes(blob), []
    for i in inputs:
        try:
            out.append(E.evaluate(blob, i))
        except (E.Unmodelled, E.UndefinedValue) as e:
            out.append(str(e))
    return out


def wanted(i):
    """The comparison program, in binary64: every number in it is exact there."""
    a, b, r = i['TEX0'], i['TEX1'], [0.0] * 4
    s = [[float(x > k * .0625) for x in a] for k in range(COUNT)]
    for k in range(COUNT):
        r = [x * .5 + y * z for x, y, z in zip(r, s[k], b)]
    for k in range(COUNT):
        r = [x * .5 + y * z for x, y, z in zip(r, s[(k * 7 + 3) % COUNT], b[1:] + b[:1])]
    return r


def pairs(compiler, bad):
    """Vectors of two lanes that go into half registers and into other lanes at once."""
    count = 32
    text = 'float4 main(float4 a:TEXCOORD0,float4 b:TEXCOORD1):COLOR{float4 r=0;'
    text += ''.join('float2 s%d=(float2)(a.xy>%d*.0625);' % (i, i) for i in range(count))
    text += ''.join('r=r*.5+s%d.xyyx*b;' % i for i in range(count))
    text += ''.join('r=r*.5+s%d.yxyx*b.yzwx;' % ((i * 7 + 3) % count) for i in range(count)) + 'return r;}'
    built = {}
    with tempfile.TemporaryDirectory(prefix='fp-small-half-') as folder:
        for small, mode in (('0', 'from'), ('0', '1'), ('1', '1')):
            os.environ['RSX_FP_SMALL_HALF'] = small
            built[small, mode] = assignment.build(compiler, Path(folder), text, mode)
    del os.environ['RSX_FP_SMALL_HALF']
    start, full, half = built.values()
    moved = sum((w[0] ^ v[0]) & HALF != 0 and (w[0] ^ v[0]) >> 9 & 15 != 0 for (w, _), (v, _) in
                zip(E.instructions(E.ucode_words(start)), E.instructions(E.ucode_words(half))))
    if not values(start, INPUTS + NEAR) == values(full, INPUTS + NEAR) == values(half, INPUTS + NEAR):
        bad.append('two lanes: other values')
    if not registers(half) < registers(full) < registers(start) or not moved:
        bad.append('two lanes: %d, %d and %d registers, %d writes moved both ways'
                   % (registers(start), registers(full), registers(half), moved))
    print('two lanes: registers %d, in full registers %d, before %d; %d writes go to a half register and another lane'
          % (registers(half), registers(full), registers(start), moved))


def neighbours(compiler, bad):
    """float3 values, and half2 values that fit into the lane each of them leaves free."""
    count = 16
    text = 'float4 main(float4 a:TEXCOORD0,float4 b:TEXCOORD1):COLOR{float4 r=0;'
    text += ''.join('float3 f%d=a.xyz*b.wzy+%d*.25;half2 h%d=(half2)(a.zw*%d*.125);' % (i, i, i, i + 1) for i in range(count))
    text += ''.join('r=r*.5+f%d.xyzx*b;' % i for i in range(count)) + ''.join('r=r*.5+h%d.xyyx*b;' % i for i in range(count))
    text += ''.join('r=r*.5+f%d.zxyz*b.yzwx;' % ((i * 7 + 3) % count) for i in range(count))
    text += ''.join('r=r*.5+h%d.yxyx*b.yzwx;' % ((i * 5 + 3) % count) for i in range(count)) + 'return r;}'
    with tempfile.TemporaryDirectory(prefix='fp-small-half-') as folder:
        start, now = (assignment.build(compiler, Path(folder), text, mode) for mode in ('from', '1'))
    code = E.instructions(E.ucode_words(now))
    full, half = set(), set()
    for w, _ in code:
        if not w[2] >> 31 and not w[0] >> 30 & 1 and w[0] >> 9 & 15:
            (half if w[0] & HALF else full).add((w[0] >> 1 & 63) // (2 if w[0] & HALF else 1))
    try:
        assignment.V.compare(start, now)
    except assignment.V.Difference as e:
        bad.append('neighbours: %s' % e)
    if values(start, INPUTS + NEAR) != values(now, INPUTS + NEAR):
        bad.append('neighbours: other values')
    print('neighbours: registers %d, before %d; %d hold values of both sizes' % (registers(now), registers(start), len(full & half)))
    if registers(now) > count + 2:
        bad.append('neighbours: %d registers for %d float3 and half2' % (registers(now), count))


def main():
    compiler = sys.argv[1]
    with contextlib.redirect_stdout(io.StringIO()):
        assert E.self_test()
    bad, programs = [], 0
    for name, (value, saves) in list(CASES.items()) + [('close values', (CLOSE, True))]:
        inputs = NEAR if name == 'close values' else INPUTS
        text = program(value)
        off, on = build(compiler, text, '0'), build(compiler, text, '1')
        programs += 1
        good, now = values(off, inputs), values(on, inputs)
        if any(isinstance(v, str) for v in good):
            bad.append('%s: not evaluated without the step: %s' % (name, good))
        if now != good:
            bad.append('%s: other values: %s, not %s' % (name, now, good))
        if name == 'comparison' and any(max(abs(x - y) for x, y in zip(v, wanted(i))) > 1e-6
                                        for v, i in zip(good, inputs)):
            bad.append('comparison: not the values of the source')
        found, rounded = half_writes(on)
        if rounded:
            bad.append('%s: %d comparisons round what they compare' % (name, rounded))
        if half_writes(off)[0]:
            bad.append('%s: the switch does not leave the step out' % name)
        if not saves and found:
            bad.append('%s: %d writes of a half register' % (name, found))
        if saves and not (registers(on) < registers(off) and found):
            bad.append('%s: %d registers, %d without the step' % (name, registers(on), registers(off)))
        print('%s: registers %d, without the step %d; half writes %d'
              % (name, registers(on), registers(off), found))
    pairs(compiler, bad)
    neighbours(compiler, bad)
    for line in bad:
        print('FAIL:', line)
    print('fp-small-half: %d programs, %d failures' % (programs + 2, len(bad)))
    return 1 if bad else 0


if __name__ == '__main__':
    raise SystemExit(main())
