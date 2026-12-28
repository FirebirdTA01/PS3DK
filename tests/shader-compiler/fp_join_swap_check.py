"""Two equal operations on one lane each join when their operands are the other
way round.

The copy step joins `MUL R1.x, a, R2; MUL R1.y, a, R2` into one MUL (joinRound
in nv40_fp_reassign.cpp).  With the factors of the second exchanged it did not;
now it does, for MUL, ADD, MAD, SEQ and SNE.  Every pair is built with the
exchange (the default) and without it (RSX_FP_JOIN_SWAP=0).  A pair that joins
gives a program one instruction shorter with the same values and no more
registers.  A pair that must stay apart gives the same bytes both ways; each of
those stands beside a pair that differs from it in one thing only and does join.

No pair reads two inputs: the second input would be read through a copy, and
the copies are another matter.  The operands are the input a and the result c.
"""
import contextlib
import io
import os
import subprocess
import sys
import tempfile

import fp_eval as E
import fp_small_half_check as small

HEAD = 'float4 main(float4 a:TEXCOORD0,float4 b:TEXCOORD1):COLOR{float4 c=a+a;'
# Both results are read several times and by more work, so neither is written
# straight into the colour.
TAIL = 'float4 r=float4(p,q,q,p)*a+b*p;r=r*b+a*q;return r;}'

# name: (the two operations, do they join)
CASES = {
    'product': ('float p=a.x*c.x;float q=c.y*a.y;', True),
    'sum': ('float p=a.x+c.x;float q=c.y+a.y;', True),
    'product and sum': ('float p=a.x*c.x+c.z;float q=c.y*a.y+c.w;', True),
    'equal': ('float p=(float)(a.x==c.x);float q=(float)(c.y==a.y);', True),
    'not equal': ('float p=(float)(a.x!=c.x);float q=(float)(c.y!=a.y);', True),
    # The sign and the absolute value go with their operand.
    'product, the input negated in both': ('float p=-a.x*c.x;float q=c.y*-a.y;', True),
    'product, the absolute value of the input in both': ('float p=abs(a.x)*c.x;float q=c.y*abs(a.y);', True),
    'product, the input negated in one': ('float p=-a.x*c.x;float q=c.y*a.y;', False),
    'product, the absolute value of the input in one': ('float p=abs(a.x)*c.x;float q=c.y*a.y;', False),
    # a - c and c - a: the sign is on another operand in each.
    'difference': ('float p=a.x-c.x;float q=c.y-a.y;', False),
    # With a NaN on one side the result of MAX and MIN can depend on the order.
    'largest': ('float p=max(a.x,c.x);float q=max(c.y,a.y);', False),
    'smallest': ('float p=min(a.x,c.x);float q=min(c.y,a.y);', False),
    # Not either way round: a < c is not c < a.
    'less': ('float p=(float)(a.x<c.x);float q=(float)(c.y<a.y);', False),
    'product, other registers': ('float p=a.x*c.x;float q=c.y*c.w;', False),
}

INPUTS = small.INPUTS + [
    {'TEX0': [3, -2, .5, -.25], 'TEX1': [-4, .125, 2, 8]},
    {'TEX0': [-.75, .75, -3, 5], 'TEX1': [.75, -.75, .0625, -1]},
    {'TEX0': [0, 0, 1, -1], 'TEX1': [1, 1, 1, 1]},
]


def build(compiler, text, swap):
    env = dict(os.environ)
    env.pop('RSX_FP_JOIN_SWAP', None)
    if swap is not None:
        env['RSX_FP_JOIN_SWAP'] = swap
    with tempfile.TemporaryDirectory(prefix='fp-join-swap-') as folder:
        source, out = os.path.join(folder, 'p.cg'), os.path.join(folder, 'p.o')
        with open(source, 'w') as f:
            f.write(text)
        done = subprocess.run([compiler, '-p', 'sce_fp_rsx', '--emit-container', out, source], text=True,
                              capture_output=True, timeout=60, env=env)
        if done.returncode or not os.path.exists(out):
            raise SystemExit('not built: ' + done.stderr[-400:])
        with open(out, 'rb') as f:
            return f.read()


def length(blob):
    return len(list(E.instructions(E.ucode_words(blob))))


def main():
    compiler = sys.argv[1]
    with contextlib.redirect_stdout(io.StringIO()):
        assert E.self_test()
    bad, joined = [], 0
    for name, (pair, joins) in CASES.items():
        text = HEAD + pair + TAIL
        off, on = build(compiler, text, '0'), build(compiler, text, None)
        good, now = small.values(off, INPUTS), small.values(on, INPUTS)
        if any(isinstance(v, str) for v in good):
            bad.append('%s: not evaluated without the exchange: %s' % (name, good))
        if now != good:
            bad.append('%s: other values: %s, not %s' % (name, now, good))
        if build(compiler, text, '1') != on:
            bad.append('%s: the setting 1 is not the default' % name)
        if joins:
            joined += length(on) == length(off) - 1
            if length(on) != length(off) - 1:
                bad.append('%s: %d instructions, %d without the exchange' % (name, length(on), length(off)))
            if small.registers(on) > small.registers(off):
                bad.append('%s: %d registers, %d without the exchange' % (name, small.registers(on), small.registers(off)))
        elif on != off:
            bad.append('%s: joined, %d instructions against %d' % (name, length(on), length(off)))
        print('%s: %d instructions in %d registers, without the exchange %d in %d'
              % (name, length(on), small.registers(on), length(off), small.registers(off)))
    for line in bad:
        print('FAIL:', line)
    print('fp-join-swap: %d programs, %d joined, %d failures' % (len(CASES), joined, len(bad)))
    return 1 if bad else 0


if __name__ == '__main__':
    raise SystemExit(main())
