"""Mutation sweep: run the ACTUAL predication guards over mutated real outputs.

The review method (card t_86f6abc8, following #394-#396): a mutant that
escapes means a container a wired checker judges never reaches its guard -
the hollow shape this audit is about.  This sweep does NOT test the shared
predicate in the abstract.  For every guard-wired check it:

  1. builds that check's REAL fixtures with the REAL compiler, exactly as the
     check's own test row does;
  2. learns which containers the check's guard actually JUDGES, from
     predication_check's own guard log (SCHED_GUARD_LOG): the guard appends
     the content SHA256 of every container it reads, so the sweep flips
     exactly those, however the check is driven (.py directly, or a .sh
     wrapper that compiles many fixtures but guards only some);
  3. takes ONE guarded container at a time and flips ONLY that container's
     first R0 write to NVFX_COND_FL (predication_check.mutate), leaving every
     other container byte-identical;
  4. runs the ACTUAL check/test script on that mutated input and REQUIRES it
     to fail with predication_check's reason.  A check that passes on a
     mutant is an escape.

Counting rules (director, 2026-12-12; review corrections, PR #440):
  - a flipped container with NO R0 write cannot be mutated; it is counted and
    printed as PROVEN-NO-R0 (the flip wrapper proved mutate() found no R0
    write), never as an escape;
  - a guarded digest the compiler NEVER EMITTED (a check-internal control
    blob, e.g. a COND_FL control generated inside the checker) is reported as
    INTERNAL and excluded from the pins - it is not a mutation surface;
  - a digest the wrapper PROVED mutated but the check still passed on is an
    ESCAPE (sweep failure); a rejection for any reason other than
    predication_check's reason is a WRONG-REASON failure - neither satisfies
    the mutation pin;
  - a check whose whole mutation surface is empty (no proven mutation at all)
    is an ERROR, not a pass - a sweep that mutates nothing must not go green;
  - per-check mutated-container counts are PINNED (MUTATED_COUNTS below), so a
    fixture that silently shrinks is caught; --write-pins emits the HONEST
    mutated counts (not the guarded-blob count);
  - for 'all', discovery must be nonempty AND its name set must equal the
    pin-key set exactly: a missing or extra check is a failure, so a
    disappearing check cannot bypass the pins.

Two CI self-controls prove the sweep can fail, each asserting an exact exit
code of 1: a check stubbed to always pass must make the sweep FAIL (exit 1),
and a compiler that always fails must make the check fail (the sweep reports
the red baseline and exits 1).  Two more prove discovery cannot be bypassed:
a mocked discovery of one name, and of no names, must each make 'all' exit 1.

Discovery is self-detecting: a check is a guard row if its source names
predication_check.  The sweep scans the working tree for that reference, so
the same file behaves correctly on every branch with no edits.  Test harnesses
that merely shell out to predication_check as a tool are not checks and are
excluded by name (HARNESS exclusion list below).

Usage: python3 mutation-sweep.py [all|<name>|controls|<control-name>]
       python3 mutation-sweep.py            # every guard-wired check
       python3 mutation-sweep.py all
       python3 mutation-sweep.py controls   # the two CI self-controls
       python3 mutation-sweep.py <name>     # one check, by file name
"""
import builtins
import hashlib
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]
sys.path.insert(0, str(HERE))
import predication_check  # noqa: E402

COMPILER = os.environ.get('RSX_CG_COMPILER', '/tmp/rsxbuild/rsx-cg-compiler')
FLIP_COMPILER = HERE / 'flip-compiler.py'

# predication_check's own reason string, the one the mutated container must be
# rejected FOR.  A check that fails for any other reason has not run its guard.
REASON = 'condition test 0 (not TR): a predicated write'

# The exception type a Python check raises to END the process when the guard
# fires: every wired guard row ends the run with a bare `assert` (AssertionError)
# or predication_check's fail callback (also AssertionError); the checks that
# raise ValueError/Unmodelled instead are listed here explicitly.  A catch must
# see THIS type in the final exception line, not just the reason text: a
# successful control that prints the reason, an INFO line, or a traceback source
# line containing it must not turn an unrelated failure into a catch.  Checks
# that CATCH their own exceptions and print a 'FAIL: ...' line have no type in
# the final line; for them the reason text alone is the diagnostic.
ACCEPTED_EXCEPTION_TYPES = {
    'entry_sampler_check.py': ('ValueError',),
    'sampler_binding_check.py': ('AssertionError',),
    'tex1d_check.py': ('ValueError',),
    'insert_lane_check.py': ('Unmodelled',),
    'sampler_array_check.py': ('AssertionError',),
}

