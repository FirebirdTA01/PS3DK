"""Two equal operations on one lane each become one instruction on two lanes.

Every pair is built with the step (the default) and without it
(RSX_FP_JOIN_LANES=0), and once with its report (=2).  The copy step of the
finished program joins such a pair too when both results lie in one register,
after an exchange of operands or a move to a free lane if need be
(fp_join_swap_check.py).  So the pairs that show this step are those whose
results get different registers: in the frame EARLY the first result is read
for the last time while the second still lives.  There are five kinds:

  joins     a shorter program with the same values and no more registers, and
            shorter by more than the copies of an input.  Without the step
            such a row fails.
  may       no demand but the same values and no longer program.
  already   the copy step joins the pair on the finished program without this
            step.  Same bytes both ways, and the operation is there once on
            two lanes and never on one.
  apart     the pair must not join.  Same bytes both ways, and the report is
            empty: no pair was found, nothing was tried.  A pair that stays
            apart only because its trial was no shorter does not pass.  Each
            stands beside a pair in the same frame that differs from it in one
            thing and joins by this step alone.
  worse     the step joins the pair, the program with it is no shorter or
            needs more registers, and it is not taken: same bytes, and the
            report names the two forms.
"""
import contextlib
import io
import os
import re
import subprocess
import sys
import tempfile

import fp_eval as E
import fp_small_half_check as small

HEAD = 'float4 main(float4 a:TEXCOORD0,float4 b:TEXCOORD1):COLOR{'
# Both results are read several times and by more work, so neither is written
# straight into the colour.
TAIL = 'float4 r=float4(p,q,q,p)*a+b*p;r=r*b+a*q;return r;}'

JOINS, MAY, APART, WORSE = 'joins', 'may', 'apart', 'worse'


def already(op):
    return ('already', op)


