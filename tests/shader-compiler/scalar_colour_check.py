"""A scalar stored as the colour fills every lane (scalar-colour).

`return step(a, b);` in a float4 entry wrote only the x lane: step() and atan()
write their one lane twice, and the store took that for a vector composed lane by
lane.  Green, blue and alpha kept what the register held, with exit 0.  And
`t + smoothstep(0, 1, t.x)` became a multiply-add that read four lanes of factors
with one lane written.

Each expression is stored in several spellings as float4 and half4.  The program is
run and all lanes must hold the value computed here; where the evaluator cannot
run it, the last writes of the colour register must cover the four lanes.

usage: scalar_colour_check.py <rsx-cg-compiler>
"""
from pathlib import Path
import math
import struct
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import fp_eval

K = [0.25, 0.5, 0.75, 0.875]
INPUTS = ([0.5, 0.25, 0.75, 1.0], [-0.125, 0.75, 0.375, 0.875], [1.5, -0.5, 0.25, 0.125], [-2.0, 2.0, 0.5, 0.5])
step = lambda a, b: float(b >= a)


def smooth(a, b, x):
    x = min(max((x - a) / (b - a), 0), 1)
    return x * x * (3 - 2 * x)


# None: only the lanes are checked.
EXPRESSIONS = {
    'step(0, h)': lambda t: step(0, t[0]), 'step(h, 0.5)': lambda t: step(t[0], 0.5),
    'step(t.x, t.y)': lambda t: step(t[0], t[1]), 'step(k.x, t.y)': lambda t: step(K[0], t[1]),
    'step(t.x, k.y)': lambda t: step(t[0], K[1]), 'step(t.z, t.y)': lambda t: step(t[2], t[1]),
    'step(0.1, step(0, h))': lambda t: step(0, t[0]), '1 - step(0, h)': lambda t: 1 - step(0, t[0]),
    'step(0, h) * t.y': lambda t: step(0, t[0]) * t[1], 'step(0, h) + step(t.y, h)': lambda t: step(0, t[0]) + step(t[1], t[0]),
    'atan(t.x)': lambda t: math.atan(t[0]), 'atan(t.y)': lambda t: math.atan(t[1]), 'atan(h)': lambda t: math.atan(t[0]),
    'atan(t.x) * 0.5': lambda t: math.atan(t[0]) * 0.5, 'atan2(t.y, t.z)': lambda t: math.atan2(t[1], t[2]),
    't.x > t.y': lambda t: float(t[0] > t[1]), 't.x > t.y ? t.z : t.w': lambda t: t[2] if t[0] > t[1] else t[3],
    'h > 0 ? 1 : 0': lambda t: float(t[0] > 0), 'max(h, t.y)': lambda t: max(t[0], t[1]),
    'abs(t.x)': lambda t: abs(t[0]), 'saturate(t.x * 2)': lambda t: min(max(t[0] * 2, 0), 1),
    'dot(t, k)': lambda t: sum(a * b for a, b in zip(t, K)), 'dot(t.xy, k.xy)': lambda t: t[0] * K[0] + t[1] * K[1],
    'lerp(t.x, t.y, k.z)': lambda t: t[0] + (t[1] - t[0]) * K[2], 'floor(t.x * 4)': lambda t: math.floor(t[0] * 4),
    'frac(t.x * 4.5)': lambda t: t[0] * 4.5 % 1, 'any(t.xy > 1)': lambda t: float(t[0] > 1 or t[1] > 1),
    'all(t.xy > 0)': lambda t: float(t[0] > 0 and t[1] > 0), '(int)(t.x * 5)': lambda t: int(t[0] * 5),
    't.y': lambda t: t[1], 'k.z': lambda t: K[2], '-h': lambda t: -t[0],
    'sign(t.x)': None, 'ceil(t.x * 4)': None, 'round(t.x * 4)': None, 'fmod(t.x, t.y)': None, 'sqrt(t.z)': None,
    'exp2(t.x)': None, 'log2(t.z)': None, 'pow(t.z, 2.5)': None, 'pow(t.z, k.x)': None, 'sin(t.x)': None,
    'cos(t.x)': None, 'tan(t.x)': None, 'asin(t.z)': None, 'acos(t.z)': None, 'length(t.xyz)': None,
    'distance(t.xy, k.xy)': None, 'smoothstep(0, 1, t.x)': lambda t: smooth(0, 1, t[0]),
    'smoothstep(0, 1, t.y)': lambda t: smooth(0, 1, t[1]), 'smoothstep(k.x, k.z, t.z)': lambda t: smooth(K[0], K[2], t[2]),
    'smoothstep(0, 1, t.x) * t.y': lambda t: smooth(0, 1, t[0]) * t[1], 't.x * t.y * t.z': lambda t: t[0] * t[1] * t[2],
    'ddx(t.x)': None, 'tex2D(s, t.xy).x': None,
    't.x / t.y': None, 'fixed(t.x)': None,
}
SPELLINGS = {
    'return': 'return %s;', 'float': 'float r = %s; return r;', 'half': 'half r = %s; return r;',
    'vector': 'float4 c = %s; return c;', 'sum': 'float4 c = 0; c += %s; return c;',
    'added': 'return t + (%s);', 'added before': 'float4 c = t; c += %s; return c;',
    'twice': 'float r = %s; return r * t.w > 99 ? 0 : r;',
}
SOURCE = ('uniform sampler2D s; uniform float4 k = {0.25, 0.5, 0.75, 0.875}; %s main(float4 t : TEXCOORD0) : COLOR '
          '{ half h = t.x; %s }')


