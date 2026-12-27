#!/usr/bin/env python3
"""fp_if_block_check.py COMPILER : real IF blocks in fragment programs (RSX_FP_IF).

Every program is built without blocks, with blocks where they pay (1) and with
every allowed block (2), and must give the same values on inputs that take each
arm.  The number of blocks, the fences and the arm in which each
texture read and each discard stands are checked too, and faults planted in the finished programs must show.
A further build takes every result of the register step, which follows an IF."""
import os
import random
import struct
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.dont_write_bytecode = True
import fp_eval as E

M, N = 'r=r*b.yzwx+a;', 'r=r*a.yzwx+b;'      # two operations each
EXACT = 'r=min(max(r.yzwx,a),b.wxyz);'       # two more, with results a half can hold
HEAD = 'uniform sampler2D s;uniform float u;%s'
MAIN = 'float4 main(float4 a:TEXCOORD0,float4 b:TEXCOORD1):COLOR{float4 r=b,q=a;'
MORE, END = 'r=r*a+b;return r;}', 'return r;}'
READ = 'tex2D(s,b.zw)'
# name: (body, blocks with 1, blocks with 2)
BODIES = {
    'below the limit': ('if(a.x>0){' + M * 19 + '}', 0, 1),
    'one arm': ('if(a.x>0){' + M * 24 + '}', 1, 1),
    'only an else': ('if(a.x>0){}else{' + M * 24 + '}', 1, 1),
    'both arms': ('if(a.x>0){' + M * 12 + '}else{' + N * 14 + '}', 1, 1),
    'nested': ('if(a.x>0){' + M * 24 + 'if(b.y>0){' + N * 24 + '}}', 2, 2),
    'nested, both arms': ('if(a.x>0){if(b.y>0){' + N * 24 + '}else{' + M * 24 + '}' + M * 2 + '}else{' + N * 22 + '}', 2, 2),
    'two results': ('if(a.x>0){' + M * 22 + 'q=r.wzyx*2;}r+=q;', 1, 1),
    'results that swap': ('float4 p=b;if(a.x>0){' + M * 22 + 'float4 t=q;q=p*r;p=t+r;}r+=q-p*2;', 1, 1),
    'two blocks': ('if(a.x>0){' + M * 22 + '}q=r+1;if(b.y>0){' + N * 22 + '}r+=q;', 2, 2),
    'one condition twice': ('if(a.x>0){' + M * 22 + '}q=q*r;if(a.x>0){' + N * 22 + '}r+=q;', 2, 2),
    'component writes': ('if(a.x>0){' + M * 21 + 'r.x=a.y;q.z=r.y;}r.y+=q.z;', 1, 1),
    'half': ('half4 h=a;if(a.x>0){' + 'h=h*(half4)b.yzwx+(half4)a;' * 24 + '}r=h;', 1, 1),
    # a select does not round a half in a full register, nor may the block
    'half in a full register': ('bool c=a.x>0;half4 t=tex2D(s,b.zw),g=tex2D(s,a.zw);if(c){' + M * 22 + '}half4 h=c?t:g;r+=h;', 1, 1),
    # its own condition code keeps atan2, and what it reads, out of the arm
    'atan2 in an arm': ('if(a.x>0){' + M * 21 + 'r.x=atan2(r.y,b.x);}', 0, 1),
    'discard behind': ('if(a.x>0){' + M * 21 + '}if(b.y>0)discard;', 1, 1),
    'uniform condition': ('if(u>0){' + M * 22 + '}', 1, 1),
    'bool condition': ('bool k=a.x>0;if(!k){' + M * 22 + '}', 1, 1),
    'two conditions': ('if(a.x>0&&b.y>0){' + M * 22 + '}', 1, 1),
    'infinite in the other arm': ('if(a.x!=0){' + M * 20 + 'r/=a.x;}', 1, 1),
}
# name: (declarations, body, what stands where): `read` is outside every block,
# `read 1T` in the part of the first IF that runs when its condition holds
READS = {
    'read in front': ('', 'q=' + READ + ';if(a.x>0){' + M * 21 + 'r+=q;}', 'read, if'),
    'read inside': ('', 'if(a.x>0){q=' + READ + ';' + M * 21 + 'r+=q;}', 'if, read 1T'),
    'read under a negated condition': ('', 'if(!(a.x>0)){q=' + READ + ';' + M * 21 + 'r+=q;}', 'if, read 1T'),
    'read in the else': ('', 'if(a.x>0){}else{q=' + READ + ';' + M * 21 + 'r+=q;}', 'if, read 1F'),
    'read in the inner arm': ('', 'if(a.x>0){' + M * 21 + 'if(b.y>0){' + N * 21 + '}else{q=' + READ + ';' + N * 21 + 'r+=q;}}', 'if, if, read 1T 2F'),
    'read in each arm': ('', 'if(a.x>0){r+=tex2D(s,b.zw);' + M * 12 + '}else{r-=tex2D(s,b.xy);' + N * 12 + '}', 'if, read 1T, read 1F'),
    'read in a ?:': ('', 'if(a.x>0){' + M * 21 + '}r+=a.x>0?' + READ + ':q;', 'read, if'),
    'read, discard behind the block': ('', 'if(a.x>0){q=' + READ + ';' + M * 21 + 'r+=q;}if(b.y>.875)discard;', 'if, read 1T, kill'),
    'read, discard in between': ('', 'if(a.x>0)q=' + READ + ';if(b.y>.875)discard;if(a.x>0){' + M * 21 + 'r+=q;}', 'read, kill, if'),
    'read, then a discard, then a short block': ('', 'q=' + READ + ';if(max(b.y,a.y)>.5)discard;if(a.x>0){r+=q;' + 'r+=r.yzwx;' * 40 + '}', 'read, kill, if'),
    'discard, then a read': ('', 'if(max(b.y,a.y)>.5)discard;q=' + READ + ';if(a.x>0){r+=q;' + 'r+=r.yzwx;' * 40 + '}r+=q;', 'kill, read, if'),
    'derivative, then a discard': ('', 'q=ddx(b);if(max(b.y,a.y)>.5)discard;if(a.x>0){r+=q;' + 'r+=r.yzwx;' * 40 + '}', 'derivative, derivative, kill, if'),
    'read under a condition used before': ('', 'bool c=a.x>0;if(c)q+=a;r*=q;if(c){r+=tex2D(s,a.zw);' + M * 22 + '}', 'if, read 1T'),
    'derivative inside': ('', 'if(a.x>0){q=ddy(b);' + M * 21 + 'r+=q;}', 'if, derivative 1T, derivative 1T'),
    'read that can end the pixel': ('#pragma alphakill s\n', 'if(a.x>0){q=' + READ + ';' + M * 21 + 'r+=q;}', 'read, if'),
}
# What keeps fewer values over a block: the steps with it and without it, the
# registers it saves at least, and a program for it.  Equal calculations are
# only found without the fixed fences.
TWO = 'float4 p=' + READ + ',t=tex2D(s,a.zw);'
COMPARE = TWO + 'float c=p.x>=t.x,d=p.y>=t.y;if(a.x>0){' + M * 22 + '}r+=c*d*p;r*=t;'
STEPS = {
    'equal calculations once': (17, 16, 1, TWO + 'if(a.x>0){' + M * 22 + '}if(b.y>0){' + N * 22 + 'r+=lerp(p,t,a.w);}r+=lerp(p,t,b.w)*p;'),
    'behind the block': (2, 0, 1, COMPARE),
    'reads behind the block': (10, 2, 1, COMPARE),
    'into both arms': (4, 0, 0, 'float4 p=a.wzyx*b.x;if(a.x>0){' + M * 22 + 'r+=p;}else{' + N * 22 + 'r-=p.yzwx;}'),
    'no fixed fences': (16, 0, 0, 'if(a.x>0){' + M * 22 + 'r=lerp(r,a,b.w);}'),
}
# A block that can be built and does not pay: few of all instructions are skipped.
LITTLE = 'if(a.x>0){' + M * 24 + '}' + 'r=r*b.wxyz+a.yzwx;' * 160
OUTPUTS = {
    'half colour': 'half4 main(float4 a:TEXCOORD0,float4 b:TEXCOORD1):COLOR{float4 r=b;if(a.x>0){%s}return r;}',
    'three colours': 'void main(float4 a:TEXCOORD0,float4 b:TEXCOORD1,out float4 c:COLOR0,out float4 d:COLOR1,out float4 e:COLOR2)'
                     '{float4 r=b;c=a;d=b;e=a+b;if(a.x>0){%sc=r;d=r*2;}}',
    'depth': 'float4 main(float4 a:TEXCOORD0,float4 b:TEXCOORD1,out float z:DEPTH):COLOR{float4 r=b;float t=b.x;if(a.x>0){%st=r.y;}z=t;return r;}',
}


