"""perf-ab report: the A/B table for one run.ps1 run directory.

usage: report.py RUN_DIR [--markdown OUT]

ppu-speed-probe: per kernel, each run's "min" ticks; the table shows the
median over rounds for A and B, B against A in percent, and each side's
min..max over rounds.  ppu-codegen-workload: per phase, each run's mean
PPU work time per frame (work_us: the code under test, without the wait
for the display flip); same columns.

Each row's verdict:
  faster / slower  the B range lies entirely below / above the A range
  within spread    the ranges overlap: not distinguishable from noise at
                   this round count (run more rounds, or an A/A run, to
                   tell)
  too few runs     fewer than MIN_RUNS (3) good runs on a side, counted per
                   metric after failed or incomplete runs are left out:
                   a one- or two-point range says too little about noise,
                   so no verdict is given (a one-round run is a smoke
                   test only)
A checksum that differs between A and B (a kernel's sum, a phase's sum, or
the workload total) means the two builds computed different results: the
report says so and exits 1.  Runs whose ps3dk-run status was not 0, or
whose output is incomplete, are listed and left out of the table.
"""
import csv
import os
import re
import statistics
import sys

MIN_RUNS = 3          # good runs per metric per side before a verdict

BENCH = re.compile(r'^BENCH (\S+)\s+min\s+(\d+) med\s+(\d+) ticks.*sum (\w+) (\w+)\s*$')
PHASE = re.compile(r'^WORKLOAD phase=(\S+) frames=(\d+) .* work_us=([\d.]+) .* sum=(\w+)\s*$')
TOTAL = re.compile(r'^WORKLOAD_SUM (\w+)')


def parse(path, sample):
    """Return ({metric: value}, {metric: checksum}, complete)."""
    vals, sums = {}, {}
    try:
        text = open(path, encoding='utf-8', errors='replace').read().replace('\r', '')
    except OSError:
        return vals, sums, False
    lines = text.split('\n')
    if sample == 'ppu-speed-probe':
        for line in lines:
            m = BENCH.match(line)
            if m:
                vals[m.group(1)] = int(m.group(2))
                sums[m.group(1)] = m.group(4)
        return vals, sums, 'BENCH_DONE' in lines and bool(vals)
    if sample in ('ppu-codegen-workload',):
        for line in lines:
            m = PHASE.match(line)
            if m:
                vals[m.group(1)] = float(m.group(3))
                sums[m.group(1)] = m.group(4)
            m = TOTAL.match(line)
            if m:
                sums['(total)'] = m.group(1)
        return vals, sums, 'WORKLOAD_DONE' in lines and bool(vals)
    return vals, sums, False


def main(argv):
    if not argv or argv[0].startswith('-'):
        print(__doc__)
        return 2
    run = argv[0]
    md_out = argv[argv.index('--markdown') + 1] if '--markdown' in argv else None
    meta = dict(line.rstrip('\n').split('\t', 1) for line in open(os.path.join(run, 'run.tsv'), encoding='utf-8-sig') if '\t' in line)
    rows = list(csv.DictReader(open(os.path.join(run, 'ledger.tsv'), encoding='utf-8-sig'), delimiter='\t'))
    data = {}      # (sample, side) -> {metric: [values]}
    checks = {}    # (sample, metric) -> {side: set(checksums)}
    dropped = []
    for r in rows:
        d = os.path.join(run, 'r%s-%s-%s' % (r['round'], r['side'], r['sample']))
        vals, sums, ok = parse(os.path.join(d, 'stdout.txt'), r['sample'])
        if r['status'] != '0' or not ok:
            dropped.append('r%s %s %s: status %s%s' % (r['round'], r['side'], r['sample'], r['status'], '' if ok else ', output incomplete'))
            continue
        for k, v in vals.items():
            data.setdefault((r['sample'], r['side']), {}).setdefault(k, []).append(v)
        for k, s in sums.items():
            checks.setdefault((r['sample'], k), {}).setdefault(r['side'], set()).add(s)

    out = []
    out.append('# perf-ab: A = %s, B = %s (%s rounds on %s)' % (meta.get('A'), meta.get('B'), meta.get('rounds'), meta.get('console')))
    if meta.get('A') == meta.get('B'):
        out.append('')
        out.append('A/A run: every difference below is noise; the spreads are the noise floor.')
    counts = {'faster': 0, 'slower': 0, 'within spread': 0, 'too few runs': 0}
    for sample, unit, what in (('ppu-speed-probe', 'ticks', 'min ticks'), ('ppu-codegen-workload', 'us', 'mean work us per frame')):
        a, b = data.get((sample, 'A'), {}), data.get((sample, 'B'), {})
        if not a and not b:
            continue
        out.append('')
        out.append('## %s (%s; lower is better)' % (sample, what))
        out.append('')
        out.append('| metric | A median | B median | B vs A | A range | B range | runs A/B | verdict |')
        out.append('|---|---:|---:|---:|---|---|---|---|')
        for k in list(a) + [k for k in b if k not in a]:
            va, vb = a.get(k, []), b.get(k, [])
            if not va or not vb:
                out.append('| %s | | | | | | %d/%d | missing on one side |' % (k, len(va), len(vb)))
                continue
            ma, mb = statistics.median(va), statistics.median(vb)
            if len(va) < MIN_RUNS or len(vb) < MIN_RUNS:
                verdict = 'too few runs'
            elif max(vb) < min(va):
                verdict = 'faster'
            elif min(vb) > max(va):
                verdict = 'slower'
            else:
                verdict = 'within spread'
            counts[verdict] += 1
            fmt = '%.0f' if unit == 'ticks' else '%.1f'
            out.append('| %s | %s | %s | %+.2f%% | %s..%s | %s..%s | %d/%d | %s |' % (
                k, fmt % ma, fmt % mb, 100.0 * (mb - ma) / ma, fmt % min(va), fmt % max(va),
                fmt % min(vb), fmt % max(vb), len(va), len(vb), verdict))
    mismatches = []
    for (sample, k), sides in sorted(checks.items()):
        alls = set().union(*sides.values())
        if len(alls) > 1:
            mismatches.append('%s %s: A %s, B %s' % (sample, k, sorted(sides.get('A', [])), sorted(sides.get('B', []))))
    out.append('')
    out.append('## Summary')
    out.append('')
    summary = '- faster %d, slower %d, within spread %d' % (counts['faster'], counts['slower'], counts['within spread'])
    if counts['too few runs']:
        summary += ', too few runs %d' % counts['too few runs']
    out.append(summary)
    out.append('- checksums: %s' % ('all equal' if not mismatches else 'DIFFER in %d metric(s)' % len(mismatches)))
    for m in mismatches:
        out.append('  - %s' % m)
    out.append('- runs left out: %d' % len(dropped))
    for d in dropped:
        out.append('  - %s' % d)
    text = '\n'.join(out) + '\n'
    sys.stdout.write(text)
    if md_out:
        open(md_out, 'w', encoding='utf-8', newline='\n').write(text)
    return 1 if mismatches else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
