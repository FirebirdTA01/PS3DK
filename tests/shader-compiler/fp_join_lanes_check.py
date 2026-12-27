"""Two equal operations on one lane each become one instruction on two lanes.

Every pair is built with the step (the default) and without it
(RSX_FP_JOIN_LANES=0).  A pair that may join gives a shorter program with the
same values and no more registers.  A pair that must stay apart gives the same
bytes both ways; each of those stands beside a pair that differs from it in one
thing only and does join, so a pair that stays apart for another reason shows.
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

# name: (the two operations, do they join)
CASES = {
    'product': ('float p=a.x*b.x;float q=a.y*b.y;', True),
    'product, factors the other way round': ('float p=a.x*b.x;float q=b.y*a.y;', True),
    'sum': ('float p=a.x+b.x;float q=a.y+b.y;', True),
    'product and sum': ('float p=a.x*b.x+a.z;float q=a.y*b.y+a.w;', True),
    'largest': ('float p=max(a.x,b.x);float q=max(a.y,b.y);', True),
    'smallest': ('float p=min(a.x,b.x);float q=min(a.y,b.y);', True),
    'comparison': ('float p=(float)(a.x<b.x);float q=(float)(a.y<b.y);', True),
    'half': ('half p=(half)a.x*(half)b.x;half q=(half)a.y*(half)b.y;', True),
    # With a NaN on one side the result of MAX and MIN can depend on the order.
    'largest, operands the other way round': ('float p=max(a.x,b.x);float q=max(b.y,a.y);', False),
    'smallest, operands the other way round': ('float p=min(a.x,b.x);float q=min(b.y,a.y);', False),
    # A sign belongs to the whole source, not to one lane of it.
    'one factor negated': ('float p=-a.x*b.x;float q=a.y*b.y;', False),
    'one factor as absolute value': ('float p=abs(a.x)*b.x;float q=a.y*b.y;', False),
    'the second reads the first': ('float p=a.x*b.x;float q=p*b.y;', False),
    'one result saturated': ('float p=saturate(a.x*b.x);float q=a.y*b.y;', False),
    'one result in a half register': ('half p=(half)(a.x*b.x);float q=a.y*b.y;', False),
    'factors from other registers': ('float p=a.x*b.x;float q=a.y*a.z;', False),
    'different operations': ('float p=a.x*b.x;float q=a.y+b.y;', False),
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
            if small.registers(on) > small.registers(off):
                bad.append('%s: %d registers, %d without the step' % (name, small.registers(on), small.registers(off)))
        elif on != off:
            bad.append('%s: joined, %d instructions against %d' % (name, length(on), length(off)))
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