C = 'float4 c=a+a;'
U = 'float2 u=a.xy*a.zw;float2 v=a.xy+a.zw;'
# The first result is read for the last time here, the second lives on, so the
# two get different registers and the copy step cannot join them.
EARLY = 'float4 k=b*p;q=q*k.w+k.x;p=k.y;'
# name: (the two operations, the kind)
CASES = {
    # Joined by this step alone.
    'product': (C + 'float p=a.x*c.x;float q=a.y*c.y;' + EARLY, JOINS),
    'product, factors the other way round': (C + 'float p=a.x*c.x;float q=c.y*a.y;' + EARLY, JOINS),
    'sum': (C + 'float p=a.x+c.x;float q=a.y+c.y;' + EARLY, JOINS),
    'sum, operands the other way round': (C + 'float p=a.x+c.x;float q=c.y+a.y;' + EARLY, JOINS),
    'largest': (C + 'float p=max(a.x,c.x);float q=max(a.y,c.y);' + EARLY, JOINS),
    'smallest': (C + 'float p=min(a.x,c.x);float q=min(a.y,c.y);' + EARLY, JOINS),
    'comparison': (C + 'float p=(float)(a.x<c.x);float q=(float)(a.y<c.y);' + EARLY, JOINS),
    'largest of two results': (U + 'float p=max(u.x,v.x);float q=max(u.y,v.y);' + EARLY, JOINS),
    'half': (C + 'half p=(half)a.x*(half)c.x;half q=(half)a.y*(half)c.y;' + EARLY, JOINS),
    'half, two inputs': ('half p=(half)a.x*(half)b.x;half q=(half)a.y*(half)b.y;', JOINS),
    # Two pairs, and the two sums of their results join after them.
    'four products and their sums':
        (C + 'float p=a.x*c.x;float q=a.y*c.y;float s=a.z*c.z;float t=a.w*c.w;p=p+s;q=q+t;', JOINS),
    # The copy step reaches the same length with a move.
    'product and sum': (C + 'float p=a.x*c.x+c.z;float q=a.y*c.y+c.w;' + EARLY, MAY),

    # Both results in one register: the copy step joins them without this step.
    'product of two inputs': ('float p=a.x*b.x;float q=a.y*b.y;', already(E.MUL)),
    'product of two inputs, factors the other way round': ('float p=a.x*b.x;float q=b.y*a.y;', MAY),
    'product of one input': ('float p=a.x*a.z;float q=a.y*a.w;', already(E.MUL)),
    'product of an input and a result': (C + 'float p=a.x*c.x;float q=a.y*c.y;', already(E.MUL)),
    'product of an input and a result, factors the other way round':
        (C + 'float p=a.x*c.x;float q=c.y*a.y;', already(E.MUL)),
    'largest of two inputs': ('float p=max(a.x,b.x);float q=max(a.y,b.y);', already(E.MAX)),
    'smallest of two inputs': ('float p=min(a.x,b.x);float q=min(a.y,b.y);', already(E.MIN)),
    'largest of two results, one register': (U + 'float p=max(u.x,v.x);float q=max(u.y,v.y);', already(E.MAX)),
    'smallest of two results, one register': (U + 'float p=min(u.x,v.x);float q=min(u.y,v.y);', already(E.MIN)),
    # Copies: the same operation, MOV, on one lane each of one input.
    'two inputs saturated': ('float p=saturate(a.x);float q=saturate(a.y);', already(E.MOV)),
    'sum of two inputs': ('float p=a.x+b.x;float q=a.y+b.y;', already(E.ADD)),
    'comparison of two inputs': ('float p=(float)(a.x<b.x);float q=(float)(a.y<b.y);', MAY),
    'product and sum of two inputs': ('float p=a.x*b.x+a.z;float q=a.y*b.y+a.w;', already(E.MAD)),

    # Apart, each beside 'product', 'largest', 'comparison' or 'largest of two
    # results' above.  A sign belongs to the whole source, not to one lane of it.
    'one factor negated': (C + 'float p=-a.x*c.x;float q=a.y*c.y;' + EARLY, APART),
    'one factor as absolute value': (C + 'float p=abs(a.x)*c.x;float q=a.y*c.y;' + EARLY, APART),
    # With a NaN on one side the result of MAX and MIN can depend on the order,
    # and a < c is not c < a.
    'largest, operands the other way round': (C + 'float p=max(a.x,c.x);float q=max(c.y,a.y);' + EARLY, APART),
    'smallest, operands the other way round': (C + 'float p=min(a.x,c.x);float q=min(c.y,a.y);' + EARLY, APART),
    'largest of two results, operands the other way round':
        (U + 'float p=max(u.x,v.x);float q=max(v.y,u.y);' + EARLY, APART),
    'comparison, operands the other way round':
        (C + 'float p=(float)(a.x<c.x);float q=(float)(c.y<a.y);' + EARLY, APART),
    # The same registers as in the first, on other lanes and the other way round:
    # it joins, and the row behind it differs from it in one register only.
    'product, factors from other lanes': (C + 'float p=a.x*c.x;float q=c.y*a.w;' + EARLY, JOINS),
    'factors from other registers': (C + 'float p=a.x*c.x;float q=c.y*c.w;' + EARLY, APART),
    'different operations': (C + 'float p=a.x*c.x;float q=a.y+c.y;' + EARLY, APART),
    # Stays apart by its registers before the order is asked; the order tests
    # of the step are proved on lists made by hand (fp_join_lanes_unit_test.cpp).
    'the second reads the first': (C + 'float p=a.x*c.x;float q=p*c.y;' + EARLY, APART),

    # When the step runs, the saturate and the cast to half are still copies of
    # their own behind a plain MUL.  The step joins the two plain MULs, and the
    # copy can no longer be folded into the instruction that computes its value.
    'one result saturated: the trial is not taken': ('float p=saturate(a.x*a.z);float q=a.y*a.w;', WORSE),
    'one result in a half register: the trial is not taken': ('half p=(half)(a.x*a.z);float q=a.y*a.w;', WORSE),
    'one result saturated, the first read early: the trial is not taken':
        (C + 'float p=saturate(a.x*c.x);float q=a.y*c.y;' + EARLY, WORSE),
}

