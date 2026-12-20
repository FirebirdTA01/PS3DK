#!/usr/bin/env python3
"""Judge the log of one live GDB session on samples/debug/hello-debug-rpcs3.

The session is samples/debug/hello-debug-rpcs3/live-gdb-commands.gdb: it
prints ``MARK <name> ...`` before a step and ``MARK <name> OK[ values]``
after it.  GDB prints the completion line after a failed command too, so a
completion line proves nothing: every step is judged by the text GDB printed
between its two marks, and by the values on the completion line where the
step prints some.

The log must be ONE session: every step once, in the order of the command
file, nothing between a completion line and the next step's mark, no failure
text anywhere, and inside a step only the lines that step prints when it
works (ALLOWED below), so a diagnostic nobody thought of is refused too.

  connect             the stop address GDB reports after attaching
  release-wait        the wait flag read back as 1
  break-by-name       "Breakpoint 1 at 0x...: file ...main.c, line 28."
  continue-to-break   "Breakpoint 1, accumulate (p=..., total=0) at ...main.c:28"
  info-registers      pc, lr, r1, r3 and cr, each with a value; pc in
                      accumulate, lr in main
  backtrace           #0 accumulate, #1 main at main.c:39
  info-locals         sum with a number
  print-local-total   total=0
  print-pointer-deref p->x=1 p->y=2 name=first
  x-examine           four lines of four words
  step-over           the source line 29
  step-into           the source line 30
  finish              back in main at main.c:39, "Value returned is $N = 3"
  disable-and-resume  the temporary breakpoint at main.c:33 with total=3
  quit                arrival; after it only GDB's detach notice and, if the
                      caller appended one, a "gdb rc=0" line

--stepping-unreliable accepts a server on which step-over, step-into and
finish do not move (RPCS3 v0.0.42-19958 was measured like that): those three
steps may then show any stop (a source line, a frame) but still no other
text.  Everything else is judged the same.

usage: gdb-live-markers-check.py [--stepping-unreliable] LOG

Exit status: 0 when every step's evidence is there, 1 otherwise.
"""
import argparse
import re
import sys
from pathlib import Path

# The steps in the order of the command file.
STEPS = [
    "connect",
    "release-wait",
    "break-by-name",
    "continue-to-break",
    "info-registers",
    "backtrace",
    "info-locals",
    "print-local-total",
    "print-pointer-deref",
    "x-examine",
    "step-over",
    "step-into",
    "finish",
    "disable-and-resume",
    "quit",
]
STEPPING = ["step-over", "step-into", "finish"]
# Kept for the self-check, which compares these with the command file.
REQUIRED = [s for s in STEPS if s not in STEPPING and s != "quit"]
REQUIRED_ARRIVAL_ONLY = ["quit"]
OPTIONAL = list(STEPPING)

# Text that means a command failed, wherever it stands in the log.
FAILURE_TEXT = re.compile(
    r"Error in sourced command file|No symbol |Cannot access memory|"
    r"Could not |Couldn't |Remote communication error|Connection reset|"
    r"Connection timed out|Connection refused|Remote failure|remote failure|"
    r"The program is not being run|No stack\.|No frame selected|"
    r"<optimized out>|<error:|Cannot insert|not defined|received signal|"
    r"Command aborted|Remote connection closed|exited with code|exited normally|"
    r"gdb rc=",
)
# Lines a step may print, and nothing else: a diagnostic nobody listed above
# (a signal stop, "Command aborted.", a closed connection) is then refused
# because it is not one of these, whatever its wording.
FRAME = r"(?:0x[0-9a-f]+ in )?[.\w]+ \(.*\)(?: at .+:\d+)?"
ALLOWED = {
    "connect": [r"0x[0-9a-f]{16} in \S+ \(.*\) at .+:\d+",
                # RPCS3 stops at the entry before any symbol is known: the early
                # 0x0000000000000000 in ?? () frame is the connect-only stop.
                r"0x0{16} in \?\? \(\)",
                r"\d+\t.*",
                r"warning: \d+\t.+: No such file or directory"],
    "release-wait": [],
    "break-by-name": [r"Breakpoint 1 at 0x[0-9a-f]+: file .+, line \d+\."],
    "continue-to-break": [r"Breakpoint 1, " + FRAME, r"28\t.*"],
    "info-registers": [r"(?:pc|lr|r1|r3|cr)\s+0x[0-9a-f]+\s+\S.*"],
    "backtrace": [r"#\d+\s+" + FRAME],
    "info-locals": [r"sum = -?\d+"],
    "print-local-total": [],
    "print-pointer-deref": [],
    "x-examine": [r"0x[0-9a-f]+(?: <[^>]+>)?:(?:\t0x[0-9a-f]{8}){4}"],
    "step-over": [r"29\t.*"],
    "step-into": [r"30\t.*"],
    "finish": [r"Run till exit from #0\s+" + FRAME, FRAME, r"39\t.*", r"Value returned is \$\d+ = -?\d+"],
    "disable-and-resume": [r"Temporary breakpoint \d+ at 0x[0-9a-f]+: file .+, line \d+\.",
                           r"Temporary breakpoint \d+, " + FRAME, r"33\t.*"],
}
# With --stepping-unreliable the three stepping steps may show any stop: a
# source line, a frame, the enabled breakpoint hit again, and finish's own
# two lines.  Still nothing else.
ALLOWED_UNRELIABLE = [r"\d+\t.*", FRAME, r"Breakpoint \d+, " + FRAME, r"Run till exit from #0\s+" + FRAME,
                      r"Value returned is \$\d+ = -?\d+"]