# Per-check list of rejection reasons a PROVEN mutation may legitimately produce
# (review, 2026-12-12): a catch requires ALL of - the flip record says mutated
# for that digest; the clean baseline run of the same check passes; the mutant
# run exits exactly 1; and its first failure message matches one of these.
# Anything else (another message, another exit code, timeout, a traceback of a
# different type) stays WRONG-REASON and fails the sweep.  Each entry names the
# assert line that produces it, so a stale entry is visible in review.
ACCEPTED_REASONS = {
    'entry_array_value_check.py': [
        # rect_matrix_check.py:95 raise AssertionError('unexpected predicated
        # arithmetic') - execute_fp rejects a predicated arithmetic instruction
        # before the check's own predication guard (entry_array_value_check.py:34)
        # runs; the mutant IS caught, for a reason this executor states first.
        'unexpected predicated arithmetic',
    ],
    'nested_struct_check.py': [
        # nested_struct_check.py:328 assert w11 == w11_twin
        # ("both_nested_unwritten_float ucode differs from flat twin") and
        # nested_struct_check.py:358 assert w12 == w12_twin
        # ("nested_half ucode differs from flat twin"): the twin-equality assert
        # fires on the mutated container before check_fp_predication runs.
        'ucode differs from flat twin',
        REASON,
    ],
}

# Pinned per-check mutated-container counts: the number of DISTINCT guarded
# containers each check must have mutated (caught) in a green run.  A fixture
# that silently shrinks drops a count and fails the sweep.  Bootstrap with
# `python3 mutation-sweep.py --write-pins` after a green run.
MUTATED_COUNTS = {
    'computed-lane-insert-test.sh': 1,
    'const-division-fold-test.sh': 6,
    'dead-texture-check.py': 4,
    'depth-export-test.sh': 2,
    'direct-sqrt-test.sh': 1,
    'divr-opcode-test.sh': 1,
    'dot-width-test.sh': 1,
    'entry_array_value_check.py': 17,
    'entry_sampler_check.py': 10,
    'generic_sampler_check.py': 13,
    'half-precision-test.sh': 1,
    'insert_lane_check.py': 1,
    'literal-const-dedup-test.sh': 15,
    'mrt_output_check.py': 23,
    'nested_struct_check.py': 8,
    'pow_constant_check.py': 14,
    'sampler_array_check.py': 20,
    'sampler_binding_check.py': 19,
    'stdlib-bucket-c-test.sh': 2,
    'struct_field_update_check.py': 22,
    'tex1d_check.py': 22,
    'user-function-inline-control-flow-test.sh': 2,
    'vecinsert_chain_check.py': 6,
}

# Pinned per-check by-design container counts: containers the check's OWN marker
# names as predicated by design (SCHED_BY_DESIGN_LOG).  They are not mutation
# targets (the flip cannot change a fixture the check requires to be predicated),
# so they count as neither caught nor failed - but the count is pinned, so a
# fixture that silently becomes by-design (or stops being) is caught.
BY_DESIGN_COUNTS = {
    'dead-texture-check.py': 1,
}

# Test harnesses that name predication_check but are not guard checks: they
# shell out to it as a tool over hundreds of fixtures, so sweeping them is not
# the card's mutation surface.  Excluded by name.
HARNESS = {'fp-sources-test.sh'}

# Wired .py checks that are LIBRARIES or take a non-compiler argv[1]: they
# cannot be driven by passing the flip wrapper as argv[1].  Each maps to the
# runnable driver (a .sh taking $1=compiler, or a .py taking compiler as
# argv[1]) that actually runs the guard.  The sweep drives the DRIVER; the
# guard log still attributes every container to the wired check's name.
DRIVER = {
    # entry_array_value_check.py is a library (check(compile_one)); its
    # runnable entry is member_array_store_check.py (argv[1]=compiler).
    'entry_array_value_check.py': ['bash', 'member-array-store-test.sh'],
    # insert_lane_check.py's argv[1] is a decoded-ucode FILE, not a compiler;
    # insert-lane-of-vector-test.sh compiles then feeds the output.
    'insert_lane_check.py': ['bash', 'insert-lane-of-vector-test.sh'],
    # pow_constant_check.py's argv[1] is a WORK DIR; the .sh driver compiles.
    'pow_constant_check.py': ['bash', 'pow-constant-exponent-test.sh'],
}


# ---------------------------------------------------------------------------
# Discovery: which check scripts on THIS branch reference the guard?
def wired_checks():
    """Every check/shell row in tests/shader-compiler whose source names
    predication_check.  These are the guard rows; a check that does not name
    the module is not wired on this branch and is not swept.  Harnesses are
    excluded by name (HARNESS)."""
    found = []
    for path in sorted(HERE.glob('*')):
        if path.suffix not in ('.py', '.sh'):
            continue
        if path.name in ('predication_check.py', 'mutation-sweep.py',
                         'flip-compiler.py', 'fp_sources.py'):
            continue
        if path.name in HARNESS:
            continue
        try:
            text = path.read_text(encoding='utf-8', errors='replace')
        except OSError:
            continue
        if 'predication_check' in text or 'predication-check' in text:
            found.append(path.name)
    found.sort()
    return found


