"""Operations that do nothing go from the default build when that is worth it.

The first build removes a limited number of them.  A second one without any is
taken when its estimated time is at least 4 percent lower, it saves more than one
instruction and it has more than 8 cycles for each texture read.  RSX_FP_SIMPLIFY_TRIAL=0 leaves the
second build out, --simplify-all takes it always.
"""
import contextlib
import io
import os
import subprocess
import sys
import tempfile

import fp_eval as E

HEAD = 'uniform sampler2D s;float4 main(float4 a:TEXCOORD0,float4 b:TEXCOORD1):COLOR{float4 r=a;'
WORK = ''.join('r=r*b.%s+a.%s;' % (x, y) for x, y in
               [('yzwx', 'zwxy'), ('zwxy', 'wxyz'), ('wxyz', 'yzwx'), ('xyzw', 'zwxy')] * 5)


def nothing(count):
    """Terms with a weight of 0, each with work of its own.  They go one a round."""
    return ''.join('r.x+=0.0*abs(r.y-b.%s*%d.0);' % ('xyzw'[i % 4], i + 2) for i in range(count))


READS = ''.join('r+=tex2D(s,a.xy*%d.0);' % (i + 2) for i in range(6))
# One instruction and one register less, 20 to 19: 6 percent by estimate, but a
# single instruction.
ONE = (''.join('float4 v%d=a*b.yzwx+%d.25;' % (i, i) for i in range(17)) + 'float4 w=v16*float4(1,1,1,1);' +
       ''.join('r=r*0.5+%s*a;' % ('w' if i == 16 else 'v%d' % i) for i in range(17)) +
       ''.join('r=r*0.5+v%d*b;' % ((i * 7 + 3) % 17) for i in range(17)))
# name: text, what the default build must be: 'short' as with --simplify-all, or 'first'
CASES = {
    'many of them': (WORK + nothing(24), 'short'),
    'none of them': (WORK, 'same'),
    'one instruction': (ONE, 'first'),
    'little work for each read': (READS + nothing(24), 'first'),
}
# The second build is refused here: with the operations gone, no instruction
# follows the hardware loop.  The first build must be kept, without a message.
REFUSED = 'for(int i=0;i<b.x;i++){r=r*b.yzwx+a.zwxy;}' + nothing(16)
INPUTS = [{'TEX0': [.5, .25, .75, 1.25], 'TEX1': [.125, .5, .25, 1]},
          {'TEX0': [0, 1.5, -.5, .0625], 'TEX1': [1, -.25, .5, .75]},
          {'TEX0': [-1, -1, 1, .3125], 'TEX1': [.5, 1, -1, .25]}]


def texture(unit, s, t):
    return [s * .5 - t, s + t * .25, t * .5, .75 - s]


def run(compiler, text, *options, **env):
    """The container, or None, what the compiler wrote to stderr, and its exit code."""
    with tempfile.TemporaryDirectory(prefix='fp-simplify-worth-') as folder:
        source, out = os.path.join(folder, 'p.cg'), os.path.join(folder, 'p.fpo')
        with open(source, 'w') as f:
            f.write(HEAD + text + 'return r;}')
        clean = {k: v for k, v in os.environ.items() if not k.startswith('RSX_')}
        done = subprocess.run([compiler, '-p', 'sce_fp_rsx', *options, '--emit-container', out, source], text=True,
                              capture_output=True, timeout=60, env=dict(clean, **env))
        if done.returncode or not os.path.exists(out):
            return None, done.stderr, done.returncode
        with open(out, 'rb') as f:
            return f.read(), done.stderr, done.returncode


def build(compiler, text, *options, **env):
    blob, message, _ = run(compiler, text, *options, **env)
    if blob is None:
        raise SystemExit('not built: ' + message[-400:])
    return blob


def length(blob):
    return len(list(E.instructions(E.ucode_words(blob))))


def colours(blob):
    return [E.evaluate(blob, i, texture=texture) for i in INPUTS]


def main():
    compiler, bad = sys.argv[1], []
    with contextlib.redirect_stdout(io.StringIO()):
        assert E.self_test()
    for name, (text, want) in CASES.items():
        default = build(compiler, text)
        first = build(compiler, text, RSX_FP_SIMPLIFY_TRIAL='0')
        short = build(compiler, text, '--simplify-all')
        print('%s: %d instructions, %d without the second build, %d with --simplify-all'
              % (name, length(default), length(first), length(short)))
        if want != 'same' and not length(short) < length(first):
            bad.append('%s: the case needs another shader, both builds have the same length' % name)
        if default != {'short': short, 'first': first, 'same': first}[want]:
            bad.append('%s: not the %s build' % (name, want))
        if not (colours(default) == colours(first) == colours(short)):
            bad.append('%s: other colours' % name)
        if build(compiler, text, '-O0') != build(compiler, text, '-O0', RSX_FP_SIMPLIFY_TRIAL='0'):
            bad.append('%s: -O0 is not left alone' % name)
    blob, message, _ = run(compiler, REFUSED)
    none, why, code = run(compiler, REFUSED, '--simplify-all')
    if none is not None or code != 1 or 'hardware loop' not in why:
        bad.append('refused second build: --simplify-all must refuse the hardware loop, exit 1, not %d: %s'
                   % (code, why[-200:]))
    if blob is None or blob != build(compiler, REFUSED, RSX_FP_SIMPLIFY_TRIAL='0'):
        bad.append('refused second build: the first one is not kept')
    if message:
        bad.append('refused second build: a message is printed: ' + message[-200:])
    for line in bad:
        print('FAIL:', line)
    print('fp-simplify-worth: %d programs, %d failures' % (len(CASES) + 1, len(bad)))
    return 1 if bad else 0


if __name__ == '__main__':
    raise SystemExit(main())
