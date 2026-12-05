"""perf-ab-report-test.py - scripts/perf-ab/report.py on synthetic run dirs.

The stdout lines follow the exact formats ppu-speed-probe and
ppu-codegen-workload print on the console.  Checks: each verdict (faster,
slower, within spread) on a known layout, the B-vs-A percentage, A/A
labelling, a failed or incomplete run left out, and a checksum mismatch
reported with exit 1 (and exit 0 without one).
"""
import os
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
REPORT = os.path.join(ROOT, 'scripts', 'perf-ab', 'report.py')
failures = 0


def check(cond, label):
    global failures
    print('%s %s' % ('ok  ' if cond else 'FAIL', label))
    if not cond:
        failures += 1


def probe_out(ticks, sums):
    lines = ['BENCH compiler=16.1.0 timebase=79800000 runs=7']
    for (name, t) in ticks.items():
        lines.append('BENCH %-14s min %10d med %10d ticks  min_us %9.1f  sum %s stable'
                     % (name, t, t + 1000, t / 79.8, sums.get(name, '6a1b711d')))
    lines.append('BENCH_DONE')
    return '\r\n'.join(lines) + '\r\n'


def wl_out(work, total='0ffa388d', done=True):
    lines = ['WORKLOAD_BEGIN compiler=16.1.0 timebase=79800000 phase_frames=300 rounds=2']
    for (phase, w) in work.items():
        lines.append('WORKLOAD phase=%s frames=598 mean_us=%.1f p50_us=%.1f p99_us=%.1f fps=100.00 '
                     'work_us=%.1f work_fps=%.2f sum=c1809a40' % (phase, w + 100, w + 100, w + 500, w, 1e6 / w))
    lines.append('WORKLOAD_SUM %s' % total)
    if done:
        lines.append('WORKLOAD_DONE')
    return '\n'.join(lines) + '\n'


def make_run(d, a, b, runs):
    """runs: list of (round, side, sample, status, stdout text)."""
    os.makedirs(d)
    open(os.path.join(d, 'run.tsv'), 'w').write('A\t%s\nB\t%s\nrounds\t3\nconsole\t192.0.2.1\n' % (a, b))
    with open(os.path.join(d, 'ledger.tsv'), 'w') as f:
        f.write('round\tlabel\tside\tsample\tstatus\tseconds\tself_sha16\n')
        for (r, side, sample, st, text) in runs:
            f.write('%d\t%s\t%s\t%s\t%d\t10\t0123456789abcdef\n' % (r, a if side == 'A' else b, side, sample, st))
            rd = os.path.join(d, 'r%d-%s-%s' % (r, side, sample))
            os.makedirs(rd)
            open(os.path.join(rd, 'stdout.txt'), 'w', newline='').write(text)


def report(d):
    p = subprocess.run([sys.executable, REPORT, d], capture_output=True, text=True)
    return p.returncode, p.stdout


def row(text, metric):
    for line in text.splitlines():
        if line.startswith('| %s |' % metric):
            return [c.strip() for c in line.strip('|').split('|')]
    return None


