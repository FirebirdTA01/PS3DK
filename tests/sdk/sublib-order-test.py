#!/usr/bin/env python3
"""The libraries of the SDK are built in an order that works in an empty prefix.

`make -C sdk install-sublibs` builds and installs the directories of SUBLIBS one after
the other.  A library that uses the headers or archives of another one has to come
later.  On a computer with an older SDK these files are there already, so only a build
from nothing (a release) fails; on 2026-12-17 libedge stopped one that way.

Add a line to NEEDS for each new library that uses installed files of another one.
"""
import re
import sys
from pathlib import Path

NEEDS = {
    'libedge': ['libsimdmath', 'libspurs_task', 'libsync'],     # <simdmath/...>; its tasks link with both
    'libm_sysnames': ['libsimdmath'],                           # <simdmath/...>
}


def faults(order):
    out = ['%s is there twice' % lib for lib in sorted(set(order)) if order.count(lib) > 1]
    for library, others in NEEDS.items():
        for name in [library] + others:
            if name not in order:
                out.append('%s is not in SUBLIBS' % name)
        out += ['%s is built before %s' % (library, other) for other in others
                if library in order and other in order and order.index(library) < order.index(other)]
    return out


def main():
    makefile = Path(__file__).resolve().parents[2] / 'sdk' / 'Makefile'
    order = re.search(r'^SUBLIBS\s*:=\s*(.*)$', makefile.read_text(encoding='utf-8'), re.M).group(1).split()
    # Controls: each library at the front must be found, and so must a missing one.
    for library, others in NEEDS.items():
        rest = [lib for lib in order if lib != library]
        if len(faults([library] + rest)) < len(others) or not faults(rest):
            print('FAIL: the check does not find a wrong place of %s' % library)
            return 1
    bad = faults(order)
    for fault in bad:
        print('FAIL: SUBLIBS in sdk/Makefile: ' + fault)
    if not bad:
        print('PASS: %d libraries in an order that works in an empty prefix' % len(order))
    return bool(bad)


if __name__ == '__main__':
    sys.exit(main())
