#!/usr/bin/env python3
"""A fragment program above 17 registers is also built in an order that keeps few
values live.

More than 17 declared registers cost time on the hardware, so the compiler takes
another order when its estimate (instructions times the measured factor for the
registers) is at least 5 percent better.  Checked here, against the same program
with RSX_FP_FEW_LIVE=0, which leaves the step out:

  - programs with many values at once get fewer registers and the same colours,
    and the estimate is at least 5 percent better;
  - a program with 17 registers or fewer does not change;
  - the reads of one texture keep the order of the source, unless another is clearly
    (15 percent) better;
  - two runs give the same bytes.
"""
import os
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

import fp_eval
import fp_sources as F

INPUTS = [([0.25, -0.75, 1.5, -2.125], [-1.25, 0.5, 3.75, 0.125]), ([-3.5, 2.25, -0.0625, 0.875], [0.75, -2.5, 1.125, -1.75]),
          ([0.0, 1.0, -1.0, 2.0], [1.0, 0.0, 2.0, -1.0])]


def taps(n, uses):
    """a filter: `n` reads of one texture at neighbouring points, then used in the order of `uses`"""
    read = ''.join('float4 a%d = tex2D(s, t.xy + float2(%.3f, 0.5)); ' % (i, 0.001 * (i + 1)) for i in range(n))
    used = ''.join('r = r * a%d.wzyx + a%d; ' % pair for pair in uses)
    return ('float4 main(float4 t : TEXCOORD0, float4 u : TEXCOORD1, uniform sampler2D s) : COLOR '
            '{ %sfloat4 r = t * u; %sreturn r; }' % (read, used))


# name: reads, uses, what the order of the reads must be in the new program
# (kept: as in the source, where the offsets grow)
ROWS = {
    # used as read: few values live with the reads in their order
    'in order': (26, [(i, i) for i in range(26)], 'kept'),
    'neighbours': (26, [(i, (i + 1) % 26) for i in range(26)], 'kept'),
    'a few apart': (24, [(i, i + 3) for i in range(21)], 'kept'),
    # used in another order: any order of the reads would give 2 registers, but
    # that is less than 15 percent better than what the kept order reaches
    'scattered': (24, [(i * 7 % 24, i * 7 % 24) for i in range(24)], 'kept'),
    # used from both ends: with the reads in order nothing is gained, any other
    # order is clearly better
    'both ends': (26, [(i, 25 - i) for i in range(13)], 'free'),
}


def build(compiler, work, text, few):
    src, out = work / 's.cg', work / 's.bin'
    src.write_text(text, encoding='utf-8')
    out.unlink(missing_ok=True)
    env = {k: v for k, v in os.environ.items() if not k.startswith('RSX_')}
    if not few:
        env['RSX_FP_FEW_LIVE'] = '0'
    p = subprocess.run([compiler, '-p', 'sce_fp_rsx', '--emit-container', str(out), str(src)],
                       capture_output=True, text=True, timeout=120, env=env)
    assert p.returncode == 0, p.stderr[-400:]
    return out.read_bytes()


def program(blob):
    return list(F.instructions(F.ucode_words(blob)))


def counts(blob):
    return len(program(blob)), blob[struct.unpack_from('>I', blob, 20)[0] + 18]


def estimate(count):
    instructions, registers = count
    return instructions * max(1000, 21640 // (384 // max(registers, 2)))


def texture(unit, s, t):
    """another colour at every point"""
    return [unit + s * 0.75 - t, s * s * 0.5 - 0.25, t * 0.5 + s, 0.75 - s]


def colours(blob):
    return [fp_eval.evaluate(blob, {'TEX0': t, 'TEX1': u}, texture=texture) for t, u in INPUTS]


def read_order(blob):
    """the first offset of each texture read, in program order: the constant its coordinate was made with"""
    last, order = {}, []
    for words, const in program(blob):
        op, target = (words[0] >> 24) & 0x3F, (words[0] >> 1) & 0x3F
        if op == 0x17:
            assert words[1] & 3 == F.TEMP, 'a read whose coordinate is no temp'
            order.append(last[(words[1] >> 2) & 0x3F])
        elif const is not None:
            last[target] = struct.unpack('>f', struct.pack('>I', const[0]))[0]
    return order


def main():
    compiler, failed = str(Path(sys.argv[1]).resolve()), 0

    def check(name, ok, what):
        nonlocal failed
        failed += not ok
        print('%s: %s: %s' % ('PASS' if ok else 'FAIL', name, what))

    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        for name, (n, uses, order) in ROWS.items():
            text = taps(n, uses)
            old, new = build(compiler, work, text, False), build(compiler, work, text, True)
            a, b = counts(old), counts(new)
            check(name, a[1] > 17 and b[1] < a[1] and estimate(b) * 105 <= estimate(a) * 100,
                  '%d instructions in %d registers, %d in %d with the step' % (*a, *b))
            check(name, colours(old) == colours(new), 'the same colours')
            check(name, new == build(compiler, work, text, True), 'the same bytes again')
            before, after = read_order(old), read_order(new)
            check(name, len(after) == len(before) and sorted(after) == sorted(before), '%d reads' % len(after))
            check(name, (after == sorted(after)) == (order == 'kept'), 'the order of the reads is %s' % order)
        text = taps(8, [(i, 7 - i) for i in range(4)])
        old = build(compiler, work, text, False)
        check('small', counts(old)[1] <= 17 and old == build(compiler, work, text, True),
              'unchanged with %d registers' % counts(old)[1])
        # 30 comparison results: moving them to half registers already saves what
        # another order of the reads would, so the reads stay as they are.
        text = taps(4, []).replace('return r;', ''.join(
            ['float4 p%d = (float4)(t > %d * .0625); ' % (i, i) for i in range(30)] +
            ['r = r * 0.5 + p%d * u; ' % i for i in range(30)] +
            ['r = r * a0.wzyx + a3; r = r * a1.wzyx + a2; '] +
            ['r = r * 0.5 + p%d * u.yzwx; ' % ((7 * j + 3) % 30) for j in range(30)] + ['return r;']))
        old, new = build(compiler, work, text, False), build(compiler, work, text, True)
        a, b = counts(old), counts(new)
        check('comparisons', read_order(old) == read_order(new) and len(read_order(new)) == 4,
              'the order of the reads stays')
        check('comparisons', estimate(b) <= estimate(a) and colours(old) == colours(new),
              '%d instructions in %d registers, %d in %d with the step, the same colours' % (*a, *b))
    print('fp-few-live-order: %s' % ('FAIL (%d)' % failed if failed else 'PASS'))
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