# ---------------------------------------------------------------------------
# The command line that runs one check.  The sweep passes the flip wrapper as
# the check's compiler argument ($1 for .sh rows, argv[1] for .py rows that
# take a compiler), so every fixture the check compiles goes through the flip
# wrapper.  Checks that cannot be driven that way (libraries, file/work-dir
# argv[1]) are driven through their entry in DRIVER.
def check_argv(name):
    if name in DRIVER:
        parts = DRIVER[name]
        if parts[0] == 'bash':
            return ['bash', str(HERE / parts[1]), str(FLIP_COMPILER.resolve())]
        return [sys.executable, str(HERE / parts[1]), str(FLIP_COMPILER.resolve())]
    if name.endswith('-test.sh'):
        return ['bash', str(HERE / name), str(FLIP_COMPILER.resolve())]
    return [sys.executable, str(HERE / name), str(FLIP_COMPILER.resolve())]


def sweep_env(flip_hashes, guard_log, by_design_log=None):
    env = dict(os.environ)
    env['SCHED_REAL_COMPILER'] = COMPILER
    env['RSX_CG_COMPILER'] = COMPILER
    env['PYTHON'] = sys.executable
    if flip_hashes:
        fd, path = tempfile.mkstemp(prefix='sched-flip-')
        with os.fdopen(fd, 'w') as f:
            f.write('\n'.join(sorted(flip_hashes)) + '\n')
        env['SCHED_FLIP_FILE'] = path
    else:
        env.pop('SCHED_FLIP_FILE', None)
    if guard_log:
        env['SCHED_GUARD_LOG'] = guard_log
    else:
        env.pop('SCHED_GUARD_LOG', None)
    if by_design_log:
        env['SCHED_BY_DESIGN_LOG'] = by_design_log
    else:
        env.pop('SCHED_BY_DESIGN_LOG', None)
    return env


def run(argv, env, timeout=1800):
    try:
        r = subprocess.run(argv, capture_output=True, text=True, timeout=timeout, env=env)
    except subprocess.TimeoutExpired:
        return 124, 'TIMEOUT'
    return r.returncode, (r.stdout or '') + (r.stderr or '')


def read_log(path):
    try:
        return [line.strip() for line in Path(path).read_text().splitlines() if line.strip()]
    except OSError:
        return []


# ---------------------------------------------------------------------------
# failure_lines: the ONE diagnostic that ended the child.  A catch is matched
# against that line only, not against any substring of the output (PR #440
# review, review 2026-12-13): a successful control printing predication_check's
# reason, an INFO line or a traceback source line containing it must not turn an
# unrelated failure into a catch.
#
# For a Python traceback: the LAST non-empty unindented line after the LAST
# "Traceback (most recent call last):" marker - the line that ended the run -
# whatever its form (a bare exception name, "Name: message", or anything
# else).  Once a traceback is present, earlier FAIL lines are NEVER the
# diagnostic.  Otherwise: the LAST unindented FAIL-prefixed line (the .sh
# rows' fail() and predication_check's own CLI failure form).  None when
# neither is present.
TRACEBACK_MARKER = 'Traceback (most recent call last):'
# The exception name at the head of a final traceback line, in any form:
# 'Name: message', a bare 'Name' (end of line), or 'Name: ' (empty message).
# A name counts as an exception type when it is a Python builtin exception (see
# EXCEPTION_TYPES) or ends in Error/Exception; 'FAIL:' is not, so a line whose
# head is the FAIL prefix is untyped and accepted on the reason alone.
FINAL_EXCEPTION = re.compile(r'^([A-Za-z_][A-Za-z0-9_.]*)(?:: |$)')
# The exception type embedded in a 'FAIL: <case>: <Type>: <reason>' summary
# line (the checks that catch their own exceptions print it mid-line).
EMBEDDED_EXCEPTION = re.compile(r'\b([A-Za-z_][A-Za-z0-9_.]*)[: ]')
FAIL_PREFIX = 'FAIL'

# Every builtin exception NAME (a builtin exception CLASS may also be spelled
# with a dotted prefix, e.g. 'builtins.StopIteration'; the name part is what
# the diagnostic carries).
EXCEPTION_TYPES = {name for name, value in vars(builtins).items()
                   if isinstance(value, type) and issubclass(value, BaseException)}


def _is_exception_type(name):
    """True when `name` names a Python exception: a builtin exception name, or
    any name ending in Error/Exception."""
    if name in EXCEPTION_TYPES:
        return True
    return name.endswith(('Error', 'Exception'))


def failure_lines(out):
    """The ONE diagnostic that ended the child, or [].

    A Python traceback ends with an unindented final line after the LAST
    'Traceback (most recent call last):' - that line IS the child's failure
    diagnostic, whatever its form (a bare exception name, 'Name: message' or
    anything else); the indented source lines above it are not.  Once a
    traceback is present, earlier FAIL lines are never the diagnostic.
    Otherwise: the LAST unindented FAIL-prefixed line (the .sh rows' fail()
    and predication_check's own CLI failure form).  Only that one line is
    matched against the accepted reasons: an earlier FAIL line, an INFO line or
    a traceback source line containing the reason never turns an unrelated
    failure into a catch (PR #440 review, review 2026-12-13)."""
    lines = out.splitlines()
    last_tb = -1
    for i, line in enumerate(lines):
        if TRACEBACK_MARKER in line and not line.startswith((' ', '\t')):
            last_tb = i
    if last_tb >= 0:
        for line in reversed(lines[last_tb + 1:]):
            if line.strip() and not line.startswith((' ', '\t')):
                return [line]
        return []
    for line in reversed(lines):
        if line.startswith(FAIL_PREFIX) and not line.startswith((' ', '\t')):
            return [line]
    return []