REGISTERS_FIRST = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'tools', 'rsx-cg-compiler',
                               'tests', 'shaders', 'test_02_add.fcg')
VERTEX = ('void main(float4 p:POSITION,float4 c:TEXCOORD0,uniform float4x4 m,out float4 o:POSITION,'
          'out float4 t:TEXCOORD0){float x=p.x*c.x;float y=p.y*c.y;o=mul(m,p);t=float4(x,y,y*c.z,x*c.w);}')

INPUTS = small.INPUTS + [
    {'TEX0': [3, -2, .5, -.25], 'TEX1': [-4, .125, 2, 8]},
    {'TEX0': [-.75, .75, -3, 5], 'TEX1': [.75, -.75, .0625, -1]},
]


def build(compiler, text, join, profile='sce_fp_rsx', report=None):
    env = dict(os.environ)
    env.pop('RSX_FP_JOIN_LANES', None)
    if join is not None:
        env['RSX_FP_JOIN_LANES'] = join
    with tempfile.TemporaryDirectory(prefix='fp-join-lanes-') as folder:
        source, out = os.path.join(folder, 'p.cg'), os.path.join(folder, 'p.o')
        with open(source, 'w') as f:
            f.write(text)
        done = subprocess.run([compiler, '-p', profile, '--emit-container', out, source], text=True,
                              capture_output=True, timeout=60, env=env)
        if done.returncode or not os.path.exists(out):
            raise SystemExit('not built: ' + done.stderr[-400:])
        if report is not None:
            report.extend(line for line in done.stderr.splitlines() if line.startswith('join-lanes'))
        with open(out, 'rb') as f:
            return f.read()


def lanes(blob, op):
    """How many lanes each instruction of this operation writes."""
    return sorted(bin((w[0] >> 9) & 15).count('1') for w, _ in E.instructions(E.ucode_words(blob))
                  if (w[0] >> 24) & 63 == op)


def length(blob):
    return len(list(E.instructions(E.ucode_words(blob))))


def work(blob):
    """The operations of the program other than MOV, sorted."""
    return sorted(op for op in ((w[0] >> 24) & 63 for w, _ in E.instructions(E.ucode_words(blob))) if op != E.MOV)


