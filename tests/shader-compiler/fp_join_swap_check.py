"""Two equal operations on one lane each join in more cases (joinRound in
nv40_fp_reassign.cpp).

The copy step joins `MUL R1.x, a, R2; MUL R1.y, a, R2` into one MUL.  Two
things are new, and each row says in its name which of them it needs:

  (exchange)           the operands of the second are the other way round;
                       for MUL, ADD, MAD, SEQ and SNE.  RSX_FP_JOIN_SWAP=0
                       leaves it out.
  (move)               both write the same lane of a register one after the
                       other, as two copies of an input do; the later one
                       takes a free lane.  RSX_FP_JOIN_MOVE=0 leaves it out.
  (exchange and move)  neither alone joins the pair.
  (stays apart)        the same bytes with every setting; each of these
                       stands beside a pair that differs from it in one thing
                       only and does join.

Every program is built with both off, each alone and both (the default).  A
row names how many instructions the pair saves; with a part it does not need
left out the program is the same, with a part it needs left out it is longer.
Values are the same in every build, and no build needs more registers than
the one with both off.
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

X, M, XM, APART = 'exchange', 'move', 'exchange and move', 'stays apart'
# name: (the two operations, what the pair needs, instructions saved)
CASES = {
    'product': ('float p=a.x*c.x;float q=c.y*a.y;', X, 1),
    'sum': ('float p=a.x+c.x;float q=c.y+a.y;', X, 1),
    # The factors are results, so nothing is copied.
    'product and sum of results': ('float4 d=a*a;float p=c.x*d.x+c.z;float q=d.y*c.y+c.w;', X, 1),
    'equal': ('float p=(float)(a.x==c.x);float q=(float)(c.y==a.y);', X, 1),
    'not equal': ('float p=(float)(a.x!=c.x);float q=(float)(c.y!=a.y);', X, 1),
    # The sign and the absolute value go with their operand.
    'product, the input negated in both': ('float p=-a.x*c.x;float q=c.y*-a.y;', X, 1),
    'product, the absolute value of the input in both': ('float p=abs(a.x)*c.x;float q=c.y*abs(a.y);', X, 1),
    # The second input is read through two copies in one lane: the copies
    # join, then the products.
    'product of two inputs': ('float p=a.x*b.x;float q=a.y*b.y;', M, 2),
    # A MAD copies the input: two copies in one lane, and the factors the
    # other way round.
    'product and sum': ('float p=a.x*c.x+c.z;float q=c.y*a.y+c.w;', XM, 2),
    'product, the input negated in one': ('float p=-a.x*c.x;float q=c.y*a.y;', APART, 0),
    'product, the absolute value of the input in one': ('float p=abs(a.x)*c.x;float q=c.y*a.y;', APART, 0),
    # a - c and c - a: the sign is on another operand in each.
    'difference': ('float p=a.x-c.x;float q=c.y-a.y;', APART, 0),
    # With a NaN on one side the result of MAX and MIN can depend on the order.
    'largest': ('float p=max(a.x,c.x);float q=max(c.y,a.y);', APART, 0),
    'smallest': ('float p=min(a.x,c.x);float q=min(c.y,a.y);', APART, 0),
    # Not either way round: a < c is not c < a.
    'less': ('float p=(float)(a.x<c.x);float q=(float)(c.y<a.y);', APART, 0),
    'product, other registers': ('float p=a.x*c.x;float q=c.y*c.w;', APART, 0),
}

INPUTS = small.INPUTS + [
    {'TEX0': [3, -2, .5, -.25], 'TEX1': [-4, .125, 2, 8]},
    {'TEX0': [-.75, .75, -3, 5], 'TEX1': [.75, -.75, .0625, -1]},
    {'TEX0': [0, 0, 1, -1], 'TEX1': [1, 1, 1, 1]},
]


def build(compiler, text, swap, move):
    env = dict(os.environ)
    # The step that joins equal operations before the program is finished
    # (fp_join_lanes_check.py) would join these pairs first.
    env['RSX_FP_JOIN_LANES'] = '0'
    for name, value in (('RSX_FP_JOIN_SWAP', swap), ('RSX_FP_JOIN_MOVE', move)):
        env.pop(name, None)
        if value is not None:
            env[name] = value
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
    for name, (pair, needs, saved) in CASES.items():
        text = HEAD + pair + TAIL
        row = '%s (%s)' % (name, needs)
        off = build(compiler, text, '0', '0')
        swap, move = build(compiler, text, None, '0'), build(compiler, text, '0', None)
        on = build(compiler, text, None, None)
        good = small.values(off, INPUTS)
        if any(isinstance(v, str) for v in good):
            bad.append('%s: not evaluated with both off: %s' % (row, good))
        for what, blob in (('the exchange alone', swap), ('the move alone', move), ('both', on)):
            if small.values(blob, INPUTS) != good:
                bad.append('%s: other values with %s' % (row, what))
            if small.registers(blob) > small.registers(off):
                bad.append('%s: %d registers with %s, %d with both off' % (row, small.registers(blob), what, small.registers(off)))
        if build(compiler, text, '1', '1') != on:
            bad.append('%s: the settings 1 are not the default' % row)
        n = {'off': length(off), 'swap': length(swap), 'move': length(move), 'on': length(on)}
        if needs == APART:
            if not off == swap == move == on:
                bad.append('%s: not the same bytes: %s' % (row, n))
        else:
            joined += n['on'] == n['off'] - saved
            if n['on'] != n['off'] - saved:
                bad.append('%s: %d instructions, %d with both off, expected %d fewer' % (row, n['on'], n['off'], saved))
            # A part it does not need changes nothing; without a part it needs
            # the program is longer.
            if needs == X and (swap != on or move != off):
                bad.append('%s: the move changes it: %s' % (row, n))
            if needs == M and (move != on or swap != off):
                bad.append('%s: the exchange changes it: %s' % (row, n))
            if needs == XM and not (n['swap'] > n['on'] and n['move'] > n['on']):
                bad.append('%s: one of the two is enough: %s' % (row, n))
        print('%s: %d instructions in %d registers; both off %d in %d, exchange alone %d, move alone %d'
              % (row, n['on'], small.registers(on), n['off'], small.registers(off), n['swap'], n['move']))
    for line in bad:
        print('FAIL:', line)
    print('fp-join-swap: %d programs, %d joined, %d failures' % (len(CASES), joined, len(bad)))
    return 1 if bad else 0


if __name__ == '__main__':
    raise SystemExit(main())
