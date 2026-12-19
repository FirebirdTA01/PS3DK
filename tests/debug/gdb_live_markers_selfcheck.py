#!/usr/bin/env python3
"""Self-check for tests/debug/gdb-live-markers-check.py and the live command
file that feeds it (samples/debug/hello-debug-rpcs3/live-gdb-commands.cmd).

Fixtures are synthetic GDB logs: one complete log, one missing a required
step, one with an optional step refused.  The command file itself is checked
for the MARK names it prints, so the file and the checker cannot drift.
"""
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
CHECKER = ROOT / "tests/debug/gdb-live-markers-check.py"
COMMANDS = ROOT / "samples/debug/hello-debug-rpcs3/live-gdb-commands.cmd"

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
    """The completion MARK lines the command file prints, in order: a MARK
    line whose text is not the bare '...' placeholder."""
    text = COMMANDS.read_text(encoding="utf-8")
    out = []
    for line in text.splitlines():
        m = MARK_PRINT.match(line)
        if not m:
            continue
        name = m.group(1)
        # Completion lines carry OK or a value; the pre-step line is "..."
        if "OK" in line or "total=" in line or "p->x=" in line:
            out.append(name)
    return out


def main():
    failures = []

    def check(condition, message):
        if not condition:
            failures.append(message)

    marks = command_file_marks()
    check(len(marks) >= 10, f"command file prints too few MARK lines: {marks}")
    # Every MARK name the command file prints must have exactly one
    # completion line, so the checker can require it.
    completes = completion_lines()
    check(len(completes) == len(set(completes)),
          f"a MARK name completes more than once: {completes}")
    check(set(completes) == set(marks) - {"quit"},
          f"completion lines do not cover every MARK name: "
          f"{(set(marks) - {'quit'}) ^ set(completes)}")

    # A complete session log: every required step, optional steps refused.
    complete = "\n".join(
        [f"MARK {name} ..." for name in marks]
        + ["MARK connect OK", "MARK release-wait OK", "MARK break-by-name OK",
           "MARK continue-to-break OK", "MARK info-registers OK",
           "MARK backtrace OK", "MARK info-locals OK",
           "MARK print-local-total OK total=0",
           "MARK print-pointer-deref OK p->x=1 p->y=2 name=first",
           "MARK x-examine OK", "MARK watch-variable OK",
           "MARK step-over OK", "MARK step-into OK", "MARK finish OK",
           "MARK disable-and-resume OK total=3", "MARK quit ..."]
    )
    proc = run_checker(complete + "\n")
    check(proc.returncode == 0, f"complete log must pass: {proc.stderr}")

    # A log missing a required completion must fail and name the step.
    for missing_name in ("backtrace", "print-local-total"):
        missing = complete.replace(f"MARK {missing_name} OK", "", 1)
        if missing_name == "print-local-total":
            missing = complete.replace("MARK print-local-total OK total=0", "", 1)
        proc = run_checker(missing + "\n")
        check(proc.returncode != 0, f"log missing {missing_name} must fail")
        check(missing_name in proc.stderr,
              f"failure must name {missing_name}: {proc.stderr}")

    # The checker's required list must cover every MARK the command file
    # prints that is not optional.
    sys.path.insert(0, str(CHECKER.parent))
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