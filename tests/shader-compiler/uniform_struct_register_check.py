"""`uniform S p : C5;` gives the members of p the registers c5, c6, ...

It was dropped without a message: a vertex program read automatic registers, so
a constant set by its number never arrived, and a sampler used unit 0.  Three
checks: the records against a measured table (uniform-struct-register.txt),
the constants a vertex program reads when every register holds its own value,
and the unit in the texture instruction of a fragment program.
"""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
from vp_binding_check import evaluate_bindings

S = 'struct S { float4 a; float4 b; }; '
POINT = [1.0, -2.0, 3.0, 0.5]
# Every register c<n> holds n + 1, n + 2, n + 3, n + 4: an answer names its register.
FILE = {n: [float(n + k) for k in (1, 2, 3, 4)] for n in range(468)}
# source of a vertex program returning p, the register it must read
VALUES = [
    (S + 'uniform S p : C5; float4 main(float4 v : POSITION) : POSITION { return v + p.a; }', 5),
    (S + 'uniform S p : C5; float4 main(float4 v : POSITION) : POSITION { return v + p.b; }', 6),
    (S + 'uniform S p : register(c5); float4 main(float4 v : POSITION) : POSITION { return v + p.b; }', 6),
    (S + 'uniform S p : C[5]; float4 main(float4 v : POSITION) : POSITION { return v + p.b; }', 6),
    (S + 'uniform S p[3] : C5; float4 main(float4 v : POSITION) : POSITION { return v + p[2].a; }', 9),
    ('struct S { float4x4 m; float4 b[2]; float4 c : C40; float4 d; }; uniform S p : C5; '
     'float4 main(float4 v : POSITION) : POSITION { return v + p.d; }', 11),
    ('struct S { float4x4 m; float4 b[2]; float4 c : C40; float4 d; }; uniform S p : C5; '
     'float4 main(float4 v : POSITION) : POSITION { return v + p.c; }', 40),
    ('struct S { float4x4 m; float4 b[2]; float4 c : C40; float4 d; }; uniform S p : C5; '
     'float4 main(float4 v : POSITION) : POSITION { return v + p.m[2]; }', 7),
    ('struct S { float4 a; float4 b : C9; }; uniform S p; '
     'float4 main(float4 v : POSITION) : POSITION { return v + p.b; }', 9),
]
T = 'struct S { float4 a; sampler2D s; sampler2D t; }; '
UNITS = [
    (T + 'uniform S p : C5; float4 main(float2 v : TEXCOORD0) : COLOR { return tex2D(p.s, v); }', 6),
    (T + 'uniform S p : C5; float4 main(float2 v : TEXCOORD0) : COLOR { return tex2D(p.t, v); }', 6),
    ('struct S { sampler2D s; }; uniform S p : TEXUNIT2; '
     'float4 main(float2 v : TEXCOORD0) : COLOR { return tex2D(p.s, v); }', 2),
    ('struct S { sampler2D s; }; uniform S p : register(s3); '
     'float4 main(float2 v : TEXCOORD0) : COLOR { return tex2D(p.s, v); }', 3),
]
# Refused here with a message; the established compiler accepts them.
REFUSED = [
    ('vp', S + 'uniform S p[2] : C5; float4 main(float4 v : ATTR0) : POSITION { return v + p[int(v.x)].b; }',
     'run-time index into uniform struct array'),
    ('fp', S + 'uniform S p : C5; uniform float4 q : C6; '
     'float4 main(float4 v : TEXCOORD0) : COLOR { return v + p.b + q; }', 'overlapping used FP constant bindings'),
]


def records(blob):
    count, table = struct.unpack_from('>2I', blob, 12)
    text = lambda at: blob[at:blob.index(b'\0', at)].decode() if at else ''
    rows = [struct.unpack_from('>12I', blob, table + 48 * i) for i in range(count)]
    signed = lambda value: value - (value >> 31 << 32)
    return ' '.join(f'{text(r[4])}:{r[1]:x}@{signed(r[3])},{text(r[7])},{r[10]}{r[11]}' for r in rows if text(r[4]))


def texture_units(blob):
    size, start = struct.unpack_from('>2I', blob, 24)
    units, at = set(), start
    while at < start + size:
        words = [((w & 0xffff) << 16) | (w >> 16) for w in struct.unpack_from('>4I', blob, at)]
        if (words[0] >> 24) & 0x3f == 0x17:
            units.add((words[0] >> 17) & 15)
        at += 32 if any(w & 3 == 2 for w in words[1:]) else 16
    return units


def main(compiler):
    lines = Path(__file__).with_name('uniform-struct-register.txt').read_text().splitlines()
    rows = [line.split(' | ') for line in lines if line and line[0] != '#']
    if len(rows) < 460:
        raise SystemExit(f'FAIL: only {len(rows)} rows in the table')
    with tempfile.TemporaryDirectory(prefix='ps3dk-uniform-struct-') as temp:
        messages = {}

        def build(number, profile, source):
            cg, out = Path(temp, f'{number}.cg'), Path(temp, f'{number}.bin')
            cg.write_text(source + '\n')
            p = subprocess.run([compiler, '-p', f'sce_{profile}_rsx', '--emit-container', str(out), str(cg)],
                               capture_output=True, text=True, timeout=30)
            if p.returncode == 0 and out.exists():
                return out.read_bytes()
            messages[number] = p.stderr
            return 'refused' if p.returncode == 1 and 'error' in p.stderr and not out.exists() else 'crash'

        jobs = [(n, *row) for n, row in enumerate(rows)]
        with ThreadPoolExecutor(2) as pool:
            built = list(pool.map(lambda job: build(job[0], job[1], job[2]), jobs))
        wrong = 0
        for (profile, source, want), blob in zip(rows, built):
            got = blob if isinstance(blob, str) else records(blob)
            if got != want:
                wrong += 1
                print(f'FAIL: {profile} {source}\n  got  {got}\n  want {want}')
        print(f'{len(rows) - wrong} of {len(rows)} rows equal')
        for number, (source, register) in enumerate(VALUES):
            blob = build(f'v{number}', 'vp', source)
            got = blob if isinstance(blob, str) else evaluate_bindings(blob, FILE, {'IN0': POINT})[0]
            if got != [x + y for x, y in zip(POINT, FILE[register])]:
                wrong += 1
                print(f'FAIL: {source}\n  got {got}, want the value of c{register}')
        for number, (source, unit) in enumerate(UNITS):
            blob = build(f'u{number}', 'fp', source)
            got = blob if isinstance(blob, str) else texture_units(blob)
            if got != {unit}:
                wrong += 1
                print(f'FAIL: {source}\n  got units {got}, want {unit}')
        for number, (profile, source, text) in enumerate(REFUSED):
            if build(f'r{number}', profile, source) != 'refused' or text not in messages[f'r{number}']:
                wrong += 1
                print(f'FAIL: {source}\n  want refused: {text}')
    print(f'uniform-struct-register: {"FAIL" if wrong else "PASS"}')
    return 1 if wrong else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1]))
