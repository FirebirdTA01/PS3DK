"""Two equal operations on one lane each become one instruction on two lanes.

Every pair is built with the step (the default) and without it
(RSX_FP_JOIN_LANES=0), and once with its report (=2).  There are five kinds:

  joins     a shorter program with the same values and no more registers, and
            shorter by more than the copies of an input.
  may       no demand but the same values and no longer program.
  already   the copy step joins the pair on the finished program without this
            step (joinRound in nv40_fp_reassign.cpp: each operand in one
            register, the operands in the same order).  Same bytes both ways,
            and the operation is there once on two lanes and never on one.
  apart     the pair must not join.  Same bytes both ways, and the report is
            empty: no pair was found, nothing was tried.  A pair that stays
            apart only because its trial was no shorter does not pass.  Each
            stands beside a pair that differs from it in one thing and joins:
            `p=a.x*c.x, q=c.y*a.y`, which the copy step leaves alone because
            the operands are the other way round.
  worse     the step joins the pair, the program with it is no better, and it
            is not taken: same bytes, and the report names the two counts.

An instruction that reads two inputs reads the second through a copy of its own
(MOV R0.x of b.x), and two such copies of one input are themselves a pair that
joins.  So only pairs that join read a and b.  The others read a alone, a and
the result c, or the two results u and v.
"""
import contextlib
import io
import os
import subprocess
import sys
import tempfile

import fp_eval as E
import fp_small_half_check as small

HEAD = 'float4 main(float4 a:TEXCOORD0,float4 b:TEXCOORD1):COLOR{'
# Both results are read several times and by more work, so neither is written
# straight into the colour.
TAIL = 'float4 r=float4(p,q,q,p)*a+b*p;r=r*b+a*q;return r;}'

JOINS, MAY, APART = 'joins', 'may', 'apart'


def already(op):
    return ('already', op)


def worse(with_step, registers, without, registers_without):
    return ('worse', (with_step, registers, without, registers_without))


C = 'float4 c=a+a;'
U = 'float2 u=a.xy*a.zw;float2 v=a.xy+a.zw;'
# name: (the two operations, the kind)
CASES = {
    'product': ('float p=a.x*b.x;float q=a.y*b.y;', JOINS),
    'sum': ('float p=a.x+b.x;float q=a.y+b.y;', JOINS),
    'product and sum': ('float p=a.x*b.x+a.z;float q=a.y*b.y+a.w;', JOINS),
    'largest': ('float p=max(a.x,b.x);float q=max(a.y,b.y);', JOINS),
    'smallest': ('float p=min(a.x,b.x);float q=min(a.y,b.y);', JOINS),
    'comparison': ('float p=(float)(a.x<b.x);float q=(float)(a.y<b.y);', JOINS),
    'half': ('half p=(half)a.x*(half)b.x;half q=(half)a.y*(half)b.y;', JOINS),
    # The neighbour of every pair that must stay apart.
    'product of an input and a result, factors the other way round': (C + 'float p=a.x*c.x;float q=c.y*a.y;', JOINS),
    # Does not join so far, and loses nothing by it: each product keeps its
    # first input and reads the other through a copy (legalizeInputOperands), so
    # one reads a and a copy of b, the other b and a copy of a, and no operand
    # slot names one register for both.
    'product, factors the other way round': ('float p=a.x*b.x;float q=b.y*a.y;', MAY),

    'product of one input': ('float p=a.x*a.z;float q=a.y*a.w;', already(E.MUL)),
    'product of an input and a result': (C + 'float p=a.x*c.x;float q=a.y*c.y;', already(E.MUL)),
    'largest of two results': (U + 'float p=max(u.x,v.x);float q=max(u.y,v.y);', already(E.MAX)),
    'smallest of two results': (U + 'float p=min(u.x,v.x);float q=min(u.y,v.y);', already(E.MIN)),
    # Copies: the same operation, MOV, on one lane each of one input.
    'two inputs saturated': ('float p=saturate(a.x);float q=saturate(a.y);', already(E.MOV)),

    # A sign belongs to the whole source, not to one lane of it.
    'one factor negated': (C + 'float p=-a.x*c.x;float q=c.y*a.y;', APART),
    'one factor as absolute value': (C + 'float p=abs(a.x)*c.x;float q=c.y*a.y;', APART),
    'two inputs saturated, one negated': ('float p=saturate(a.x);float q=saturate(-a.y);', APART),
    # With a NaN on one side the result of MAX and MIN can depend on the order,
    # and a < c is not c < a.
    'largest, operands the other way round': (C + 'float p=max(a.x,c.x);float q=max(c.y,a.y);', APART),
    'smallest, operands the other way round': (C + 'float p=min(a.x,c.x);float q=min(c.y,a.y);', APART),
    'largest of two results, operands the other way round':
        (U + 'float p=max(u.x,v.x);float q=max(v.y,u.y);', APART),
    'comparison, operands the other way round': (C + 'float p=(float)(a.x<c.x);float q=(float)(c.y<a.y);', APART),
    'factors from other registers': (C + 'float p=a.x*c.x;float q=c.y*c.w;', APART),
    'different operations': (C + 'float p=a.x*c.x;float q=c.y+a.y;', APART),
    # Stays apart by its registers before the order is asked; the order tests
    # of the step are proved on lists made by hand (fp_join_lanes_unit_test.cpp).
    'the second reads the first': (C + 'float p=a.x*c.x;float q=c.y*p;', APART),

    # When the step runs, the saturate and the cast to half are still copies of
    # their own behind a plain MUL.  The step joins the two plain MULs, and the
    # copy can no longer be folded into the instruction that computes its value.
    'one result saturated: the trial is worse and is not taken':
        ('float p=saturate(a.x*a.z);float q=a.y*a.w;', worse(10, 4, 8, 3)),
    'one result in a half register: the trial is no shorter and is not taken':
        ('half p=(half)(a.x*a.z);float q=a.y*a.w;', worse(10, 4, 10, 4)),
}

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
        elif kind[0] == 'already':
            # The rest of the program writes four lanes with this operation.
            if [n for n in lanes(on, kind[1]) if n < 4] != [2]:
                bad.append('%s: not one instruction on two lanes: lanes written %s' % (name, lanes(on, kind[1])))
        else:
            line = 'join-lanes: distance 48, thrown away: %d instructions in %d registers, without %d in %d' % kind[1]
            if line not in report:
                bad.append('%s: no line "%s" in %s' % (name, line, report[:1]))
        print('%s (%s): %d instructions in %d registers, without the step %d in %d'
              % (name, kind if isinstance(kind, str) else kind[0], length(on), small.registers(on),
                 length(off), small.registers(off)))
    if build(compiler, VERTEX, '0', 'sce_vp_rsx') != build(compiler, VERTEX, None, 'sce_vp_rsx'):
        bad.append('vertex program: the step changed it')
    for line in bad:
        print('FAIL:', line)
    print('fp-join-lanes: %d programs, %d joined, %d failures' % (len(CASES) + 1, joined, len(bad)))
    return 1 if bad else 0


if __name__ == '__main__':
    raise SystemExit(main())
