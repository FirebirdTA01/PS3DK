#!/usr/bin/env python3
"""Self-check for tests/debug/gdb-live-markers-check.py and the live command
file that feeds it (samples/debug/hello-debug-rpcs3/live-gdb-commands.cmd).

Fixtures are synthetic GDB logs: one complete log with the evidence text the
checker judges, one missing a required step, one carrying failure text inside
a required step, one with the watchpoint refusal.  The command file itself is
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
    """The MARK names the command file prints a completion line for: a MARK
    line whose text is not the bare '...' placeholder."""
    text = COMMANDS.read_text(encoding="utf-8")
    out = []
    for line in text.splitlines():
        m = MARK_PRINT.match(line)
        if not m:
            continue
        name = m.group(1)
        if "OK" in line or "total=" in line or "p->x=" in line or "$_anyway" in line:
            out.append(name)
    return out


# A complete session log: every required step with the evidence text the
# checker judges.  Built from the command file's own MARK names so the two
# cannot drift.
def complete_log():
    marks = list(dict.fromkeys(command_file_marks()))
    lines = []
    for name in marks:
        lines.append(f"MARK {name} ...")
        if name == "connect":
            lines.append("Remote connecting using configuration file.")
        elif name == "release-wait":
            pass
        elif name == "break-by-name":
            lines.append("Breakpoint 1 at 0xa0 in accumulate at main.c:28.")
        elif name == "continue-to-break":
            lines.append("\u00b6main() at main.c:28")
            lines.append("28\tint64_t sum = total;")
        elif name == "info-registers":
            lines.append("pc 0xa0 lr 0x110 r1 0x7fc01000 r3 0x7fc01064 cr 0x20000000")
        elif name == "backtrace":
            lines.append("#0  accumulate () at main.c:28")
            lines.append("#1  0x0000000000000140 in main () at main.c:39")
        elif name == "info-locals":
            lines.append("sum = 0")
            lines.append("p = (const struct point *) 0x7fc01064")
        elif name == "print-local-total":
            lines.append("total=0")
        elif name == "print-pointer-deref":
            lines.append("p->x=1 p->y=2 name=first")
        elif name == "x-examine":
            lines.append("0x7fc01000:\t0x00000000\t0x00000000\t0x00000001")
        elif name == "watch-variable":
            lines.append("Could not insert hardware watchpoint 2.")
        elif name == "step-over":
            lines.append("\u00b6main() at main.c:29")
        elif name == "step-into":
            lines.append("\u00b6main() at main.c:30")
        elif name == "finish":
            lines.append("Value returned is $1 = 3")
        elif name == "disable-and-resume":
            lines.append("total=3")
        elif name == "quit":
            pass
    return "\n".join(lines) + "\n"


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

    # A complete session log must pass.
    proc = run_checker(complete_log())
    check(proc.returncode == 0, f"complete log must pass: {proc.stderr}")

    # A log missing a required step must fail and name the step.
    for missing_name in ("backtrace", "print-local-total", "disable-and-resume"):
        missing = complete_log().replace(f"MARK {missing_name} ...", "", 1)
        proc = run_checker(missing)
        check(proc.returncode != 0, f"log missing {missing_name} must fail")
        check(missing_name in proc.stderr,
              f"failure must name {missing_name}: {proc.stderr}")

    # Failure text inside a required step must fail the run.
    bad = complete_log().replace(
        "pc 0xa0 lr 0x110 r1 0x7fc01000 r3 0x7fc01064 cr 0x20000000",
        "Could not fetch register \"vscr\"; remote failure reply E01", 1)
    proc = run_checker(bad)
    check(proc.returncode != 0, "log with failure text in a required step must fail")
    check("info-registers" in proc.stderr, f"failure must name the step: {proc.stderr}")

    # The watchpoint refusal is expected, not a failure.
    proc = run_checker(complete_log())
    check(proc.returncode == 0, "watchpoint refusal must not fail the run")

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