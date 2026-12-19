#!/usr/bin/env python3
"""Compare a live GDB session log against the expected MARK steps.

The live command file (samples/debug/hello-debug-rpcs3/live-gdb-commands.cmd)
prints ``MARK <name> ...`` before a step runs and a completion line after
it.  A completion line proves nothing on its own: GDB prints it after a
failed command too (the lead's run 2 passed every command with -ex, so
"OK" followed every error).  This script therefore judges the TEXT BETWEEN
the marks, not the completion lines:

  * connect            the target must attach (no "Remote communication
                       error" / "Connection reset" before the next mark)
  * release-wait       the assignment must land (no error text)
  * break-by-name      "Breakpoint 1 at ..." must name accumulate
  * continue-to-break  the stop must be at accumulate (main.c:28)
  * info-registers     the named register list must print, with no
                       "Could not fetch register" (the bare list asks for
                       the vector registers, which RPCS3 refuses)
  * backtrace          frame 0 must be accumulate
  * info-locals        the locals must print (sum, and p at the break)
  * print-local-total  total=0 at the first break
  * print-pointer-deref  p->x=1 p->y=2 name=first
  * x-examine          the memory dump must print
  * watch-variable     RPCS3's server refuses hardware watchpoints
                       ("Could not insert hardware watchpoint"); the step
                       is counted as NOT SUPPORTED, never as a success
  * step-over          the text between the marks must show the move to
                       main.c:29 (or the documented refusal on old builds)
  * step-into          the move to main.c:30
  * finish             "Value returned is" with the returned value
  * disable-and-resume the stop at main.c:33 with total=3
  * quit               arrival only; GDB exits there

usage: gdb-live-markers-check.py LOG

Exit status: 0 when every required step's evidence arrived, 1 otherwise.
"""
import argparse
import re
import sys
from pathlib import Path

# Steps that must show evidence in every session, in command-file order.
# "quit" is the command file's last line: GDB exits there, so it has a
# pre-step MARK line but no evidence to judge; it is checked for arrival.
REQUIRED = [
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
    "disable-and-resume",
]
REQUIRED_ARRIVAL_ONLY = ["quit"]

# Steps the emulator's server may refuse (measured limits); reported, not fatal.
# watch-variable is refused by RPCS3's GDB server (hardware watchpoints),
# so it is expected to be NOT supported, not expected to succeed.
OPTIONAL = [
    "watch-variable",
    "step-over",
    "step-into",
    "finish",
]

# Text that means a command failed, wherever it appears between marks.
FAILURE_TEXT = re.compile(
    r"Could not insert hardware watchpoint|Could not fetch register|"
    r"Remote communication error|Connection reset|Remote failure|"
    r"Couldn't insert|does not know how to detach",
    re.IGNORECASE,
)

MARK = re.compile(r"^MARK ([a-z-]+)(?: (.*))?$")


def parse_log(text):
    """Return (order, sections): the MARK names in arrival order and, per
    name, the list of text lines that appeared between its pre-step mark and
    the next mark (the evidence for that step)."""
    order = []
    sections = {}
    current = None
    for line in text.splitlines():
        m = MARK.match(line.strip())
        if m:
            name = m.group(1)
            order.append(name)
            current = name
            sections.setdefault(name, [])
            continue
        if current is not None:
            sections[current].append(line)
    return order, sections