def reason_matched(out, name, accepted):
    """True when the child's ENDING diagnostic is an accepted rejection.

    failure_lines() returns the ONE line that ended the check; the reason and
    the check's pinned exception type must both be in THAT line (PR #440
    review): an earlier FAIL line, an INFO line or a traceback source line
    containing the reason never turns an unrelated failure into a catch."""
    failures = failure_lines(out)
    if not failures:
        return False
    reasons = [REASON] + list(accepted)
    if not any(r in fl for r in reasons for fl in failures):
        return False
    # The exception-type rule: when the child's ending diagnostic carries an
    # exception type (a traceback's final 'Type: message' line or bare 'Type'
    # line, or a caught exception printed mid-line in a 'FAIL: <case>: <Type>:
    # <reason>' summary), the type must be one the check pins.  A name counts
    # as an exception type when it is a Python builtin exception or ends in
    # Error/Exception; 'FAIL:' is not, so a line whose heads are all non-exception
    # names stays untyped and is accepted on the reason alone.
    expected = ACCEPTED_EXCEPTION_TYPES.get(name, ('AssertionError',))
    for fl in failures:
        type_name = None
        m = FINAL_EXCEPTION.match(fl)
        if m is not None and _is_exception_type(m.group(1)):
            type_name = m.group(1)
        else:
            for cand in EMBEDDED_EXCEPTION.finditer(fl):
                if _is_exception_type(cand.group(1)):
                    type_name = cand.group(1)
                    break
        if type_name is not None:
            if not any(t == type_name for t in expected):
                return False
            break
    return True


