"""Samplers and uniforms with a semantic name, also with brackets: the records
of the container against a measured table (bracket-names.txt).

A row is: profile | declaration | what is added to the input | records.  A
declaration that begins with "in " is a parameter of main.  A record is
name:resource,register,semantic,referenced and shared.  "refused" means exit
code 1, a message and no output file."""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import os
import struct
import subprocess
import sys
import tempfile


def source(profile, declaration, use):
    into, out = ('POSITION', 'POSITION') if profile == 'vp' else ('TEXCOORD0', 'COLOR')
    outside, inside = '', ''
    if declaration.startswith('in '):
        inside = ', ' + declaration[3:]
    else:
        outside = 'uniform ' + declaration + ';\n'
    return f'{outside}float4 main(float4 z : {into}{inside}) : {out} {{ return z + {use}; }}\n'


def records(blob):
    count, table = struct.unpack_from('>2I', blob, 12)
    text = lambda at: blob[at:blob.index(b'\0', at)].decode() if at else ''
    found = []
    for i in range(count):
        r = struct.unpack_from('>12I', blob, table + 48 * i)
        name = text(r[4])
        if name[:1] in ('u', 's'):
            found.append(f'{name}:{r[1]:x},{r[3]:x},{text(r[7])},{r[10]}{r[11]}')
    return ' '.join(found)


def run(compiler, work, number, row):
    profile, declaration, use, _ = row
    cg, out = work / f'{number}.cg', work / f'{number}.bin'
    cg.write_text(source(profile, declaration, use))
    p = subprocess.run([compiler, '-p', f'sce_{profile}_rsx', '--emit-container', str(out), str(cg)],
                       capture_output=True, timeout=30)
    if p.returncode < 0 or p.returncode > 125:
        return f'crash {p.returncode}'
    if p.returncode == 1:
        if out.exists():
            return 'refused with a file'
        return 'refused' if b"error" in p.stderr + p.stdout else 'no message'
    if p.returncode:
        return f'exit {p.returncode}'
    return records(out.read_bytes()) if out.exists() else 'no container'


def main(compiler):
    lines = Path(__file__).with_name('bracket-names.txt').read_text().splitlines()
    rows = [tuple(f.strip() for f in line.split('|')) for line in lines if line and line[0] != '#']
    if len(rows) < 900:
        raise SystemExit(f'FAIL: only {len(rows)} rows in the table')
    with tempfile.TemporaryDirectory(prefix='ps3dk-bracket-names-') as temp, ThreadPoolExecutor(min(2, os.cpu_count() or 1)) as pool:
        results = list(pool.map(lambda job: run(compiler, Path(temp), *job), enumerate(rows)))
    wrong = [(row, got) for row, got in zip(rows, results) if got != row[3]]
    for (profile, declaration, use, want), got in wrong:
        print(f'FAIL: {profile} {declaration} + {use}\n  got  {got}\n  want {want}')
    print(f'{len(rows) - len(wrong)} of {len(rows)} rows equal')
    return 1 if wrong else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1]))
