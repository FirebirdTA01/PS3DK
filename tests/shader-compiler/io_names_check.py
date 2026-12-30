"""The semantic names of inputs and outputs in the container against a measured
table (io-names.txt): capitals, and a bracket with its number, [01] as [1]."""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import struct
import subprocess
import sys
import tempfile


def records(blob):
    count, table = struct.unpack_from('>2I', blob, 12)
    text = lambda at: blob[at:blob.index(b'\0', at)].decode() if at else ''
    rows = [struct.unpack_from('>12I', blob, table + 48 * i) for i in range(count)]
    return ' '.join(f'{text(r[4])}:{r[1]:x},{text(r[7])},{r[10]}{r[11]}' for r in rows if text(r[4]))


def run(compiler, work, number, row):
    cg, out = work / f'{number}.cg', work / f'{number}.bin'
    cg.write_text(row[1] + '\n')
    p = subprocess.run([compiler, '-p', f'sce_{row[0]}_rsx', '--emit-container', str(out), str(cg)],
                       capture_output=True, timeout=30)
    if p.returncode < 0 or p.returncode > 125:
        return f'crash {p.returncode}'
    if p.returncode:
        return 'refused' if b'error' in p.stderr + p.stdout else 'no message'
    return records(out.read_bytes()) if out.exists() else 'no container'


def main(compiler):
    lines = Path(__file__).with_name('io-names.txt').read_text().splitlines()
    rows = [line.split(' | ') for line in lines if line and line[0] != '#']
    if len(rows) < 200:
        raise SystemExit(f'FAIL: only {len(rows)} rows in the table')
    with tempfile.TemporaryDirectory(prefix='ps3dk-io-names-') as temp, ThreadPoolExecutor(2) as pool:
        results = list(pool.map(lambda job: run(compiler, Path(temp), *job), enumerate(rows)))
    wrong = [(row, got) for row, got in zip(rows, results) if got != row[2]]
    for (profile, text, want), got in wrong:
        print(f'FAIL: {profile} {text}\n  got  {got}\n  want {want}')
    print(f'{len(rows) - len(wrong)} of {len(rows)} rows equal')
    return 1 if wrong else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1]))