# a derivative only has to be the same one in both programs
STAND_INS = {0x15: lambda x, y, z: x * .5, 0x16: lambda x, y, z: x * -.25}


def texture(unit, x, y):
    return [E.f32(v) for v in (x * .5 + .125, y - .25, x * y, 1.0)]


def build(compiler, text, mode, registers=None, steps=None):
    with tempfile.TemporaryDirectory() as d:
        with open(d + '/a.cg', 'w') as f:
            f.write(text)
        env = {k: v for k, v in os.environ.items() if not k.startswith('RSX_FP_')}
        if mode is not None:
            env.update(RSX_FP_IF=str(mode), RSX_FP_IF_REPORT='1')
        if registers is not None:
            env['RSX_FP_REASSIGN'] = str(registers)
        if steps is not None:
            env['RSX_FP_IF_STEPS'] = str(steps)
        p = subprocess.run([compiler, '-p', 'sce_fp_rsx', '--emit-container', d + '/o', d + '/a.cg'],
                           capture_output=True, text=True, env=env, timeout=120)
        if p.returncode or not os.path.exists(d + '/o'):
            raise SystemExit('FAIL: not built (mode %s): %s\n%s' % (mode, p.stderr.strip()[-300:], text[:200]))
        with open(d + '/o', 'rb') as f:
            return f.read()


