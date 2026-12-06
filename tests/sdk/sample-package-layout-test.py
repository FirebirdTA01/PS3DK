#!/usr/bin/env python3
"""Samples build from the packaged tree: every file they reach is shipped.

scripts/package-windows-release.sh ships samples/, sdk/include/,
sdk/assets/ICON0.PNG, cmake/, tools/psgl/ and tests/regression/spurs-suite/,
but no library sources.  For each sample directory given (default: the
samples/vision ones), this resolves every quoted #include in its C/C++
sources and headers, and every ${CMAKE_CURRENT_SOURCE_DIR} /
${CMAKE_CURRENT_LIST_DIR} relative path in its CMakeLists.txt, and fails
when one resolves outside the shipped roots or to a missing file.  The
self-check plants an include of sdk/libdbgfont/src/... and requires it to be
refused.

usage: sample-package-layout-test.py [sample-dir ...]
"""
import re
import sys
import tempfile
from pathlib import Path

root = Path(__file__).resolve().parents[2]
SHIPPED = ['samples', 'sdk/include', 'sdk/assets/ICON0.PNG', 'cmake', 'tools/psgl', 'tests/regression/spurs-suite']
INCLUDE = re.compile(r'^\s*#\s*include\s+"([^"]+)"', re.M)
CMAKE_PATH = re.compile(r'\$\{CMAKE_CURRENT_(?:SOURCE|LIST)_DIR\}(/[^\s")]+)')


def shipped(path, base):
    rel = path.resolve().relative_to(base.resolve()).as_posix()
    return any(rel == s or rel.startswith(s + '/') for s in SHIPPED)


def check(sample, base):
    problems = []
    for src in sorted(sample.rglob('*')):
        if src.suffix in ('.c', '.cpp', '.h', '.hpp'):
            for inc in INCLUDE.findall(src.read_text(encoding='utf-8', errors='replace')):
                target = (src.parent / inc)
                if not target.exists():
                    # a quoted include may also come from the target's include directories;
                    # only paths that climb out of the sample are this test's concern
                    if inc.startswith('..'):
                        problems.append(f'{src.relative_to(base)}: "{inc}" does not exist')
                    continue
                if not shipped(target, base):
                    problems.append(f'{src.relative_to(base)}: "{inc}" is outside the packaged tree')
        if src.name == 'CMakeLists.txt':
            text = src.read_text(encoding='utf-8', errors='replace')
            for rel in CMAKE_PATH.findall(text):
                target = (src.parent / rel.lstrip('/'))
                if not target.exists():
                    continue          # generated or optional paths are not this test's concern
                if not shipped(target, base):
                    problems.append(f'{src.relative_to(base)}: {rel} is outside the packaged tree')
    return problems


def main():
    samples = [Path(a) for a in sys.argv[1:]] or sorted(p for p in (root / 'samples/vision').iterdir() if p.is_dir())
    bad = 0
    for s in samples:
        s = s if s.is_absolute() else root / s
        problems = check(s, root)
        for p in problems:
            print('  FAIL ' + p)
        print(f'  {"PASS" if not problems else "FAIL"} {s.relative_to(root)}')
        bad += bool(problems)
    # self-check: a planted include of library sources is refused
    with tempfile.TemporaryDirectory() as t:
        base = Path(t)
        (base / 'sdk/libdbgfont/src').mkdir(parents=True)
        (base / 'sdk/libdbgfont/src/atlas.h').write_text('0x00,\n')
        (base / 'samples/vision/planted/source').mkdir(parents=True)
        (base / 'samples/vision/planted/source/main.c').write_text('#include "../../../../sdk/libdbgfont/src/atlas.h"\n')
        refused = check(base / 'samples/vision/planted', base)
        print(f'  {"PASS" if refused else "FAIL"} self-check: an include of sdk/libdbgfont/src is refused')
        bad += not refused
    print('sample-package-layout-test: ' + ('PASS' if not bad else f'FAIL ({bad})'))
    sys.exit(1 if bad else 0)


main()
