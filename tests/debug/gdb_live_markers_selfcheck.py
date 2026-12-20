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


def run_checker(log_text, *options):
    with tempfile.NamedTemporaryFile("w", suffix=".log", delete=False,
                                     encoding="utf-8") as fh:
        fh.write(log_text)
        path = fh.name
    proc = subprocess.run([sys.executable, str(CHECKER), *options, path],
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

    # The connect-only early frame: if GDB attaches very early, the first frame
    # may appear as 0x0000000000000000 in ?? () until you continue to the
    # breakpoint. That is accepted at connect and nowhere else. Take a passing
    # session, put the early frame at connect (positive: still passes), and at a
    # later stop (negative: the early frame is refused there because that stop
    # must resolve to a real symbol).
    good = fixture("pass-ilp32.txt")
    early = "0x0000000000000000 in ?? ()"
    connect_line = re.search(r"^0x[0-9a-f]{16} in sys_timer_usleep.*$", good, re.MULTILINE).group(0)
    positive = good.replace(connect_line, early, 1)
    check(positive != good, "the connect early-frame control changes nothing")
    proc = run_checker(positive)
    check(proc.returncode == 0, f"the early frame at connect must pass: {proc.stderr}")
    # Negative: the same early frame at a later stop is refused. continue-to-break
    # must resolve to a real symbol, so an unsymbolised stop there fails.
    cont_line = re.search(r"^Breakpoint 1, accumulate .*$", good, re.MULTILINE).group(0)
    negative = good.replace(cont_line, early, 1)
    check(negative != good, "the later-stop early-frame control changes nothing")
    proc = run_checker(negative)
    check(proc.returncode == 1, "the early frame at a later stop must fail")
    check("continue-to-break" in proc.stderr, f"it must name continue-to-break: {proc.stderr}")

    # Changes to a passing session, one at a time: (what the failure must
    # name, a function from the good log to the bad one).  Each must fail.
    # A change that leaves the log as it was is itself a failure, so a
    # control cannot pass by changing nothing.
    good = fixture("pass-ilp32.txt")

    def swap(old, new):
        return lambda t: t.replace(old, new, 1)

    def resub(pattern, new, count=1):
        return lambda t: re.sub(pattern, new, t, count=count, flags=re.MULTILINE)

    quit_mark = "MARK quit ...\n"
    second_session = ("MARK connect ...\n0x0000000000010cf0 in sys_timer_usleep (sleep_time=10000)\n"
                      "MARK connect OK\nMARK release-wait ...\nMARK release-wait OK go=1\ngdb rc=1\n")
    changes = [
        # the session as a whole
        ("status", swap("gdb rc=0", "gdb rc=1")),
        ("failure text", lambda t: t.replace(quit_mark, quit_mark + "<commands>:80: Error in sourced command file:\n", 1)),
        ("quit", lambda t: quit_mark + t.replace(quit_mark, "", 1)),
        ("connect", lambda t: t + second_session),
        ("backtrace", swap("MARK backtrace ...\n", "")),
        ("backtrace", swap("MARK backtrace OK\n", "")),
        # connect and the wait
        ("connect", resub(r"^0x[0-9a-f]{16} in sys_timer_usleep.*$", "127.0.0.1:2345: Connection timed out.")),
        ("connect", resub(r"^0x[0-9a-f]{16} in sys_timer_usleep.*\n", "")),
        ("release-wait", swap("MARK release-wait OK go=1", "MARK release-wait OK go=0")),
        ("release-wait", swap("MARK release-wait OK go=1",
                              "No symbol \"__ps3dk_debug_go\" in current context.\nMARK release-wait OK go=1")),
        # the stop and what is read there
        ("break-by-name", swap(", line 28.", ", line 27.")),
        ("continue-to-break", swap("Breakpoint 1, accumulate (", "Program received signal SIGINT, accumulate (")),
        ("info-registers", resub(r"^r3 .*\n", "")),
        ("info-registers", resub(r"^cr .*\n", "")),
        ("info-registers", resub(r"^lr .*$", "Could not fetch register \"lr\"; remote failure reply 'E01'")),
        ("info-registers", swap("<accumulate+", "<main+")),
        ("backtrace", resub(r"^#1 .*$", "#1  0x0000000000010c28 in ._start ()")),
        ("info-locals", resub(r"^sum = .*$", "sum = <optimized out>")),
        ("print-local-total", swap("MARK print-local-total OK total=0", "MARK print-local-total OK total=7")),
        ("print-local-total", swap("MARK print-local-total OK total=0", "MARK print-local-total OK total=01")),
        ("print-pointer-deref", swap("name=first", "name=firstBAD")),
        ("print-pointer-deref", swap("p->x=1 ", "p->x=11 ")),
        ("x-examine", resub(r"(MARK x-examine \.\.\.\n)(?:0x.*\n){4}",
                            r"\g<1>0xd0100c08:\tCannot access memory at address 0xd0100c08\n")),
        ("x-examine", resub(r"(MARK x-examine \.\.\.\n0x.*\n)0x.*\n", r"\g<1>")),
        # stepping
        ("step-over", swap("\n29\t", "\n28\t")),
        ("step-into", swap("\n30\t", "\n29\t")),
        ("finish", swap("Value returned is $1 = 3", "Value returned is $1 = 42")),
        ("finish", swap("Value returned is", "Run till exit")),
        ("step-over", resub(r"^29\t.*$", "\\nProgram received signal SIGSEGV, Segmentation fault.\\n"
                                          "accumulate (p=0x1000007c <points>, total=0) at main.c:29\\n29\\t    for (;;) {")),
        ("step-over", resub(r"^29\t.*$", "\\nThread 1 received signal SIGTRAP, Trace/breakpoint trap.\\n29\\t    for (;;) {")),
        ("step-into", resub(r"^30\t.*$", "Command aborted.\\n30\\t        sum += 1;")),
        ("step-into", resub(r"^30\t.*$", "30\\t        sum += 1;\\nsomething nobody listed")),
        ("finish", swap("Value returned is $1 = 3", "Remote connection closed")),
        ("info-locals", resub(r"^(sum = .*)$", "\\g<1>\\ngdb rc=1")),
        ("disable-and-resume", resub(r"^Temporary breakpoint (\d+), ", "Temporary breakpoint 7, ")),
        ("disable-and-resume", resub(r"<points\+\d+>, total=3", "<points+24>, total=3")),
        # the resume
        ("disable-and-resume", swap("MARK disable-and-resume OK total=3", "MARK disable-and-resume OK total=0")),
        ("disable-and-resume", lambda t: re.sub(r"total=3\) at (\S*main\.c):33", r"total=1) at \1:32", t, count=1)),
    ]
    for number, (step, change) in enumerate(changes, 1):
        bad = change(good)
        check(bad != good, f"control {number} ({step}) changes nothing")
        proc = run_checker(bad)
        check(proc.returncode == 1, f"control {number} ({step}) must fail")
        check(step in proc.stderr, f"control {number} must name {step!r}: {proc.stderr}")

    # The checkout's path may hold blanks; both ABIs must still pass.
    for name in ("pass-ilp32.txt", "pass-lp64.txt"):
        moved = fixture(name).replace("<repo>", "/tmp/check out")
        check(moved != fixture(name), "the path control changes nothing")
        proc = run_checker(moved)
        check(proc.returncode == 0, f"{name} with a blank in the path must pass: {proc.stderr}")
    # The second point is 16 bytes on in LP64; twice that is the third.
    lp64 = fixture("pass-lp64.txt")
    third = re.sub(r"<points\+16>, total=3", "<points+32>, total=3", lp64, count=1)
    check(third != lp64 and run_checker(third).returncode == 1, "LP64: the third point must fail")

    # A server on which stepping does not move passes only with the switch.
    stuck = good.replace("\n29\t", "\n28\t", 1).replace("\n30\t", "\n28\t", 1)
    stuck = stuck.replace("Value returned is $1 = 3\n", "", 1)
    check(run_checker(stuck).returncode == 1, "a session without stepping must fail by default")
    proc = run_checker(stuck, "--stepping-unreliable")
    check(proc.returncode == 0, f"...and pass with --stepping-unreliable: {proc.stderr}")
    # The enabled breakpoint hit again in place of a move (simulated: the two
    # lines of continue-to-break) is such a stop.
    again = re.search(r"^Breakpoint 1, accumulate .*\n28\t.*$", good, re.MULTILINE).group(0)
    repeat = stuck.replace("MARK step-over ...\n28\t", "MARK step-over ...\n" + again + "\n28\t", 1)
    check(repeat != stuck, "the repeated-breakpoint control changes nothing")
    proc = run_checker(repeat, "--stepping-unreliable")
    check(proc.returncode == 0, f"breakpoint 1 hit again must pass with the switch: {proc.stderr}")
    check(run_checker(repeat).returncode == 1, "...and fail without it")
    # ...and the switch excuses a stop that did not move, never a diagnostic.
    for step, old, bad_text in (
            ("step-over", "MARK step-over ...\n28\t",
             "MARK step-over ...\nProgram received signal SIGSEGV, Segmentation fault.\n28\t"),
            ("step-into", "MARK step-into ...\n28\t", "MARK step-into ...\nCommand aborted.\n28\t"),
            ("finish", "MARK finish ...\n", "MARK finish ...\nRemote connection closed\n")):
        bad = stuck.replace(old, bad_text, 1)
        check(bad != stuck, f"control for {step} with the switch changes nothing")
        proc = run_checker(bad, "--stepping-unreliable")
        check(proc.returncode == 1, f"{step}: a diagnostic must fail with --stepping-unreliable too")
        check(step in proc.stderr, f"it must name {step}: {proc.stderr}")
    proc = run_checker(stuck.replace("MARK disable-and-resume OK total=3", "MARK disable-and-resume OK total=0", 1),
                       "--stepping-unreliable")
    check(proc.returncode == 1, "--stepping-unreliable must not excuse the resume")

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
    check(list(dict.fromkeys(marks)) == mod.STEPS,
          f"the command file's steps are not the checker's, in order: {marks}")

    if failures:
        for f in failures:
            print(f"FAIL: {f}", file=sys.stderr)
        return 1
    print("PASS: live MARK command file and checker agree")
    return 0


if __name__ == "__main__":
    sys.exit(main())