# ---------------------------------------------------------------------------
# The per-container mutation the card requires.  For each check:
#   - the sweep runs the check once with NO flip: this is the BASELINE, and it
#     must PASS (a red baseline cannot tell a hollow guard from a broken one);
#     the guard log records every container the check's guard judges;
#   - then, for each DISTINCT guarded container, the sweep runs the check with
#     ONLY that container's hash in the flip list, and requires the check to
#     fail for predication_check's reason.
#
# Outcome accounting (review F1/F2): a rerun is classified by PROOF, not by
# the exit code alone.  The flip wrapper records (SCHED_FLIP_RESULT) what it
# did to each container whose bytes it emitted: 'mutated instruction N',
# 'no-r0', or 'unmatched'.  A guarded digest with no flip record at all was
# never emitted by the compiler - a check-internal blob (the checker's own
# COND_FL control) - and is counted INTERNAL, excluded from the pins.  Only a
# PROVEN mutation counts toward the pin; a proven-mutated container the check
# passes on is an ESCAPE, and a rejection for any reason other than
# predication_check's is a WRONG-REASON failure.
def sweep_one(name, by_design_list=None):
    with tempfile.TemporaryDirectory(prefix='sched-sweep-') as tmp:
        # Baseline: no flip, guard logging on.  Collect the guarded containers.
        guard_log = Path(tmp) / (name + '.guardlog')
        by_design_log = Path(tmp) / (name + '.bydesign')
        rc, out = run(check_argv(name), sweep_env(set(), str(guard_log),
                                                  str(by_design_log)))
        if rc != 0:
            print('SWEEP FAILURE: %s: baseline FAILED (rc=%d) - a red baseline cannot tell a hollow guard from a broken one:\n%s'
                  % (name, rc, out[-1200:]))
            return 1
        guarded = sorted(set(read_log(guard_log)))
        if not guarded:
            print('SWEEP ERROR: %s: the guard judged NO container - the check has no mutation surface on this branch (a sweep that mutates nothing must not go green)' % name)
            return 1
        # Containers the check's OWN marker names as predicated by design
        # (SCHED_BY_DESIGN_LOG).  A by-design fixture is required to be
        # predicated, so flipping its first R0 write cannot change the verdict:
        # it is not a mutation target.  Keyed by digest, never guessed.
        by_design = set(read_log(by_design_log)) if by_design_log.exists() else set()
        if by_design_list is not None:
            # Control override: the caller supplies the by-design digest set.
            by_design = set(by_design_list)

        mutated = 0
        proven_no_r0 = 0
        internal = 0
        by_design_count = 0
        failures = 0
        accepted = ACCEPTED_REASONS.get(name, [])
        for digest in guarded:
            flip_result = Path(tmp) / (name + '.flipresult')
            flip_result.unlink(missing_ok=True)  # fresh record per iteration
            env = sweep_env({digest}, None)
            env['SCHED_FLIP_RESULT'] = str(flip_result)
            rc, out = run(check_argv(name), env)
            # record_flip writes '<digest> <outcome>' lines; classify on the
            # outcome part, not the whole line.
            outcomes = set(line.split(' ', 1)[1] if ' ' in line else line
                          for line in read_log(flip_result))
            if any(o.startswith('mutated instruction ') for o in outcomes):
                # The wrapper PROVED it flipped this container's first R0 write.
                if digest in by_design:
                    # The check's own marker says this container is predicated
                    # by design: the flip is a structural no-op for its
                    # contract.  Counted, printed, never an escape - and never
                    # a catch either: a by-design container is not a mutation
                    # target, whatever the check does with it (the control
                    # proves the classifier cannot hide a real target behind
                    # this marker).
                    by_design_count += 1
                elif rc == 1 and reason_matched(out, name, accepted):
                    # A catch: proven mutation, green baseline, exit exactly 1,
                    # and the child's FINAL diagnostic (failure_line) states
                    # predication_check's reason or one of the check's pinned
                    # accepted reasons, with the check's pinned exception type.
                    # Reason text in a successful control's output, an INFO
                    # line or a traceback source line NEVER counts.
                    mutated += 1
                elif rc == 0:
                    print('  ESCAPE: %s: container %s was proven mutated (first R0 write flipped) but the check PASSED' % (name, digest[:12]))
                    failures += 1
                else:
                    print('  WRONG-REASON: %s: container %s was proven mutated, the check failed (rc=%d) but NOT for an accepted reason:\n%s'
                          % (name, digest[:12], rc, out[-600:]))
                    failures += 1
            elif 'no-r0' in outcomes:
                # The wrapper PROVED mutate() found no R0 write: a genuine
                # absence of mutation surface for this container.
                if rc != 0:
                    print('  UNEXPECTED-REJECTION: %s: container %s has no R0 write (nothing mutated) but the check FAILED (rc=%d):\n%s'
                          % (name, digest[:12], rc, out[-600:]))
                    failures += 1
                else:
                    proven_no_r0 += 1
            elif 'emitted' in outcomes or 'unmatched' in outcomes:
                # The compiler DID emit this container (hash recorded), but it
                # was not the one selected for flipping this run: it passed
                # through untouched, so the check passing on it proves nothing
                # about the mutation surface.
                internal += 1
            else:
                # No flip record at all: the compiler never emitted this
                # container's bytes.  The guard judged a blob the checker made
                # internally (its own COND_FL control).  Not a mutation surface.
                internal += 1

        surface = mutated
        if surface == 0:
            print('SWEEP ERROR: %s: mutation surface is EMPTY - %d container(s) judged, 0 proven mutations (%d proven no-R0, %d internal, %d by-design); a sweep that mutates nothing must not go green'
                  % (name, len(guarded), proven_no_r0, internal, by_design_count))
            return 1
        if failures:
            print('SWEEP FAILURE: %s: %d mutation outcome(s) unaccounted (escape / wrong-reason / unexpected rejection)' % (name, failures))
            return 1

        pin = MUTATED_COUNTS.get(name)
        if pin is not None and mutated != pin:
            print('SWEEP FAILURE: %s: mutated-container count drifted: pinned %d, got %d' % (name, pin, mutated))
            return 1
        by_design_pin = BY_DESIGN_COUNTS.get(name)
        if by_design_pin is not None and by_design_count != by_design_pin:
            print('SWEEP FAILURE: %s: by-design count drifted: pinned %d, got %d' % (name, by_design_pin, by_design_count))
            return 1

        print('mutation-sweep[%s]: %d guarded container(s), %d mutated/caught, %d proven no-R0, %d internal, %d by-design'
              % (name, len(guarded), mutated, proven_no_r0, internal, by_design_count))
        return 0


# ---------------------------------------------------------------------------
# Self-controls.  Each proves the sweep can fail, asserting an exact exit code.
def control_stub_pass():
    """A check stubbed to always exit 0 must make the sweep FAIL (exit 1).

    The stub names predication_check so discovery finds it, but it never runs
    the guard, so no container is ever mutated: the sweep must report the empty
    mutation surface and exit 1.  Driven by importing this module and calling
    sweep_one on the stub's file name, with the stub temporarily placed in HERE
    so discovery would find it (the control proves the empty-surface ERROR path).
    """
    with tempfile.TemporaryDirectory() as tmp:
        stub = HERE / 'stub-check.py'
        try:
            stub.write_text('import predication_check\nimport sys\nsys.exit(0)\n')
            rc = sweep_one('stub-check.py')
        finally:
            stub.unlink(missing_ok=True)
        if rc != 1:
            print('control-stub-pass: ESCAPE - a stub that always passes was not caught (sweep exited %d, expected exactly 1)' % rc)
            return 1
        print('control-stub-pass: the stub was caught (sweep exited %d)' % rc)
        return 0


