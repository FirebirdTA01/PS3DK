"""Selects that test one condition load the condition register once.

`if (c) { a = x; b = y; }` is two predicated moves on one condition.  The
condition register keeps its value until something writes it, so one write
serves both; each select used to load it again.

Every row is judged by value at inputs that take both sides of each
condition, and by the number of instructions that write the condition
register.  The reload rows are the ones where a second load is REQUIRED,
because another condition, a kill, a float-to-int conversion or other lanes
of a vector condition used the register in between: dropping the load there
gives a wrong colour.
"""
import itertools
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

from fp_eval import evaluate
from fp_sources import instructions, ucode_words


def f32(x):
    return struct.unpack('<f', struct.pack('<f', x))[0]


def trunc(x):
    return float(int(x))


def shared_two(t, u):
    a, b = (u[:3], t[:3]) if t[0] > 0.5 else (t[:3], u[:3])
    return [a[0] * b[1], a[1] * b[2], a[2] * b[0], 1.0]


def shared_three(t, u):
    a, b, c = (u[0], t[1], u[2]) if t[0] > 0.5 else (t[0], u[1], t[2])
    return [a * b, b * c, c * a, 1.0]


def interleaved(t, u):
    a, b = t[0] > 0.5, t[1] > 0.5
    p = list(u) if a else list(t)
    q = [2 * v for v in p] if b else list(u)
    return [v + 1 for v in q] if a else [v * 4 for v in q]


def int_between(t, u):
    a = t[0] > 0.5
    p = u[1] if a else t[1]
    n = trunc(p * 4)
    r = n + u[2] if a else n - t[2]
    return [p, n, r, 1.0]


def kill_between(t, u):
    a = t[0] > 0.5
    p = u[1] if a else t[1]
    if p > 0.5:
        return None
    r = p + u[2] if a else p - t[2]
    return [p, r, r * p, 1.0]


def lanes_then_scalar(t, u):
    c = [t[i] > 0.5 for i in range(4)]
    p = [u[i] if c[i] else t[i] for i in range(4)]
    q = [2 * v for v in p] if c[1] else [v + 4 for v in p]
    return [q[i] + 1 if c[i] else q[i] * 8 for i in range(4)]


# name, body, condition-register writes wanted (None: at least two), expected colour
ROWS = [
    ('shared_two', 'float3 a = t.xyz; float3 b = u.xyz; if (t.x > 0.5) { a = u.xyz; b = t.xyz; }'
                   ' return float4(a * b.yzx, 1);', 1, shared_two),
    ('shared_three', 'float a = t.x; float b = u.y; float c = t.z; if (t.x > 0.5) { a = u.x; b = t.y; c = u.z; }'
                     ' return float4(a * b, b * c, c * a, 1);', 1, shared_three),
    ('reload_other_condition', 'bool a = t.x > 0.5; bool b = t.y > 0.5; float4 p = a ? u : t;'
                               ' float4 q = b ? p * 2 : u; return a ? q + 1 : q * 4;', None, interleaved),
    ('reload_int_conversion', 'bool a = t.x > 0.5; float p = a ? u.y : t.y; float n = (float)(int)(p * 4);'
                              ' float r = a ? n + u.z : n - t.z; return float4(p, n, r, 1);', None, int_between),
    ('reload_kill', 'bool a = t.x > 0.5; float p = a ? u.y : t.y; if (p > 0.5) discard;'
                    ' float r = a ? p + u.z : p - t.z; return float4(p, r, r * p, 1);', None, kill_between),
    ('reload_other_lanes', 'bool4 c = t > 0.5; float4 p = c ? u : t; float4 q = c.y ? p * 2 : p + 4;'
                           ' return c ? q + 1 : q * 8;', None, lanes_then_scalar),
]
VALUES = (0.25, 0.75)


def main():
    compiler = sys.argv[1]
    failures = 0
    with tempfile.TemporaryDirectory(prefix='fp-condition-reload-') as tmp:
        for name, body, want, expected in ROWS:
            src = Path(tmp) / (name + '.cg')
            dst = Path(tmp) / (name + '.fpo')
            src.write_text('float4 main(float4 t : TEXCOORD0, float4 u : TEXCOORD1) : COLOR { ' + body + ' }\n')
            run = subprocess.run([compiler, '-p', 'sce_fp_rsx', '-e', 'main', '--emit-container', str(dst), str(src)],
                                 capture_output=True, text=True, timeout=60)
            if run.returncode != 0 or not dst.is_file():
                print('FAIL %s: did not compile (exit %d) %s' % (name, run.returncode, run.stderr.strip()[:200]))
                failures += 1
                continue
            blob = dst.read_bytes()
            writes = sum((w[0] >> 8) & 1 for w, _ in instructions(ucode_words(blob)))
            why = None
            if want is not None and writes != want:
                why = '%d condition-register writes, want %d' % (writes, want)
            elif want is None and writes < 2:
                why = '%d condition-register write(s), want at least 2' % writes
            for t in itertools.product(VALUES, repeat=4):
                u = [1.5, -0.625, 2.25, -3.0]
                got = evaluate(blob, {'TEX0': list(t), 'TEX1': u}, scalar_kill=True)
                good = expected(list(t), u)
                good = good and [f32(v) for v in good]
                if got != good:
                    why = why or 'value at %r: %r, want %r' % (t, got, good)
                    break
            if why:
                print('FAIL %s: %s' % (name, why))
                failures += 1
            else:
                print('ok   %s (%d condition-register write%s)' % (name, writes, '' if writes == 1 else 's'))
    print('fp-condition-reload: %s' % ('PASS' if not failures else '%d failure(s)' % failures))
    return 1 if failures else 0


if __name__ == '__main__':
    raise SystemExit(main())
