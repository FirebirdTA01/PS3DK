#!/usr/bin/env python3
"""samples/<group>/README.md indexes every sample of its group.

A *sample* is a directory directly under samples/<group>/ that carries its
own CMakeLists.txt (PSL1GHT ports live at samples/PSL1GHT/<cat>/<name> and
are outside this check; they are not in samples/<group>/).  Every
samples/<group>/README.md must list each of its samples exactly once and
nothing else: a table row (or rows) whose name does not match a sample
directory is a stale row, and a sample directory with no row is a missing
row.  All ``| Sample | `` tables in the README are read, so groups that
split their samples across two tables are covered too.

usage: sample-readme-index-test.py [group-dir ...]
"""
import re
import sys
import tempfile
from pathlib import Path

root = Path(__file__).resolve().parents[2]
HEADER = re.compile(r'^\s*\|\s*Sample\s*\|')
SEPARATOR = re.compile(r'^\s*\|[\s\-:|]+\|')


def name(cell):
    """The sample name in a table row's first cell: take the link text of
    [name](...), strip surrounding backticks and surrounding emphasis."""
    cell = cell.strip()
    m = re.search(r'\[([^\]]+)\]', cell)
    if m:
        cell = m.group(1).strip()
    if len(cell) >= 2 and cell.startswith('`') and cell.endswith('`'):
        cell = cell[1:-1].strip()
    if len(cell) >= 2 and cell.startswith('*') and cell.endswith('*'):
        cell = cell[1:-1].strip()
    return cell


def table_names(text):
    """Every first cell of every ``| Sample |`` data row, in order."""
    rows = []
    in_table = False
    for line in text.splitlines():
        if HEADER.match(line):
            in_table = True
            continue
        if not in_table:
            continue
        if not line.strip().startswith('|'):
            in_table = False
            continue
        if SEPARATOR.match(line):
            continue
        cells = [c for c in line.strip().strip('|').split('|')]
        if cells and cells[0].strip():
            rows.append(name(cells[0]))
    return rows


def sample_dirs(group):
    return sorted(d.name for d in group.iterdir()
                  if d.is_dir() and (d / 'CMakeLists.txt').is_file())


def check(group, base):
    """Findings for one group: stale rows (named but not a sample dir),
    missing samples (a sample dir with no row), and duplicate rows."""
    problems = []
    readme = group / 'README.md'
    if not readme.is_file():
        if sample_dirs(group):
            problems.append(f'{group.relative_to(base)}: has samples but no README.md index table')
        return problems
    present = sample_dirs(group)
    rows = table_names(readme.read_text(encoding='utf-8'))
    counts = {}
    for r in rows:
        counts[r] = counts.get(r, 0) + 1
    for r in counts:
        if counts[r] > 1:
            problems.append(f'{group.relative_to(base)}/README.md: "{r}" is listed {counts[r]} times')
        elif r not in present:
            problems.append(f'{group.relative_to(base)}/README.md: row "{r}" names no sample directory')
    rowset = set(rows)
    for d in present:
        if d not in rowset:
            problems.append(f'{group.relative_to(base)}/README.md: sample "{d}" has no row')
    return problems


def default_groups():
    return sorted(
        p for p in (root / 'samples').iterdir()
        if p.is_dir() and p.name != 'PSL1GHT')


def planted(base):
    """Self-checks in a planted samples tree: a group whose README omits a
    sample must fail, a group whose README names a directory that is not a
    sample must fail, and a group whose README lists each sample exactly
    once must pass.  Returns a list of (label, ok) pairs."""
    # group with two samples, README lists only one (a missing row)
    g = base / 'samples/viz'
    (g / 'alpha').mkdir(parents=True)
    (g / 'alpha').rglob('*')  # no-op; layout already created
    (g / 'alpha/CMakeLists.txt').write_text('project(alpha)\n')
    (g / 'beta').mkdir()
    (g / 'beta/CMakeLists.txt').write_text('project(beta)\n')
    (g / 'README.md').write_text(
        '# viz/\n\n| Sample | Validates |\n|---|---|\n'
        '| `alpha` | the only listed sample |\n')
    missing = check(g, base)
    # group with one sample, README names a ghost too (a stale row)
    g = base / 'samples/ghost'
    (g / 'real').mkdir(parents=True)
    (g / 'real/CMakeLists.txt').write_text('project(real)\n')
    (g / 'README.md').write_text(
        '# ghost/\n\n| Sample | Validates |\n|---|---|\n'
        '| `real` | a real sample |\n'
        '| `gone` | a directory that no longer exists |\n')
    stale = check(g, base)
    # group whose README lists each sample exactly once (a pass)
    g = base / 'samples/ok'
    (g / 'only').mkdir(parents=True)
    (g / 'only/CMakeLists.txt').write_text('project(only)\n')
    (g / 'README.md').write_text(
        '# ok/\n\n| Sample | Validates |\n|---|---|\n'
        '| `only` | the one sample |\n')
    ok = check(g, base) == []
    # a duplicate row is refused
    g = base / 'samples/dup'
    (g / 'only').mkdir(parents=True)
    (g / 'only/CMakeLists.txt').write_text('project(only)\n')
    (g / 'README.md').write_text(
        '# dup/\n\n| Sample | Validates |\n|---|---|\n'
        '| `only` | first |\n| `only` | again |\n')
    dup = check(g, base)
    return [
        ('a group README that omits a sample is refused', bool(missing)),
        ('a group README that names a non-sample directory is refused', bool(stale)),
        ('a group README that lists each sample exactly once passes', ok),
        ('a duplicate row in a group README is refused', bool(dup)),
    ]


def main():
    bad = 0
    groups = [Path(a) for a in sys.argv[1:]] or default_groups()
    for g in groups:
        g = g if g.is_absolute() else root / g
        problems = check(g, root)
        for p in problems:
            print('  FAIL ' + p)
        print(f'  {"PASS" if not problems else "FAIL"} {g.relative_to(root)}')
        bad += bool(problems)
    with tempfile.TemporaryDirectory() as t:
        for label, ok in planted(Path(t)):
            print(f'  {"PASS" if ok else "FAIL"} self-check: {label}')
            bad += not ok
    print('sample-readme-index-test: ' + ('PASS' if not bad else f'FAIL ({bad})'))
    sys.exit(1 if bad else 0)


main()
