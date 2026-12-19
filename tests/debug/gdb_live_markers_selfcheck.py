#!/usr/bin/env python3
"""Self-check for tests/debug/gdb-live-markers-check.py and the live command
file that feeds it (samples/debug/hello-debug-rpcs3/live-gdb-commands.gdb).

Fixtures are logs of real sessions (tests/debug/fixtures/gdb-live): two that
pass, two that failed for a reason the checker must catch, and single changes
to a passing one.  The command file itself is
checked for the MARK names it prints, so the file and the checker cannot
drift.
"""
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
CHECKER = ROOT / "tests/debug/gdb-live-markers-check.py"
COMMANDS = ROOT / "samples/debug/hello-debug-rpcs3/live-gdb-commands.gdb"

MARK_PRINT = re.compile(r'printf "MARK ([a-z-]+) ')


def run_checker(log_text):
    with tempfile.NamedTemporaryFile("w", suffix=".log", delete=False,
                                     encoding="utf-8") as fh:
        fh.write(log_text)
        path = fh.name
    proc = subprocess.run([sys.executable, str(CHECKER), path],
                          capture_output=True, text=True)
    Path(path).unlink()
    return proc


def command_file_marks():
    text = COMMANDS.read_text(encoding="utf-8")
    return [m.group(1) for m in (MARK_PRINT.match(line) for line in text.splitlines())
            if m]


def completion_lines():
    """The MARK names the command file prints a completion line for: a MARK
    line whose text is not the bare '...' placeholder."""
    text = COMMANDS.read_text(encoding="utf-8")
    out = []
    for line in text.splitlines():
        m = MARK_PRINT.match(line)
        if not m:
            continue
        name = m.group(1)
        if "OK" in line or "total=" in line or "p->x=" in line:
            out.append(name)
    return out


FIXTURES = ROOT / "tests/debug/fixtures/gdb-live"


def fixture(name):
    return (FIXTURES / name).read_text(encoding="utf-8")


def main():
    failures = []

    def check(condition, message):
        if not condition:
            failures.append(message)

    marks = command_file_marks()
    check(len(marks) >= 10, f"command file prints too few MARK lines: {marks}")
    completes = completion_lines()
    check(len(completes) == len(set(completes)),
          f"a MARK name completes more than once: {completes}")
    check(set(completes) == set(marks) - {"quit"},
          f"completion lines do not cover every MARK name: "
          f"{(set(marks) - {'quit'}) ^ set(completes)}")

    # Real sessions (RPCS3 v0.0.43-20572, GDB 14.2 without Python, paths made
    # neutral): the two of the command file as it is must pass.
    for name in ("pass-ilp32.txt", "pass-lp64.txt"):
        proc = run_checker(fixture(name))
        check(proc.returncode == 0, f"{name} must pass: {proc.stderr}")

    # Two real failures.  A bare `info registers` ends a sourced file at the
    # first register the server refuses, so every later step is missing.
    proc = run_checker(fixture("fail-registers-end-the-file.txt"))
    check(proc.returncode == 1, "the session that ends at info registers must fail")
    check("backtrace" in proc.stderr, f"it must name a missing step: {proc.stderr}")
    # A watchpoint that cannot be inserted makes every later resume fail;
    # each command still prints its completion line.
    proc = run_checker(fixture("fail-watchpoint-breaks-resumes.txt"))
    check(proc.returncode == 1, "the session with the watchpoint must fail")
    check("disable-and-resume" in proc.stderr, f"it must name the resume: {proc.stderr}")

    # Changes to a passing session, one at a time; each must fail and name
    # the step.  A change that does not apply is itself a failure, so a
    # control cannot pass by matching nothing.
    good = fixture("pass-ilp32.txt")
    changes = [
        ("backtrace", "MARK backtrace ...\n", ""),
        ("print-local-total", "MARK print-local-total OK total=0", "MARK print-local-total OK total=7"),
        ("print-pointer-deref", "name=first", "name=second"),
        ("disable-and-resume", "MARK disable-and-resume OK total=3", "MARK disable-and-resume OK total=0"),
        ("step-over", "\n29\t", "\n28\t"),
        ("step-into", "\n30\t", "\n29\t"),
        ("finish", "Value returned is", "Run till exit"),
        ("continue-to-break", "Breakpoint 1, accumulate (", "Program received signal SIGINT, accumulate ("),
        ("info-registers", "\nlr ", "\nCould not fetch register \"lr\"; remote failure reply 'E01'\nxx "),
    ]
    for step, old, new in changes:
        check(good.count(old) >= 1, f"control for {step} does not apply: {old!r}")
        proc = run_checker(good.replace(old, new, 1))
        check(proc.returncode == 1, f"changed {step} must fail")
        check(step in proc.stderr, f"failure must name {step}: {proc.stderr}")

    # The checker's required list must cover every MARK the command file
    # prints that is not optional.
    import importlib.util
    spec = importlib.util.spec_from_file_location("markers", CHECKER)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    required = set(mod.REQUIRED) | set(mod.REQUIRED_ARRIVAL_ONLY)
    optional = set(mod.OPTIONAL)
    printed = set(marks)
    check(required | optional >= printed,
          f"checker does not know every MARK name: {printed - (required | optional)}")
    check(not (required & optional), "a name is both required and optional")

    if failures:
        for f in failures:
            print(f"FAIL: {f}", file=sys.stderr)
        return 1
    print("PASS: live MARK command file and checker agree")
    return 0


if __name__ == "__main__":
    sys.exit(main())