def register_count(blob):
    return blob[struct.unpack_from('>I', blob, 20)[0] + 18]


def branches(blob):
    """[(kind, first dword)] of each IF, texture read, derivative and discard, in
    order.  One inside a block has the parts it is in behind its name."""
    out, slot, code, ifs = [], 0, [], []
    for w, const in E.instructions(E.ucode_words(blob)):
        code.append((slot * 4, w))
        slot += 2 if const is not None else 1
    fence = {at for at, w in code if not w[2] >> 31 and (w[0] >> 24) & 0x3F == 0x3E}
    for at, w in code:
        op = (w[0] >> 24) & 0x3F
        if w[2] >> 31:
            other, end, test = w[2] & 0x7FFFFFFF, w[3] & 0x7FFFFFFF, (w[1] >> 18) & 7
            if op != 2 or test not in (2, 5) or not {at + 4, other, end} <= fence or not at < other <= end:
                raise SystemExit('FAIL: a branch of another form: %08x %08x %08x %08x' % tuple(w))
            ifs.append((at, other, end, test == 5))
            out.append(('if', at))
        elif op in (0x17, 0x18, 0x19, 0x2F, 0x31, 0x12, 0x15, 0x16):
            arms = ['%d%s' % (n, 'T' if (at < other) == holds else 'F')
                    for n, (start, other, end, holds) in enumerate(ifs, 1) if start < at < end]
            out.append((' '.join([{0x12: 'kill', 0x15: 'derivative', 0x16: 'derivative'}.get(op, 'read')] + arms), at))
    return out