def colour_lanes(blob):
    """Union of the lanes of every write to the colour register."""
    program, size, start = struct.unpack_from('>3I', blob, 20)
    half, lanes, at = blob[program + 19], 0, start
    while at < start + size:
        w = [((x >> 16) | (x << 16)) & 0xffffffff for x in struct.unpack_from('>4I', blob, at)]
        at += 32 if any(x & 3 == 2 for x in w[1:]) else 16
        if not (w[0] >> 30) & 1 and (w[0] >> 1) & 0x3f == 0 and (w[0] >> 7) & 1 == (1 if half else 0):
            lanes |= (w[0] >> 9) & 15
    return lanes


def main():
    compiler, failed, ran, static = sys.argv[1], 0, 0, 0
    with tempfile.TemporaryDirectory(prefix='ps3dk-scalar-colour-') as temp:
        src, out = Path(temp) / 's.cg', Path(temp) / 's.bin'
        for kind in ('float4', 'half4'):
            for spelling, body in SPELLINGS.items():
                for expression, value in EXPRESSIONS.items():
                    name = '%s, %s, %s' % (kind, spelling, expression)
                    src.write_text(SOURCE % (kind, body % expression), encoding='utf-8')
                    out.unlink(missing_ok=True)
                    p = subprocess.run([compiler, '-p', 'sce_fp_rsx', '--emit-container', str(out), str(src)],
                                       capture_output=True, text=True, timeout=60)
                    if p.returncode or not out.exists():
                        failed += 1
                        print('FAIL: %s: rc=%d %s' % (name, p.returncode, p.stderr.strip()[-160:]))
                        continue
                    ran += 1
                    blob = out.read_bytes()
                    slots = struct.unpack_from('>I', blob, 24)[0] // 16
                    if expression == 'step(t.x, t.y)' and spelling == 'return' and kind == 'float4' and slots > 4:
                        failed += 1
                        print('FAIL: %s has %d slots, 4 are enough' % (name, slots))
                    if colour_lanes(blob) != 15:
                        failed += 1
                        print('FAIL: %s: the colour has only lanes %x' % (name, colour_lanes(blob)))
                        continue
                    for t in INPUTS:
                        try:
                            got = fp_eval.evaluate(blob, {'TEX0': t})
                        except fp_eval.Unmodelled as error:
                            if 'before it was written' in str(error) or 'aliased' in str(error):
                                failed += 1
                                print('FAIL: %s: %s' % (name, error))
                            else:
                                static += 1
                            break
                        if spelling.startswith('added'):
                            got = [g - lane for g, lane in zip(got, t)]
                        want = got[0] if value is None else value(t)
                        if any(abs(g - want) > 2e-3 for g in got):
                            failed += 1
                            print('FAIL: %s at %s is %s, expected %s' % (name, t, got, want))
                            break
    if failed:
        raise SystemExit('scalar-colour: FAIL %d of %d programs' % (failed, ran))
    print('scalar-colour: PASS %d programs, %d of them by the written lanes only' % (ran, static))


if __name__ == '__main__':
    main()
