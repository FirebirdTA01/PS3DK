#!/usr/bin/env python3
"""A compiler wrapper that flips the first R0 write of designated containers.

The mutation sweep passes THIS FILE as the checker's compiler argument, so
every fixture the checker compiles goes through here.  The wrapper runs the
real compiler, then rewrites the --emit-container output when the produced
container's content SHA256 is named in the flip-list file (one hash per line,
set by the sweep through SCHED_FLIP_FILE): that container's first R0-writing
instruction gets its condition test flipped to NVFX_COND_FL.  The real checker
then reads the flipped container, and the sweep requires it to REJECT.

Flipping is matched by CONTENT HASH, not by source stem: the sweep learns
which containers a check's guard actually judges from predication_check's own
guard log (SCHED_GUARD_LOG), so the flip lands on exactly the containers the
guard reads, however the check is driven (.py directly, or a .sh wrapper that
compiles many fixtures but guards only some of them).

This is the mechanism that makes the sweep exercise the ACTUAL checkers
instead of the shared predicate in the abstract: a checker that never runs
its guard cannot reject the flipped container, and the sweep fails.

Only FRAGMENT containers (profile 0x1b5c) are flipped: the card's mutation
surface is the fragment predication guard, and predication_check.mutate()
reads the fragment condition-test field (hw[1] bits 18..20).  A vertex
container passing through here is left byte-identical.
"""
import hashlib
import os
import struct
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import predication_check  # noqa: E402

REAL = os.environ.get('SCHED_REAL_COMPILER') or os.environ.get('RSX_CG_COMPILER')
FP_PROFILE = 0x1B5C


def flip_hashes():
    path = os.environ.get('SCHED_FLIP_FILE')
    if not path:
        return set()
    try:
        text = Path(path).read_text()
    except OSError:
        return set()
    return set(line.strip() for line in text.splitlines() if line.strip())


def record_flip(digest, outcome):
    """Record what THIS wrapper invocation did to a container (mutation-sweep
    accounting, review F2).  When SCHED_FLIP_RESULT is set, append one line
    'digest outcome': 'mutated instruction <n>' when the named container's
    first R0 write was flipped, 'no-r0' when mutate() found no R0 write,
    'unmatched' when the container's hash was not in the flip list.  Inert
    when the variable is unset (normal test runs)."""
    path = os.environ.get('SCHED_FLIP_RESULT')
    if not path:
        return
    try:
        with open(path, 'a', encoding='ascii') as f:
            f.write('%s %s\n' % (digest, outcome))
    except OSError:
        pass


def main(argv):
    if not REAL:
        sys.stderr.write('flip-compiler: SCHED_REAL_COMPILER not set\n')
        return 2
    r = subprocess.run([REAL] + argv, capture_output=True)
    if r.returncode != 0:
        sys.stderr.write(r.stderr.decode(errors='replace'))
        sys.stdout.write(r.stdout.decode(errors='replace'))
        return r.returncode
    hashes = flip_hashes()
    if not hashes:
        sys.stderr.write(r.stderr.decode(errors='replace'))
        sys.stdout.write(r.stdout.decode(errors='replace'))
        return 0
    # Find the --emit-container output and flip it when its content hash matches.
    out = None
    i = 0
    while i < len(argv):
        if argv[i] == '--emit-container' and i + 1 < len(argv):
            out = argv[i + 1]
            i += 1
        i += 1
    if out and Path(out).exists():
        blob = Path(out).read_bytes()
        digest = hashlib.sha256(blob).hexdigest()
        # Record EVERY container the compiler emitted, so the sweep can tell a
        # no-R0 container (proven) from one the compiler never emitted (a
        # check-internal blob): without this, every guarded digest with no flip
        # record looks 'internal' and the whole surface reads as empty.
        record_flip(digest, 'emitted' if digest in hashes else 'unmatched')
        if digest in hashes:
            try:
                mutant, idx = predication_check.mutate(blob)
                Path(out).write_bytes(mutant)
                record_flip(digest, 'mutated instruction %d' % idx)
                sys.stderr.write('flip-compiler: flipped %s instruction %d\n'
                                 % (Path(out).name, idx))
            except SystemExit:
                record_flip(digest, 'no-r0')
                sys.stderr.write('flip-compiler: %s has no R0 write to flip\n'
                                 % Path(out).name)
    sys.stderr.write(r.stderr.decode(errors='replace'))
    sys.stdout.write(r.stdout.decode(errors='replace'))
    return 0


if __name__ == '__main__':
    raise SystemExit(main(sys.argv[1:]))