def inputs():
    rnd, out = random.Random(3), []
    for x in (1, -1, 0):
        for y in (1, -1):
            for _ in range(3):
                a, b = ([rnd.randrange(205, 920) / 1024 for _ in range(4)] for _ in range(2))
                a[0] *= x
                b[1] *= y
                out.append({'TEX0': a, 'TEX1': b})
    return out


def values(blob, color=0):
    """The results for every input, and for three values of the uniform if one
    is read.  color: 0 to 3, or 'z' for the depth."""
    where = dict(output=('R', 1), out_lanes=(2,)) if color == 'z' else dict(color=color)
    start, sites = struct.unpack_from('>II', blob, 24)[1], sorted(E._patched_blocks(blob))
    out = []
    for u in (0.0, 1.0, -0.5) if sites else (0.0,):
        patched = bytearray(blob)
        for at in sites:
            block = struct.pack('>4f', u, 0, 0, 0)
            patched[start + at:start + at + 16] = b''.join(block[k + 2:k + 4] + block[k:k + 2] for k in range(0, 16, 4))
        for i in inputs():
            try:
                out.append(E.evaluate(bytes(patched), i, texture=texture, scalar_kill=True,
                                      lane_ops=STAND_INS, **where))
            except (E.Unmodelled, E.UndefinedValue) as e:
                out.append(str(e))
    return out


def poke(blob, change):
    """The program with the words of its first IF changed."""
    start = struct.unpack_from('>II', blob, 24)[1]
    at = start + 4 * next(a for k, a in branches(blob) if k == 'if')
    swap = lambda w: ((w & 0xFFFF) << 16) | (w >> 16)
    w = change([swap(x) for x in struct.unpack_from('>4I', blob, at)])
    return blob[:at] + struct.pack('>4I', *map(swap, w)) + blob[at + 16:]


