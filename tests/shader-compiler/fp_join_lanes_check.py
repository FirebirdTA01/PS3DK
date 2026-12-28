"""Two equal operations on one lane each become one instruction on two lanes.

Every pair is built with the step (the default) and without it
(RSX_FP_JOIN_LANES=0).  A pair that may join gives a shorter program with the
same values and no more registers.  A pair that must stay apart gives the same
bytes both ways; each of those stands beside a pair that differs from it in one
thing only and does join, so a pair that stays apart for another reason shows.

An instruction that reads two inputs reads the second through a copy of its own
(MOV R0.x of b.x), and two such copies of one input are themselves a pair that
joins.  So a pair that must stay apart reads one input only, or its row would be
shorter by the copies.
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

# name: (the two operations, do they join; None: they may)
# A pair that needs two registers without a copy reads the input a and the
# result c, or the two results u and v.
CASES = {
    'product': ('float p=a.x*b.x;float q=a.y*b.y;', True),
    'product of one input': ('float p=a.x*a.z;float q=a.y*a.w;', True),
    'product of an input and a result': ('float4 c=a+a;float p=a.x*c.x;float q=a.y*c.y;', True),
    'product of an input and a result, factors the other way round':
        ('float4 c=a+a;float p=a.x*c.x;float q=c.y*a.y;', True),
    # Does not join so far, and loses nothing by it: each product keeps its
    # first input and reads the other through a copy (legalizeInputOperands), so
    # one reads a and a copy of b, the other b and a copy of a, and no operand
    # slot names one register for both.  The values must still be the same.
    'product, factors the other way round': ('float p=a.x*b.x;float q=b.y*a.y;', None),
    'sum': ('float p=a.x+b.x;float q=a.y+b.y;', True),
    'product and sum': ('float p=a.x*b.x+a.z;float q=a.y*b.y+a.w;', True),
    'largest': ('float p=max(a.x,b.x);float q=max(a.y,b.y);', True),
    'smallest': ('float p=min(a.x,b.x);float q=min(a.y,b.y);', True),
    'largest of two results': ('float2 u=a.xy*a.zw;float2 v=a.xy+a.zw;float p=max(u.x,v.x);float q=max(u.y,v.y);', True),
    'smallest of two results': ('float2 u=a.xy*a.zw;float2 v=a.xy+a.zw;float p=min(u.x,v.x);float q=min(u.y,v.y);', True),
    'comparison': ('float p=(float)(a.x<b.x);float q=(float)(a.y<b.y);', True),
    'half': ('half p=(half)a.x*(half)b.x;half q=(half)a.y*(half)b.y;', True),
    # Copies: the same operation, MOV, on one lane each of one input.
    'two inputs saturated': ('float p=saturate(a.x);float q=saturate(a.y);', True),
    # A sign belongs to the whole source, so these two copies stay apart.
    'two inputs saturated, one negated': ('float p=saturate(a.x);float q=saturate(-a.y);', False),
    # With a NaN on one side the result of MAX and MIN can depend on the order.
    # (Two lanes of one input in both operands would be no such pair: there
    # each operand names the same register either way, and the pair joins.)
    'largest, operands the other way round': ('float2 u=a.xy*a.zw;float2 v=a.xy+a.zw;float p=max(u.x,v.x);float q=max(v.y,u.y);', False),
    'smallest, operands the other way round': ('float2 u=a.xy*a.zw;float2 v=a.xy+a.zw;float p=min(u.x,v.x);float q=min(v.y,u.y);', False),
    # A sign belongs to the whole source, not to one lane of it.
    'one factor negated': ('float p=-a.x*a.z;float q=a.y*a.w;', False),
    'one factor as absolute value': ('float p=abs(a.x)*a.z;float q=a.y*a.w;', False),
    'the second reads the first': ('float p=a.x*a.z;float q=p*a.y;', False),
    'one result saturated': ('float p=saturate(a.x*a.z);float q=a.y*a.w;', False),
    'one result in a half register': ('half p=(half)(a.x*a.z);float q=a.y*a.w;', False),
    'factors from other registers': ('float4 c=a+a;float p=a.x*c.x;float q=a.y*a.w;', False),
    'different operations': ('float p=a.x*a.z;float q=a.y+a.w;', False),
}

VERTEX = ('void main(float4 p:POSITION,float4 c:TEXCOORD0,uniform float4x4 m,out float4 o:POSITION,'
          'out float4 t:TEXCOORD0){float x=p.x*c.x;float y=p.y*c.y;o=mul(m,p);t=float4(x,y,y*c.z,x*c.w);}')

INPUTS = small.INPUTS + [
    {'TEX0': [3, -2, .5, -.25], 'TEX1': [-4, .125, 2, 8]},
    {'TEX0': [-.75, .75, -3, 5], 'TEX1': [.75, -.75, .0625, -1]},
]


def build(compiler, text, join, profile='sce_fp_rsx'):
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
        with open(out, 'rb') as f:
            return f.read()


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
    for name, (pair, joins) in CASES.items():
        text = HEAD + pair + TAIL
        off, on = build(compiler, text, '0'), build(compiler, text, None)
        good, now = small.values(off, INPUTS), small.values(on, INPUTS)
        if any(isinstance(v, str) for v in good):
            bad.append('%s: not evaluated without the step: %s' % (name, good))
        if now != good:
            bad.append('%s: other values: %s, not %s' % (name, now, good))
        if build(compiler, text, '1') != on:
            bad.append('%s: the setting 1 is not the default' % name)
        if joins:
            joined += length(on) < length(off)
            if not length(on) < length(off):
                bad.append('%s: %d instructions, %d without the step' % (name, length(on), length(off)))
            # Shorter by the copies of an input alone is not the pair joined.
            elif len(work(on)) >= len(work(off)):
                bad.append('%s: shorter, but with the same operations: %s' % (name, work(on)))
        elif joins is None:
            if length(on) > length(off):
                bad.append('%s: %d instructions, %d without the step' % (name, length(on), length(off)))
        elif on != off:
            bad.append('%s: joined, %d instructions against %d' % (name, length(on), length(off)))
        if small.registers(on) > small.registers(off):
            bad.append('%s: %d registers, %d without the step' % (name, small.registers(on), small.registers(off)))
        print('%s: %d instructions in %d registers, without the step %d in %d'
              % (name, length(on), small.registers(on), length(off), small.registers(off)))
    if build(compiler, VERTEX, '0', 'sce_vp_rsx') != build(compiler, VERTEX, None, 'sce_vp_rsx'):
        bad.append('vertex program: the step changed it')
    for line in bad:
        print('FAIL:', line)
    print('fp-join-lanes: %d programs, %d joined, %d failures' % (len(CASES) + 1, joined, len(bad)))
    return 1 if bad else 0


if __name__ == '__main__':
    raise SystemExit(main())