with tempfile.TemporaryDirectory() as tmp:
    # A: kernel "fast" 1000/1010/1020, B 900/905/910 -> faster (-10.40%? median 1010 -> 905)
    # kernel "slow" A 500/505/510, B 600/601/602 -> slower; kernel "same" overlaps.
    A = [{'fast': 1000, 'slow': 500, 'same': 2000}, {'fast': 1010, 'slow': 505, 'same': 2010}, {'fast': 1020, 'slow': 510, 'same': 2020}]
    B = [{'fast': 900, 'slow': 600, 'same': 2005}, {'fast': 905, 'slow': 601, 'same': 2015}, {'fast': 910, 'slow': 602, 'same': 2025}]
    WA = [{'parse': 9500.0}, {'parse': 9510.0}, {'parse': 9520.0}]
    WB = [{'parse': 9400.0}, {'parse': 9405.0}, {'parse': 9410.0}]
    runs = []
    for i in range(3):
        runs.append((i + 1, 'A', 'ppu-speed-probe', 0, probe_out(A[i], {})))
        runs.append((i + 1, 'B', 'ppu-speed-probe', 0, probe_out(B[i], {})))
        runs.append((i + 1, 'A', 'ppu-codegen-workload', 0, wl_out(WA[i])))
        runs.append((i + 1, 'B', 'ppu-codegen-workload', 0, wl_out(WB[i])))
    # A fourth round: B failed outright, A finished but its output is cut short.
    runs.append((4, 'B', 'ppu-speed-probe', 124, probe_out({'fast': 1, 'slow': 1, 'same': 1}, {})))
    runs.append((4, 'A', 'ppu-codegen-workload', 0, wl_out({'parse': 1.0}, done=False)))
    d = os.path.join(tmp, 'ab')
    make_run(d, 'base', 'cand', runs)
    rc, out = report(d)
    check(rc == 0, 'equal checksums: exit 0 (got %d)' % rc)
    r = row(out, 'fast')
    check(r is not None and r[1] == '1010' and r[2] == '905' and r[3] == '-10.40%' and r[7] == 'faster',
          'fast kernel: medians 1010/905, -10.40%%, faster (%s)' % r)
    r = row(out, 'slow')
    check(r is not None and r[3] == '+19.01%' and r[7] == 'slower', 'slow kernel: +19.01%%, slower (%s)' % r)
    r = row(out, 'same')
    check(r is not None and r[7] == 'within spread', 'overlapping kernel: within spread (%s)' % r)
    r = row(out, 'parse')
    check(r is not None and r[1] == '9510.0' and r[2] == '9405.0' and r[7] == 'faster' and r[6] == '3/3',
          'workload phase uses work_us, incomplete run left out: 9510.0/9405.0, 3/3, faster (%s)' % r)
    check('- faster 2, slower 1, within spread 1' in out, 'summary counts')
    check('- runs left out: 2' in out and 'status 124' in out and 'output incomplete' in out,
          'failed and incomplete runs listed as left out')
    check('A/A run' not in out, 'A/B run is not labelled A/A')

    # Checksum mismatch on one kernel, and an A/A label.
    runs = [(1, 'A', 'ppu-speed-probe', 0, probe_out({'k': 100}, {'k': 'aaaaaaaa'})),
            (1, 'B', 'ppu-speed-probe', 0, probe_out({'k': 100}, {'k': 'bbbbbbbb'}))]
    d = os.path.join(tmp, 'mismatch')
    make_run(d, 'same', 'same', runs)
    rc, out = report(d)
    check(rc == 1, 'checksum mismatch: exit 1 (got %d)' % rc)
    check('checksums: DIFFER in 1 metric(s)' in out and "ppu-speed-probe k: A ['aaaaaaaa'], B ['bbbbbbbb']" in out,
          'mismatch named with both checksums')
    check('A/A run' in out, 'A/A run labelled')

    # A workload total that differs is a mismatch too.
    runs = [(1, 'A', 'ppu-codegen-workload', 0, wl_out({'parse': 9000.0}, total='11111111')),
            (1, 'B', 'ppu-codegen-workload', 0, wl_out({'parse': 9000.0}, total='22222222'))]
    d = os.path.join(tmp, 'total')
    make_run(d, 'base', 'cand', runs)
    rc, out = report(d)
    check(rc == 1 and 'ppu-codegen-workload (total)' in out, 'workload total mismatch: exit 1, named')

    # One run per side: a single-point range says nothing about noise, so
    # even a large difference gets no faster/slower verdict.
    runs = [(1, 'A', 'ppu-speed-probe', 0, probe_out({'k': 1000}, {})),
            (1, 'B', 'ppu-speed-probe', 0, probe_out({'k': 900}, {}))]
    d = os.path.join(tmp, 'oneround')
    make_run(d, 'base', 'cand', runs)
    rc, out = report(d)
    r = row(out, 'k')
    check(rc == 0 and r is not None and r[3] == '-10.00%' and r[7] == 'too few runs',
          'one run per side: -10.00%%, too few runs (%s)' % r)
    check('- faster 0, slower 0, within spread 0, too few runs 1' in out, 'one-run summary counts')

    # The threshold is three good runs per side: 2/2 gives no verdict, nor
    # does 3/2 after a failed B run; 3/3 keeps the verdict.
    def boundary(name, na, nb, drop_b=False):
        runs = [(i + 1, 'A', 'ppu-speed-probe', 0, probe_out({'k': 1001 + i}, {})) for i in range(na)]
        runs += [(i + 1, 'B', 'ppu-speed-probe', 0, probe_out({'k': 901 + i}, {})) for i in range(nb)]
        if drop_b:
            runs.append((nb + 1, 'B', 'ppu-speed-probe', 124, probe_out({'k': 1}, {})))
        d = os.path.join(tmp, name)
        make_run(d, 'base', 'cand', runs)
        return report(d)
    rc, out = boundary('two-two', 2, 2)
    r = row(out, 'k')
    check(rc == 0 and r is not None and r[6] == '2/2' and r[7] == 'too few runs', '2/2 runs: too few runs (%s)' % r)
    rc, out = boundary('three-two', 3, 2, drop_b=True)
    r = row(out, 'k')
    check(rc == 0 and r is not None and r[6] == '3/2' and r[7] == 'too few runs' and '- runs left out: 1' in out,
          '3/2 after a dropped B run: too few runs, drop listed (%s)' % r)
    rc, out = boundary('three-three', 3, 3)
    r = row(out, 'k')
    check(rc == 0 and r is not None and r[6] == '3/3' and r[7] == 'faster', '3/3 runs: faster (%s)' % r)

print('perf-ab-report: %s (%d failure(s))' % ('PASS' if not failures else 'FAIL', failures))
sys.exit(1 if failures else 0)