def control_fail_compiler():
    """A compiler that always fails must make the check fail (red baseline).

    The sweep must report the red baseline and exit 1."""
    with tempfile.TemporaryDirectory() as tmp:
        fake = Path(tmp) / 'false-compiler'
        fake.write_text('#!/bin/sh\nexit 1\n')
        fake.chmod(0o755)
        env = dict(os.environ)
        env['SCHED_REAL_COMPILER'] = str(fake)
        env['RSX_CG_COMPILER'] = str(fake)
        env.pop('SCHED_FLIP_FILE', None)
        env.pop('SCHED_GUARD_LOG', None)
        rc, out = run([sys.executable, str(HERE / 'dead-texture-check.py'), str(fake)], env)
        if rc != 1:
            print('control-fail-compiler: ESCAPE - a compiler that always fails was not caught (check exited %d, expected exactly 1)' % rc)
            return 1
        print('control-fail-compiler: the always-fail compiler was caught (check exited %d)' % rc)
        return 0


def control_missing_discovery():
    """Discovery that finds FEWER checks than the pins name must fail (F4).

    Mocks wired_checks to return a single name and requires the 'all' path to
    exit 1: a disappearing check must not bypass the pins."""
    saved = globals()['wired_checks']
    try:
        globals()['wired_checks'] = lambda: ['direct-sqrt-test.sh']
        rc = main(['all'])
    finally:
        globals()['wired_checks'] = saved
    if rc != 1:
        print('control-missing-discovery: ESCAPE - discovery missing 22 pinned checks still exited %d (expected 1)' % rc)
        return 1
    print('control-missing-discovery: the missing-discovery sweep was caught (exit %d)' % rc)
    return 0


def control_empty_discovery():
    """Discovery that finds NO checks must fail (F4): an empty overall sweep is
    an ERROR, not a green no-op."""
    saved = globals()['wired_checks']
    try:
        globals()['wired_checks'] = lambda: []
        rc = main(['all'])
    finally:
        globals()['wired_checks'] = saved
    if rc != 1:
        print('control-empty-discovery: ESCAPE - empty discovery still exited %d (expected 1)' % rc)
        return 1
    print('control-empty-discovery: the empty-discovery sweep was caught (exit %d)' % rc)
    return 0


def control_by_design():
    """A by-design list that ALSO names one ordinary dead-texture container must
    make the sweep FAIL (review, 2026-12-12): the classifier cannot hide a real
    mutation target behind a by-design marker.

    The control takes the honest by-design digest set the check's own marker
    produced (SCHED_BY_DESIGN_LOG), adds ONE ordinary (non-by-design) guarded
    digest of dead-texture-check.py, and requires the sweep to exit 1: the
    ordinary container's flip is then classified by-design, its mutation is not
    counted, and the mutated count drops below the pin (or the surface goes
    empty) - either way the sweep must fail."""
    with tempfile.TemporaryDirectory(prefix='sched-bydesign-') as tmp:
        name = 'dead-texture-check.py'
        guard_log = Path(tmp) / (name + '.guardlog')
        by_design_log = Path(tmp) / (name + '.bydesign')
        rc, out = run(check_argv(name), sweep_env(set(), str(guard_log),
                                                  str(by_design_log)))
        if rc != 0:
            print('control-by-design: ESCAPE - the baseline itself failed (rc=%d):\n%s' % (rc, out[-600:]))
            return 1
        guarded = sorted(set(read_log(guard_log)))
        honest = set(read_log(by_design_log)) if by_design_log.exists() else set()
        ordinary = [d for d in guarded if d not in honest]
        if not ordinary:
            print('control-by-design: ESCAPE - no ordinary container to poison (all %d guarded are by-design)' % len(guarded))
            return 1
        poisoned = sorted(honest | {ordinary[0]})
        rc = sweep_one(name, by_design_list=poisoned)
        if rc != 1:
            print('control-by-design: ESCAPE - a by-design list naming one ordinary container still exited %d (expected 1)' % rc)
            return 1
        print('control-by-design: the poisoned by-design list was caught (sweep exited %d)' % rc)
        return 0