# The one notice a good session ends with: RPCS3's server has no detach.
DETACH_NOTICE = "Remote doesn't know how to detach"

MARK = re.compile(r"^MARK ([a-z-]+) (.*)$")
SRC = r"[^\n]*main\.c"   # a path may hold blanks


def parse_log(text, failures):
    """Split the log into steps.  Returns {name: (lines, values)}: the lines
    between the step's two marks and the text after OK on its completion
    line.  Anything that is not one session in the file's order is recorded
    as a failure."""
    steps = {}
    tail = []                  # lines after MARK quit
    expected = 0               # index into STEPS of the next step to open
    current = None             # step whose "..." mark is open
    for raw in text.splitlines():
        line = raw.rstrip("\r")
        m = MARK.match(line)
        if not m:
            if current == "quit":
                tail.append(line)
            elif current is not None:
                steps[current][0].append(line)
            elif line.strip():
                failures.append(f"text outside any step: {line.strip()[:60]!r}")
            continue
        name, rest = m.group(1), m.group(2)
        if rest == "...":
            if current is not None and current != "quit":
                failures.append(f"step '{current}' has no completion line")
            if expected >= len(STEPS) or name != STEPS[expected]:
                want = STEPS[expected] if expected < len(STEPS) else "nothing more"
                failures.append(f"step '{name}' out of order or repeated (expected {want})")
                current = None
                continue
            expected += 1
            current = name
            steps[name] = ([], None)
        elif rest == "OK" or rest.startswith("OK "):
            if name != current or name == "quit":
                failures.append(f"completion line of '{name}' without its step open")
                continue
            steps[name] = (steps[name][0], rest[2:].strip())
            current = None
        else:
            failures.append(f"unreadable mark line: {line[:60]!r}")
    if current is not None and current != "quit":
        failures.append(f"step '{current}' has no completion line")
    for name in STEPS[expected:]:
        failures.append(f"step never arrived: {name}")
    return steps, tail


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("log", type=Path, help="captured GDB session log")
    ap.add_argument("--stepping-unreliable", action="store_true",
                    help="do not judge step-over, step-into and finish")
    args = ap.parse_args()

    text = args.log.read_text(encoding="utf-8", errors="replace")
    failures = []
    steps, tail = parse_log(text, failures)

    def body(name):
        return "\n".join(steps[name][0]) if name in steps else ""

    def values(name):
        return steps[name][1] if name in steps else None

    def need(name, ok, what):
        if name in steps and not ok:
            failures.append(f"{name}: {what}")

    def has(name, pattern):
        return re.search(pattern, body(name), re.MULTILINE) is not None

    # Failure text anywhere, in any step and after quit.
    for lineno, line in enumerate(text.splitlines(), 1):
        if DETACH_NOTICE in line or (line in tail and re.fullmatch(r"gdb rc=-?\d+", line.strip())):
            continue
        m = FAILURE_TEXT.search(line)
        if m:
            step = next((n for n in steps if line.rstrip("\r") in steps[n][0]), "the log")
            failures.append(f"{step}: failure text on line {lineno}: {m.group(0).strip()!r}")

    # Every line of a step is one the step may print.
    for name, (lines, _) in steps.items():
        allowed = ALLOWED.get(name, [])
        if args.stepping_unreliable and name in STEPPING:
            allowed = ALLOWED_UNRELIABLE
        for line in lines:
            if line.strip() and not any(re.fullmatch(p, line) for p in allowed):
                failures.append(f"{name}: unexpected text: {line.strip()[:70]!r}")

    # After quit: only the detach notice and the caller's exit status.
    for line in tail:
        s = line.strip()
        if not s or s == DETACH_NOTICE:
            continue
        m = re.fullmatch(r"gdb rc=(-?\d+)", s)
        if m:
            if m.group(1) != "0":
                failures.append(f"quit: GDB ended with status {m.group(1)}")
            continue
        failures.append(f"quit: unexpected text after it: {s[:60]!r}")

    for name in STEPS:
        if name in steps and name != "quit" and values(name) is None:
            pass  # already reported as "no completion line"

    # connect: RPCS3's server stops at the entry before any symbol is known, so
    # the stop address may be the early 0x0000000000000000 in ?? () frame. That
    # is accepted ONLY here; every later stop must still resolve to a real symbol.
    need("connect", has("connect", r"^0x(?:0{16}|[0-9a-f]{16}) in \S+ \("),
         "no stop address after attaching")
    need("release-wait", values("release-wait") == "go=1",
         f"the wait flag did not read back as 1 (got {values('release-wait')!r})")
    need("break-by-name", has("break-by-name", rf"^Breakpoint 1 at 0x[0-9a-f]+: file {SRC}, line 28\.$"),
         "no 'Breakpoint 1 at 0x...: file ...main.c, line 28.'")
    need("continue-to-break",
         has("continue-to-break", rf"^Breakpoint 1, accumulate \(p=0x[0-9a-f]+ <points>, total=0\) at {SRC}:28$")
         and has("continue-to-break", r"^28\t"),
         "no stop at breakpoint 1 in accumulate, main.c:28, with total=0")
    for reg in ("pc", "lr", "r1", "r3", "cr"):
        need("info-registers", has("info-registers", rf"^{reg}\s+0x[0-9a-f]+\s+\S"),
             f"register {reg} not printed")
    need("info-registers", has("info-registers", r"^pc\s+0x[0-9a-f]+\s+0x[0-9a-f]+ <accumulate\+\d+>$"),
         "pc is not in accumulate")
    need("info-registers", has("info-registers", r"^lr\s+0x[0-9a-f]+\s+0x[0-9a-f]+ <main\+\d+>$"),
         "lr is not in main")
    need("backtrace",
         has("backtrace", rf"^#0\s+accumulate \(p=0x[0-9a-f]+ <points>, total=0\) at {SRC}:28$")
         and has("backtrace", rf"^#1\s+0x[0-9a-f]+ in main \(\) at {SRC}:39$"),
         "not accumulate at main.c:28 called from main at main.c:39")
    need("info-locals", has("info-locals", r"^sum = -?\d+$"), "sum not printed as a number")
    need("print-local-total", values("print-local-total") == "total=0",
         f"expected total=0, got {values('print-local-total')!r}")
    need("print-pointer-deref", values("print-pointer-deref") == "p->x=1 p->y=2 name=first",
         f"expected p->x=1 p->y=2 name=first, got {values('print-pointer-deref')!r}")
    words = re.findall(r"^0x[0-9a-f]+(?: <[^>]+>)?:((?:\t0x[0-9a-f]{8}){4})$",
                       body("x-examine"), re.MULTILINE)
    need("x-examine", len(words) == 4 and len([l for l in steps.get("x-examine", ([], 0))[0] if l.strip()]) == 4,
         "not four lines of four words")

    if args.stepping_unreliable:
        for name in STEPPING:
            if name in steps:
                print(f"  note: {name} not judged (--stepping-unreliable)")
    else:
        need("step-over", has("step-over", r"^29\t"), "did not move to line 29")
        need("step-into", has("step-into", r"^30\t"), "did not move to line 30")
        need("finish",
             has("finish", rf"^0x[0-9a-f]+ in main \(\) at {SRC}:39$")
             and has("finish", r"^Value returned is \$\d+ = 3$"),
             "not back in main at main.c:39 with 'Value returned is $N = 3'")

    # The resume: the temporary breakpoint set at line 33 is the one that
    # stops, in the call for the second point (12 bytes on in ILP32, 16 in
    # LP64), with the first point's sum as total.
    placed = re.search(rf"^Temporary breakpoint (\d+) at 0x[0-9a-f]+: file {SRC}, line 33\.$",
                       body("disable-and-resume"), re.MULTILINE)
    hit = re.search(rf"^Temporary breakpoint (\d+), accumulate \(p=0x[0-9a-f]+ <points\+(\d+)>, total=3\) at {SRC}:33$",
                    body("disable-and-resume"), re.MULTILINE)
    need("disable-and-resume", placed is not None, "no temporary breakpoint set at main.c:33")
    need("disable-and-resume", hit is not None and has("disable-and-resume", r"^33\t"),
         "no stop at a temporary breakpoint in accumulate, main.c:33, with total=3")
    if placed and hit:
        need("disable-and-resume", placed.group(1) == hit.group(1),
             f"stopped at temporary breakpoint {hit.group(1)}, set was {placed.group(1)}")
        need("disable-and-resume", hit.group(2) in ("12", "16"),
             f"p is points+{hit.group(2)}, not the second point (points+12 or points+16)")
    need("disable-and-resume", values("disable-and-resume") == "total=3",
         f"expected total=3, got {values('disable-and-resume')!r}")

    print(f" steps seen: {len(steps)} of {len(STEPS)}")
    if failures:
        for f in dict.fromkeys(failures):
            print(f"FAIL: {f}", file=sys.stderr)
        return 1
    print("PASS: one session, every step's evidence is there")
    return 0


if __name__ == "__main__":
    sys.exit(main())