def main():
    compiler = sys.argv[1]
    with contextlib.redirect_stdout(io.StringIO()):
        assert E.self_test()
    bad, joined = [], 0
    for name, (pair, kind) in CASES.items():
        text = HEAD + pair + TAIL
        report = []
        off, on, told = build(compiler, text, '0'), build(compiler, text, None), build(compiler, text, '2', report=report)
        good, now = small.values(off, INPUTS), small.values(on, INPUTS)
        counts = '%d instructions, %d without the step' % (length(on), length(off))
        if any(isinstance(v, str) for v in good):
            bad.append('%s: not evaluated without the step: %s' % (name, good))
        if now != good:
            bad.append('%s: other values: %s, not %s' % (name, now, good))
        if build(compiler, text, '1') != on or told != on:
            bad.append('%s: the settings 1 and 2 do not give the default program' % name)
        if small.registers(on) > small.registers(off):
            bad.append('%s: %d registers, %d without the step' % (name, small.registers(on), small.registers(off)))
        if kind == JOINS:
            joined += length(on) < length(off)
            if not length(on) < length(off):
                bad.append('%s: %s' % (name, counts))
            # Shorter by the copies of an input alone is not the pair joined.
            elif len(work(on)) >= len(work(off)):
                bad.append('%s: shorter, but with the same operations: %s' % (name, work(on)))
        elif kind == MAY:
            if length(on) > length(off):
                bad.append('%s: %s' % (name, counts))
        elif on != off:
            bad.append('%s: other bytes with the step, %s' % (name, counts))
        elif kind == APART:
            if report:
                bad.append('%s: a pair was found and tried: %s' % (name, report[0]))
        elif kind != WORSE:
            # The rest of the program writes four lanes with this operation.
            if [n for n in lanes(on, kind[1]) if n < 4] != [2]:
                bad.append('%s: not one instruction on two lanes: lanes written %s' % (name, lanes(on, kind[1])))
        else:
            # The trial at distance 48 was thrown away, and by its own counts
            # rightly: no shorter, or with more registers.
            found = [re.fullmatch(r'join-lanes: distance 48, thrown away: (\d+) instructions in (\d+) registers, '
                                  r'without (\d+) in (\d+)', line) for line in report]
            found = [tuple(map(int, m.groups())) for m in found if m]
            if len(found) != 1:
                bad.append('%s: not one trial at distance 48 that was thrown away: %s' % (name, report[:2]))
            elif found[0][0] < found[0][2] and found[0][1] <= found[0][3]:
                bad.append('%s: a trial that is shorter with no more registers was thrown away: %s' % (name, found[0]))
            if any(', taken' in line for line in report):
                bad.append('%s: a trial was taken: %s' % (name, report))
        print('%s (%s): %d instructions in %d registers, without the step %d in %d'
              % (name, kind if isinstance(kind, str) else kind[0], length(on), small.registers(on),
                 length(off), small.registers(off)))
    if build(compiler, VERTEX, '0', 'sce_vp_rsx') != build(compiler, VERTEX, None, 'sce_vp_rsx'):
        bad.append('vertex program: the step changed it')
    # The step beside the moves of the copy step: a join never costs a register
    # that the moves alone save.  With its loads of 0 kept this shader has 14
    # instructions in 3 registers, 12 in 2 with the moves alone, and 11 in 3
    # joined; it is written out in 2.
    with open(REGISTERS_FIRST) as f:
        text = f.read()
    kept = os.environ.get('RSX_FP_ZERO_LOADS')
    os.environ['RSX_FP_ZERO_LOADS'] = '0'
    try:
        off, on = build(compiler, text, '0'), build(compiler, text, None)
        report = []
        build(compiler, text, '2', report=report)
    finally:
        if kept is None:
            del os.environ['RSX_FP_ZERO_LOADS']
        else:
            os.environ['RSX_FP_ZERO_LOADS'] = kept
    # The trade is there: the joined form that was taken on the way is shorter
    # than the program with the moves alone and needs more registers.  It is
    # not written out: the program is the one without the step, byte for byte.
    trials = [re.fullmatch(r'join-lanes: distance \d+, taken: (\d+) instructions in (\d+) registers, without \d+ in \d+', line)
              for line in report]
    trials = [tuple(map(int, m.groups())) for m in trials if m]
    if not any(n < length(off) and r > small.registers(off) for n, r in trials):
        bad.append('test_02_add.fcg, loads of 0 kept: no joined form that is shorter and needs more registers than '
                   '%d in %d was taken, the case is gone: %s' % (length(off), small.registers(off), report[:1]))
    if on != off:
        bad.append('test_02_add.fcg, loads of 0 kept: %d instructions in %d registers, %d in %d without the step: '
                   'not the same program' % (length(on), small.registers(on), length(off), small.registers(off)))
    print('test_02_add.fcg, loads of 0 kept: %d instructions in %d registers, without the step %d in %d'
          % (length(on), small.registers(on), length(off), small.registers(off)))
    for line in bad:
        print('FAIL:', line)
    print('fp-join-lanes: %d programs, %d joined, %d failures' % (len(CASES) + 2, joined, len(bad)))
    return 1 if bad else 0


if __name__ == '__main__':
    raise SystemExit(main())