# ---------------------------------------------------------------------------
# The launder controls (review, 2026-12-13): a catch is matched against the
# ONE diagnostic that ENDED the check, so reason text anywhere else in the
# child's output must never turn an unrelated failure into a catch.  Each
# control drives a synthetic child (a script printing exactly those lines and
# exiting 1) through the sweep's own classification (reason_matched, which is
# what sweep_one calls on a proven-mutated child's output) and requires the
# exact outcome: caught (sweep would exit 1) or not-a-catch (sweep would not).
_LAUNDER_GOOD = (
    'INFO: an unrelated print\n'
    'Traceback (most recent call last):\n'
    '  File "check.py", line 40, in <module>\n'
    '    assert predication_check.problems(blob) == []\n'
    'AssertionError: predicated or condition-forming write: instruction 0 has '
    'condition test 0 (not TR): a predicated write\n'
)
# F: a successful control prints the reason, then an UNRELATED later FAIL ends
# the child.  The ending line carries no accepted reason: not a catch.
_LAUNDER_F = (
    'control condfl rejected: predicated or condition-forming write: instruction '
    '0 has condition test 0 (not TR): a predicated write\n'
    'FAIL: check_values: ValueError: wrong sampler unit refused\n'
)
# H: the reason phrase appears only in an INFO line and in an indented traceback
# source line; the child ends on an unrelated exception.  Not a catch.
_LAUNDER_H = (
    'INFO: condition test 0 (not TR): a predicated write\n'
    'Traceback (most recent call last):\n'
    '  File "check.py", line 7, in <module>\n'
    '    assert "condition test 0 (not TR): a predicated write" in text\n'
    'ValueError: unrelated decoder failure\n'
)
# F2 (review, 2026-12-13): the same successful COND_FL control line as F, but
# the UNRELATED ending failure IS an AssertionError - the exception-type rule
# cannot reject it on its own, so only failure_lines' ONE-diagnostic rule can:
# the reason line above must never turn this traceback into a catch.
_LAUNDER_F2 = (
    'control condfl rejected: predicated or condition-forming write: instruction '
    '0 has condition test 0 (not TR): a predicated write\n'
    'Traceback (most recent call last):\n'
    '  File "check.py", line 40, in <module>\n'
    'AssertionError: nested_half ucode differs from flat twin\n'
)
# H2 (review, 2026-12-13): the reason phrase appears only in an INFO line; the
# child ends on an unrelated AssertionError FAIL line.  Same discrimination as
# F2: the exception type is accepted, so only failure_lines' ONE-diagnostic rule
# keeps this out of the mutation count.
_LAUNDER_H2 = (
    'INFO: condition test 0 (not TR): a predicated write\n'
    'FAIL: case 4: AssertionError: unrelated sampler count\n'
)
# F3 (review, 2026-12-13): a FAIL line carrying the reason, then a traceback
# ending in a BARE 'AssertionError' line (plain assert, no message).  The
# bare final line is the diagnostic; it carries no reason: not a catch.
_LAUNDER_F3 = (
    'FAIL: case 1: instruction 0 has condition test 0 (not TR): a predicated write\n'
    'Traceback (most recent call last):\n'
    '  File "check.py", line 30, in <module>\n'
    'AssertionError\n'
)
# F4 (review, 2026-12-13): a FAIL line ending 'StopIteration: ' + the reason.
# The reason IS accepted, so the reason rule alone would count this as a catch.
# What keeps it out is the exception-type pin: StopIteration is recognised as
# an exception type (a builtin), and it is not a type this check pins.
_LAUNDER_F4 = (
    'FAIL: case 2: StopIteration: condition test 0 (not TR): a predicated write\n'
)
# G2 (positive, review, 2026-12-13): a traceback ending 'AssertionError: ' +
# the reason IS a catch - the final line carries both the pinned type and the
# accepted reason.
_LAUNDER_G2 = (
    'Traceback (most recent call last):\n'
    '  File "check.py", line 40, in <module>\n'
    'AssertionError: condition test 0 (not TR): a predicated write\n'
)


def _synthetic_child(body):
    """A fake check script that prints exactly `body` and exits 1."""
    return 'import sys\nprint(%r)\nsys.exit(1)\n' % body


def _classify_synthetic(body, name):
    """Run the synthetic child and classify its output exactly as sweep_one
    does: the child's rc and output ARE what sweep_one would see for a
    proven-mutated container.  Returns (child_rc, matched)."""
    with tempfile.TemporaryDirectory(prefix='sched-launder-') as tmp:
        tmp = Path(tmp)
        child = tmp / 'synthetic-check.py'
        child.write_text(_synthetic_child(body))
        env = dict(os.environ)
        env.pop('SCHED_FLIP_FILE', None)
        env.pop('SCHED_GUARD_LOG', None)
        env.pop('SCHED_BY_DESIGN_LOG', None)
        env.pop('SCHED_FLIP_RESULT', None)
        rc, out = run([sys.executable, str(child)], env)
        matched = reason_matched(out, name, ACCEPTED_REASONS.get(name, []))
        return rc, matched


def control_launder(name, body, want_caught):
    """Drive one synthetic child through the sweep's classification and require
    the exact outcome (want_caught: the sweep must count it as a catch, or
    must not)."""
    rc, matched = _classify_synthetic(body, name)
    if want_caught:
        if not matched:
            print('control-%s: ESCAPE - the launder was not caught (matched=%s)' % (name, matched))
            return 1
        print('control-%s: the launder was caught (matched=%s)' % (name, matched))
        return 0
    if matched:
        print('control-%s: ESCAPE - a non-catch was counted as a catch (matched=%s)' % (name, matched))
        return 1
    print('control-%s: the non-catch was not counted (matched=%s)' % (name, matched))
    return 0


def control_launder_f():
    """F (review, 2026-12-13): a successful COND_FL control prints the reason,
    then an UNRELATED later FAIL ends the check.  The sweep must NOT count the
    mutation as caught: the ending diagnostic carries no accepted reason."""
    return control_launder('launder-f', _LAUNDER_F, False)


def control_launder_f2():
    """F2 (review, 2026-12-13): the same successful control line as F, then an
    unrelated AssertionError ends the check.  The exception type IS accepted, so
    only failure_lines' ONE-diagnostic rule can keep this out of the count."""
    return control_launder('launder-f2', _LAUNDER_F2, False)