def section_text(sections, name):
    return "\n".join(sections.get(name, []))


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("log", type=Path, help="captured GDB session log")
    args = ap.parse_args()

    text = args.log.read_text(encoding="utf-8", errors="replace")
    order, sections = parse_log(text)

    failures = []
    print(f" MARK lines seen: {len(order)}")
    for name in dict.fromkeys(order):
        tag = "required" if name in REQUIRED else ("optional" if name in OPTIONAL else "extra")
        print(f"  MARK {name:<22} [{tag}]")

    seen = set(order)
    for name in REQUIRED:
        if name not in seen:
            failures.append(f"required step never arrived: {name}")
    for name in REQUIRED_ARRIVAL_ONLY:
        if name not in seen:
            failures.append(f"required step never arrived: {name}")

    # No failure text may appear anywhere in a required step's section.
    for name in REQUIRED:
        body = section_text(sections, name)
        m = FAILURE_TEXT.search(body)
        if m:
            failures.append(f"required step '{name}' carries failure text: {m.group(0)!r}")

    # connect: the target must attach.  A connection reset right after
    # attaching is a real failure (the lead saw it once on a memory-short
    # PC); it must not be silently accepted.
    if "connect" in seen:
        body = section_text(sections, "connect")
        if re.search(r"Connection reset|Remote communication error", body, re.IGNORECASE):
            failures.append("connect: the target disconnected during attach")

    # break-by-name: must name accumulate.
    if "break-by-name" in seen:
        body = section_text(sections, "break-by-name")
        if not re.search(r"Breakpoint 1 at .*accumulate", body):
            failures.append("break-by-name: no 'Breakpoint 1 at ... accumulate'")

    # continue-to-break: the stop must be at accumulate (main.c:28).
    if "continue-to-break" in seen:
        body = section_text(sections, "continue-to-break")
        if not re.search(r"accumulate|main\.c.*28", body, re.IGNORECASE):
            failures.append("continue-to-break: did not stop at accumulate")

    # info-registers: the named list must print, no fetch refusal.
    if "info-registers" in seen:
        body = section_text(sections, "info-registers")
        if not re.search(r"\bpc\b|\blr\b|\br1\b", body, re.IGNORECASE):
            failures.append("info-registers: no registers printed")

    # backtrace: frame 0 must be accumulate.
    if "backtrace" in seen:
        body = section_text(sections, "backtrace")
        if not re.search(r"accumulate", body):
            failures.append("backtrace: frame 0 is not accumulate")

    # info-locals: the locals must print.
    if "info-locals" in seen:
        body = section_text(sections, "info-locals")
        if not re.search(r"\bsum\b|\bp\b", body, re.IGNORECASE):
            failures.append("info-locals: no locals printed")

    # print-local-total: total=0 at the first break.
    if "print-local-total" in seen:
        body = section_text(sections, "print-local-total")
        m = re.search(r"total=(-?\d+)", body)
        if not m:
            failures.append("print-local-total: no total= value")
        elif m.group(1) != "0":
            failures.append(f"print-local-total: total={m.group(1)}, expected 0 at the first break")

    # print-pointer-deref: p->x=1 p->y=2 name=first.
    if "print-pointer-deref" in seen:
        body = section_text(sections, "print-pointer-deref")
        if not re.search(r"p->x=1\b", body) or not re.search(r"p->y=2\b", body):
            failures.append("print-pointer-deref: expected p->x=1 p->y=2")
        if not re.search(r"name=first", body):
            failures.append("print-pointer-deref: expected name=first")

    # x-examine: the memory dump must print.
    if "x-examine" in seen:
        body = section_text(sections, "x-examine")
        if not re.search(r"0x[0-9a-f]+:", body, re.IGNORECASE):
            failures.append("x-examine: no memory dump")

    # watch-variable: RPCS3 refuses hardware watchpoints; count it as NOT
    # supported, never as a success.  A log that shows the watchpoint
    # actually working would be surprising but is not a failure.
    if "watch-variable" in seen:
        body = section_text(sections, "watch-variable")
        if re.search(r"Could not insert hardware watchpoint", body, re.IGNORECASE):
            print("  note: watch-variable refused by the server (expected on RPCS3)")
        else:
            print("  note: watch-variable not refused in this log")

    # step-over / step-into / finish: the move must show, or the documented
    # refusal on old builds.  On v0.0.43-20572 all three work.
    for name, expect_line in (("step-over", r"main\.c.*29"),
                              ("step-into", r"main\.c.*30")):
        if name in seen:
            body = section_text(sections, name)
            if not re.search(expect_line, body) and not re.search(
                    r"Could not insert|unreliable|refus", body, re.IGNORECASE):
                failures.append(f"{name}: did not move to the expected line")

    if "finish" in seen:
        body = section_text(sections, "finish")
        if not re.search(r"Value returned is", body, re.IGNORECASE) and not re.search(
                r"Could not insert|unreliable|refus", body, re.IGNORECASE):
            failures.append("finish: no 'Value returned is'")

    # disable-and-resume: the stop at main.c:33 with total=3.
    if "disable-and-resume" in seen:
        body = section_text(sections, "disable-and-resume")
        m = re.search(r"total=(-?\d+)", body)
        if not m:
            failures.append("disable-and-resume: no total= value")
        elif m.group(1) != "3":
            failures.append(f"disable-and-resume: total={m.group(1)}, expected 3")

    if failures:
        for f in failures:
            print(f"FAIL: {f}", file=sys.stderr)
        return 1
    print("PASS: every required step's evidence arrived")
    return 0


if __name__ == "__main__":
    sys.exit(main())