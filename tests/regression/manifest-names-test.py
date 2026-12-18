#!/usr/bin/env python3
"""Every row of tests/regression/manifest.txt has its own name and its own SELF.

The runner reads the file as CSV after dropping '#' comments and blank lines.
A name listed twice runs twice and counts twice in the results, and its two
result folders overwrite each other; two names for one SELF run one program
twice.  Text check, no build needed.

usage: manifest-names-test.py [MANIFEST]
"""
import collections
import csv
import ntpath
import os
import re
import sys
import tempfile

NAME = re.compile(r'[A-Za-z0-9][A-Za-z0-9._-]*$')


def check(path):
    """-> list of faults in the manifest at path."""
    with open(path, encoding='utf-8', newline='') as f:
        lines = [line for line in f if not re.match(r'\s*(#|$)', line)]
    rows = list(csv.DictReader(lines))
    if not rows or 'name' not in rows[0] or 'relative_self' not in rows[0]:
        return ['no header with name and relative_self, or no rows']
    faults = []
    # The runner works on Windows: names are hashtable keys without case, and
    # SELF paths are files there, so compare both the way Windows does.
    names = collections.defaultdict(list)
    selves = collections.defaultdict(list)
    for number, r in enumerate(rows, 1):
        name, self_path = r.get('name'), r.get('relative_self')
        if not name or not name.strip() or not self_path or not self_path.strip():
            faults.append('row %d has no name or no SELF: %r' % (number, name))
            continue
        if not NAME.match(name):
            faults.append('bad name %r' % name)
        names[name.lower()].append(name)
        selves[ntpath.normcase(ntpath.normpath(self_path))].append(name)
    faults += ['name %s is listed %d times' % (' / '.join(sorted(set(n))), len(n))
               for _, n in sorted(names.items()) if len(n) > 1]
    faults += ['%s is the SELF of %s' % (s, ', '.join(n)) for s, n in sorted(selves.items())
               if len(n) > 1 and len({x.lower() for x in n}) > 1]
    return faults


def self_check():
    """A planted duplicate name and a shared SELF are found; comments and quotes are not rows."""
    with tempfile.TemporaryDirectory() as d:
        path = os.path.join(d, 'm.txt')

        def put(text):
            with open(path, 'w', encoding='utf-8', newline='') as f:
                f.write(text)
        head = 'name,relative_self,timeout_seconds,expected_state,required_tty_regex,forbidden_tty_regex\n'
        good = ('# a-row,x/a.fake.self,60,RAN-CLEAN,OK,FAIL\n'
                'a-row,x/a.fake.self,60,RAN-CLEAN,"1, 2, 3",FAIL\n\n'
                'b-row,x/b.fake.self,60,RAN-CLEAN,OK,FAIL\n')
        put(head + good)
        if check(path):
            return 'a good manifest was refused: %s' % check(path)
        put(head + good + 'a-row,x/a.fake.self,60,RAN-CLEAN,OK,FAIL\n')
        if check(path) != ['name a-row is listed 2 times']:
            return 'a duplicate name was not found: %s' % check(path)
        put(head + good + 'c-row,x/b.fake.self,60,RAN-CLEAN,OK,FAIL\n')
        if check(path) != ['x\\b.fake.self is the SELF of b-row, c-row']:
            return 'a shared SELF was not found: %s' % check(path)
        # Windows: names without case, and one file under several spellings
        put(head + good + 'A-Row,x/c.fake.self,60,RAN-CLEAN,OK,FAIL\n')
        if check(path) != ['name A-Row / a-row is listed 2 times']:
            return 'a name differing only in case was not found: %s' % check(path)
        for spelling in ('X/B.FAKE.SELF', 'x\\b.fake.self', 'x/./b.fake.self', 'x/y/../b.fake.self'):
            put(head + good + 'd-row,%s,60,RAN-CLEAN,OK,FAIL\n' % spelling)
            if check(path) != ['x\\b.fake.self is the SELF of b-row, d-row']:
                return 'SELF %s was not seen as x/b.fake.self: %s' % (spelling, check(path))
        # rows with a field missing or blank are refused, not grouped or sorted
        for row in ('other\n', 'e-row\n', 'e-row,  ,60,RAN-CLEAN,OK,FAIL\n', ' ,x/e.fake.self,60,RAN-CLEAN,OK,FAIL\n'):
            put(head + good + row)
            got = check(path)
            if len(got) != 1 or not got[0].startswith('row 3 has no name or no SELF'):
                return 'row %r was not refused alone: %s' % (row, got)
    return ''


def main():
    path = sys.argv[1] if len(sys.argv) > 1 else os.path.join(
        os.path.dirname(os.path.abspath(__file__)), 'manifest.txt')
    bad = self_check()
    if bad:
        print('manifest-names: FAIL: self-check: ' + bad)
        return 1
    faults = check(path)
    for line in faults:
        print('manifest-names: FAIL: ' + line)
    if faults:
        return 1
    with open(path, encoding='utf-8') as f:
        count = sum(1 for line in f if not re.match(r'\s*(#|$)', line)) - 1
    print('PASS: manifest-names-test (%d rows, every name and SELF once)' % count)
    return 0


if __name__ == '__main__':
    sys.exit(main())
