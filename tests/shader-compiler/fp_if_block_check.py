#!/usr/bin/env python3
"""fp_if_block_check.py COMPILER : real IF blocks in fragment programs (RSX_FP_IF).

Every program is built without blocks, with blocks where they pay (1) and with
every allowed block (2), and must give the same values on inputs that take each
arm.  The number of blocks and the side of the IF on which a texture read
stands are checked too, and faults planted in the finished programs must show."""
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
    # its own condition code keeps atan2, and what it reads, out of the arm
    'atan2 in an arm': ('if(a.x>0){' + M * 21 + 'r.x=atan2(r.y,b.x);}', 0, 1),
    'discard behind': ('if(a.x>0){' + M * 21 + '}if(b.y>0)discard;', 1, 1),
    'uniform condition': ('if(u>0){' + M * 22 + '}', 1, 1),
    'bool condition': ('bool k=a.x>0;if(!k){' + M * 22 + '}', 1, 1),
    'two conditions': ('if(a.x>0&&b.y>0){' + M * 22 + '}', 1, 1),
    'infinite in the other arm': ('if(a.x!=0){' + M * 20 + 'r/=a.x;}', 1, 1),
}
# name: (declarations, body, reads before the IF, reads behind the IF)
READS = {
    'read in front': ('', 'q=' + READ + ';if(a.x>0){' + M * 21 + 'r+=q;}', 1, 0),
    'read inside': ('', 'if(a.x>0){q=' + READ + ';' + M * 21 + 'r+=q;}', 0, 1),
    'read in each arm': ('', 'if(a.x>0){r+=tex2D(s,b.zw);' + M * 12 + '}else{r-=tex2D(s,b.xy);' + N * 12 + '}', 0, 2),
    'read in a ?:': ('', 'if(a.x>0){' + M * 21 + '}r+=a.x>0?' + READ + ':q;', 1, 0),
    'read, discard behind the block': ('', 'if(a.x>0){q=' + READ + ';' + M * 21 + 'r+=q;}if(b.y>.875)discard;', 0, 1),
    'read, discard in between': ('', 'if(a.x>0)q=' + READ + ';if(b.y>.875)discard;if(a.x>0){' + M * 21 + 'r+=q;}', 1, 0),
    'read that can end the pixel': ('#pragma alphakill s\n', 'if(a.x>0){q=' + READ + ';' + M * 21 + 'r+=q;}', 1, 0),
}
OUTPUTS = {
    'half colour': 'half4 main(float4 a:TEXCOORD0,float4 b:TEXCOORD1):COLOR{float4 r=b;if(a.x>0){%s}return r;}',
    'three colours': 'void main(float4 a:TEXCOORD0,float4 b:TEXCOORD1,out float4 c:COLOR0,out float4 d:COLOR1,out float4 e:COLOR2)'
                     '{float4 r=b;c=a;d=b;e=a+b;if(a.x>0){%sc=r;d=r*2;}}',
    'depth': 'float4 main(float4 a:TEXCOORD0,float4 b:TEXCOORD1,out float z:DEPTH):COLOR{float4 r=b;float t=b.x;if(a.x>0){%st=r.y;}z=t;return r;}',
}


def texture(unit, x, y):
    return [E.f32(v) for v in (x * .5 + .125, y - .25, x * y, 1.0)]


def build(compiler, text, mode):
    with tempfile.TemporaryDirectory() as d:
        with open(d + '/a.cg', 'w') as f:
            f.write(text)
        env = {k: v for k, v in os.environ.items() if not k.startswith('RSX_FP_')}
        if mode is not None:
            env.update(RSX_FP_IF=str(mode), RSX_FP_IF_REPORT='1')
        p = subprocess.run([compiler, '-p', 'sce_fp_rsx', '--emit-container', d + '/o', d + '/a.cg'],
                           capture_output=True, text=True, env=env, timeout=120)
        if p.returncode or not os.path.exists(d + '/o'):
            raise SystemExit('FAIL: not built (mode %s): %s\n%s' % (mode, p.stderr.strip()[-300:], text[:200]))
        with open(d + '/o', 'rb') as f:
            return f.read()


def branches(blob):
    """[(kind, first dword)] of IF and texture reads, in order."""
    out, slot = [], 0
    for w, const in E.instructions(E.ucode_words(blob)):
        op = (w[0] >> 24) & 0x3F
        if w[2] >> 31:
            out.append(('if' if op == 2 else 'branch %d' % op, slot * 4))
        elif op in (0x17, 0x18, 0x19, 0x2F, 0x31):
            out.append(('read', slot * 4))
        slot += 2 if const is not None else 1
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
    out = []
    for i in inputs():
        out.append(E.evaluate(blob, i, texture=texture, scalar_kill=True, color=color))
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
            jobs.append((name, HEAD % '' + MAIN + body + end, {1: one, 2: two}, None, 1))
    for name, (decl, body, front, behind) in READS.items():
        jobs.append((name, decl + HEAD % '' + MAIN + body + MORE, {1: 1}, (front, behind), 1))
    for name, text in OUTPUTS.items():
        jobs.append((name, text % ((EXACT if name == 'half colour' else M) * 22), {1: 1, 2: 1}, None, 3 if name == 'three colours' else 1))
    with ThreadPoolExecutor(min(4, os.cpu_count() or 1)) as ex:
        built = list(ex.map(lambda j: {m: build(compiler, j[1], m) for m in (None, 0, *j[2])}, jobs))
    for (name, _, wanted, sides, colours), blobs in zip(jobs, built):
        if blobs[None] != blobs[0] or any(k != 'read' for k, _ in branches(blobs[0])):
            bad.append(name + ': the default is not the program without blocks')
        want = [values(blobs[0], c) for c in range(colours)]
        for mode, count in wanted.items():
            found = branches(blobs[mode])
            done += 1
            if sum(k == 'if' for k, _ in found) != count:
                bad.append('%s (%d): %d blocks, expected %d' % (name, mode, sum(k == 'if' for k, _ in found), count))
            if count == 0 and blobs[mode] != blobs[0]:
                bad.append('%s (%d): no block, but another program' % (name, mode))
            if [values(blobs[mode], c) for c in range(colours)] != want:
                bad.append('%s (%d): other values' % (name, mode))
            kinds = [k for k, _ in found]
            if sides and 'if' in kinds:
                front = kinds[:kinds.index('if')].count('read')
                if (front, kinds.count('read') - front) != sides:
                    bad.append('%s: %d reads before the IF and %d behind it, expected %s' % (name, front, kinds.count('read') - front, sides))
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
        try:
            seen = values(poke(both[1], change)) != good
        except (E.Unmodelled, E.UndefinedValue):
            seen = True
        if not seen:
            bad.append('planted fault not seen: ' + name)
    for line in bad:
        print('FAIL: ' + line)
    print('fp-if-block: %d programs, %d failures' % (done, len(bad)))
    return bool(bad)


if __name__ == '__main__':
    sys.exit(main())