def main():
    compiler, bad, done = sys.argv[1], [], 0
    jobs = []
    for name, (body, one, two) in BODIES.items():
        for end in (MORE, END):
            jobs.append((name, HEAD % '' + MAIN + body + end, {1: one, 2: two}, None, (0,)))
    for name, (decl, body, where) in READS.items():
        jobs.append((name, decl + HEAD % '' + MAIN + body + MORE, {1: where.count('if')}, where, (0,)))
    for name, text in OUTPUTS.items():
        jobs.append((name, text % ((EXACT if name == 'half colour' else M) * 22), {1: 1, 2: 1}, None,
                     (0, 1, 2) if name == 'three colours' else (0, 'z') if name == 'depth' else (0,)))
    with ThreadPoolExecutor(min(4, os.cpu_count() or 1)) as ex:
        built = list(ex.map(lambda j: {m: build(compiler, j[1], m) for m in (None, 0, *j[2])}, jobs))
        placed = list(ex.map(lambda j: [build(compiler, j[1], 2, r) for r in (0, 1)], jobs))
    fewer = 0
    for (name, _, wanted, sides, colours), blobs, (before, after) in zip(jobs, built, placed):
        if blobs[None] != blobs[0] or any(k not in ('read', 'kill', 'derivative') for k, _ in branches(blobs[0])):
            bad.append(name + ': the default is not the program without blocks')
        want = [values(blobs[0], c) for c in colours]
        for v in want:
            if any(isinstance(x, str) for x in v):
                bad.append('%s: not evaluated without blocks: %s' % (name, next(x for x in v if isinstance(x, str))))
        done += 1
        fewer += register_count(after) < register_count(before)
        if register_count(after) > register_count(before):
            bad.append('%s: the register step needs more registers' % name)
        if any([values(x, c) for c in colours] != want for x in (before, after)):
            bad.append(name + ': other values with the register step')
        for mode, count in wanted.items():
            found = branches(blobs[mode])
            done += 1
            if sum(k == 'if' for k, _ in found) != count:
                bad.append('%s (%d): %d blocks, expected %d' % (name, mode, sum(k == 'if' for k, _ in found), count))
            if count == 0 and blobs[mode] != blobs[0]:
                bad.append('%s (%d): no block, but another program' % (name, mode))
            if [values(blobs[mode], c) for c in colours] != want:
                bad.append('%s (%d): other values' % (name, mode))
            if sides and ', '.join(k for k, _ in found) != sides:
                bad.append('%s: %s, expected %s' % (name, ', '.join(k for k, _ in found), sides))
    if fewer < 5:
        bad.append('the register step changed only %d programs' % fewer)
    # Each step alone, on the program it is for and on all others.
    texts = [(name, HEAD % '' + MAIN + body + MORE) for name, (body, _, _) in BODIES.items()]
    texts += [(name, decl + HEAD % '' + MAIN + body + MORE) for name, (decl, body, _) in READS.items()]
    own = [(name, HEAD % '' + MAIN + body + MORE) for name, (_, _, _, body) in STEPS.items()]
    with ThreadPoolExecutor(min(4, os.cpu_count() or 1)) as ex:
        plain = list(ex.map(lambda t: build(compiler, t[1], 0), texts + own))
        with_steps = {bits: list(ex.map(lambda t: build(compiler, t[1], 2, steps=bits), texts + own))
                      for bits in (0, 1, 2, 4, 8, 10, 16, 17, 31)}
    for at, (name, _) in enumerate(texts + own):
        want = values(plain[at])
        for bits, blobs in with_steps.items():
            done += 1
            if values(blobs[at]) != want:
                bad.append('%s, steps %d: other values' % (name, bits))
    for at, (name, (bits, without, saves, _)) in enumerate(STEPS.items(), len(texts)):
        is_, was = with_steps[bits][at], with_steps[without][at]
        if is_ == was or register_count(was) - register_count(is_) < saves:
            bad.append('%s: %d registers, without the step %d' % (name, register_count(is_), register_count(was)))
    little = HEAD % '' + MAIN + LITTLE + END
    done += 1
    if build(compiler, little, 1) != build(compiler, little, 0):
        bad.append('a block that skips little was taken')
    if not any(k == 'if' for k, _ in branches(build(compiler, little, 2))):
        bad.append('a block that skips little cannot be built, so the choice was not tested')
    # 0 and -0 in two calculations that are equal otherwise: 1 / x shows which.
    zeros = HEAD % '' + MAIN + ('float4 p=a+b,f=p*float4(0.,1.,2.,3.),g=p*float4(-0.,1.,2.,3.);if(a.y>0){r=1./f;' + M * 12 +
                                '}else{r=1./g;' + N * 12 + '}return saturate(r);}')
    want = None
    for mode, steps in ((0, None), (1, None), (2, None), (2, 1), (2, 17)):
        done += 1
        got = [E.evaluate(build(compiler, zeros, mode, steps=steps), {'TEX0': [1, y, .5, .75], 'TEX1': [.25, .25, .75, .5]},
                          texture=texture) for y in (-.5, .5)]
        want = want or got
        if got != want or got[0][0] == got[1][0]:
            bad.append('0 and -0 (mode %d, steps %s): %s, expected %s' % (mode, steps, got, want))
    # Planted faults: the comparison above has to see each of them.
    both = built[[j[0] for j in jobs].index('both arms')]
    good = values(both[0])
    faults = {
        'the other test': lambda w: [w[0], (w[1] & ~(7 << 18)) | ((7 - ((w[1] >> 18) & 7)) << 18), w[2], w[3]],
        'the end as ELSE': lambda w: [w[0], w[1], 0x80000000 | w[3], w[3]],
        'no jump over the ELSE': lambda w: [w[0], w[1], w[2], w[2] & 0x7FFFFFFF],
    }
    for name, change in faults.items():
        done += 1
        if values(poke(both[1], change)) == good:
            bad.append('planted fault not seen: ' + name)
    for line in bad:
        print('FAIL: ' + line)
    print('fp-if-block: %d programs, %d failures' % (done, len(bad)))
    return bool(bad)


if __name__ == '__main__':
    sys.exit(main())