def control_launder_h():
    """H (review, 2026-12-13): the accepted reason appears only in an INFO line
    and in an indented traceback source line; the child ends on an unrelated
    exception.  The sweep must NOT count the mutation as caught."""
    return control_launder('launder-h', _LAUNDER_H, False)


def control_launder_h2():
    """H2 (review, 2026-12-13): the reason appears only in an INFO line; the
    child ends on an unrelated AssertionError FAIL line.  Same discrimination
    as F2."""
    return control_launder('launder-h2', _LAUNDER_H2, False)


def control_launder_f3():
    """F3 (review, 2026-12-13): a FAIL line carrying the reason, then a
    traceback ending in a BARE 'AssertionError' line.  The bare final line is
    the diagnostic; it carries no reason: not a catch."""
    return control_launder('launder-f3', _LAUNDER_F3, False)


def control_launder_f4():
    """F4 (review, 2026-12-13): a FAIL line ending 'StopIteration: ' + the
    accepted reason.  The reason matches, so only the exception-type pin can
    reject it: StopIteration must be recognised as an exception type (it is a
    builtin), and it is not one this check pins."""
    return control_launder('launder-f4', _LAUNDER_F4, False)


def control_launder_g():
    """G (positive, review, 2026-12-13): a real failing assert AFTER an
    unrelated print still counts as caught - the ending diagnostic IS the
    accepted rejection."""
    return control_launder('launder-g', _LAUNDER_GOOD, True)


def control_launder_g2():
    """G2 (positive, review, 2026-12-13): a traceback ending 'AssertionError: '
    + the reason IS a catch - the final line carries both the pinned type and
    the accepted reason."""
    return control_launder('launder-g2', _LAUNDER_G2, True)


def controls():
    return (control_stub_pass() + control_fail_compiler()
            + control_missing_discovery() + control_empty_discovery()
            + control_by_design() + control_launder_f()
            + control_launder_f2() + control_launder_f3()
            + control_launder_f4() + control_launder_h()
            + control_launder_h2() + control_launder_g()
            + control_launder_g2())


def write_pins():
    """Print the current HONEST mutated-container counts as a Python dict
    literal (review F2: the mutated count, not the guarded-blob count).

    Runs each wired check's sweep accounting through sweep_one-like bookkeeping
    by re-running sweep_one and parsing its summary line."""
    wired = wired_checks()
    lines = ['MUTATED_COUNTS = {']
    for name in wired:
        mutated = None
        import io
        import contextlib
        buf = io.StringIO()
        with contextlib.redirect_stdout(buf):
            rc = sweep_one(name)
        for line in buf.getvalue().splitlines():
            line = line.strip()
            prefix = 'mutation-sweep[%s]:' % name
            if line.startswith(prefix):
                # '...: N guarded container(s), M mutated/caught, ...'
                parts = line.split(',')
                for part in parts:
                    part = part.strip()
                    if part.endswith('mutated/caught'):
                        mutated = int(part.split()[0])
        if rc != 0 or mutated is None:
            continue
        lines.append('    %r: %d,' % (name, mutated))
    lines.append('}')
    print('\n'.join(lines))


def validate_discovery(wired):
    """F4: for 'all', discovery must be nonempty AND its name set must equal
    the pin-key set exactly.  A missing pinned check is a failure (so a
    disappearing check cannot bypass the pins); an extra check is also a
    failure - the pins are the inventory contract."""
    missing = sorted(set(MUTATED_COUNTS) - set(wired))
    extra = sorted(set(wired) - set(MUTATED_COUNTS))
    if not wired:
        print('SWEEP ERROR: discovery found NO guard-wired checks - an empty sweep must not go green')
        return False
    if missing or extra:
        print('SWEEP FAILURE: discovery does not match the pins: missing %s; extra %s'
              % (missing or '(none)', extra or '(none)'))
        return False
    return True


def main(argv=None):
    name = argv[0] if argv else (sys.argv[1] if len(sys.argv) > 1 else 'all')
    wired = wired_checks()
    if name == 'controls':
        return controls()
    if name == 'control-stub-pass':
        return control_stub_pass()
    if name == 'control-fail-compiler':
        return control_fail_compiler()
    if name == 'control-missing-discovery':
        return control_missing_discovery()
    if name == 'control-empty-discovery':
        return control_empty_discovery()
    if name == 'control-by-design':
        return control_by_design()
    if name == '--write-pins':
        write_pins()
        return 0
    if name == 'all':
        targets = wired
        if not validate_discovery(targets):
            return 1
    elif name in wired:
        targets = [name]
    else:
        sys.exit('unknown sweep: %s (wired on this branch: %s)' % (name, ', '.join(wired) or '(none)'))
    if not targets:
        print('SWEEP ERROR: mutation-sweep: no guard-wired checks found on this branch - an empty sweep must not go green')
        return 1
    failures = 0
    for target in targets:
        failures += sweep_one(target)
    print('mutation-sweep[%s]: %d check(s), %d failure(s)' % (name, len(targets), failures))
    return 1 if failures else 0


if __name__ == '__main__':
    raise SystemExit(main())