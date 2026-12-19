#!/usr/bin/env python3
"""Compare a live GDB session log against the expected MARK steps.

The live command file (samples/debug/hello-debug-rpcs3/live-gdb-commands.cmd)
prints ``MARK <name> ...`` before a step runs and ``MARK <name> OK ...``
(or ``MARK <name> <detail>``) after it.  This script reads a captured GDB
log and reports, per expected step, whether its completion line arrived and
whether its value looked sane.  Steps the emulator's GDB server refuses
(docs/debugging-rpcs3.md: stepping and resuming at an enabled breakpoint are
unreliable) are reported as OPTIONAL, not as failures of the command file:
the command file must keep going past them, and the report says which steps
the server honoured on this RPCS3 build.

usage: gdb-live-markers-check.py LOG

Exit status: 0 when every required step's completion line arrived, 1
otherwise.  The optional steps (watch-variable, step-over, step-into,
finish) are reported but never fail the run.
"""
import argparse
import re
import sys
from pathlib import Path

# Steps that must complete in every session, in command-file order.
# "quit" is the command file's last line: GDB exits there, so it has a
# pre-step MARK line but no completion line; it is checked for arrival,
# not completion.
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
OPTIONAL = [
    "watch-variable",
    "step-over",
    "step-into",
    "finish",
]

# A completion line is "MARK <name> OK ..." or "MARK <name> <detail>"; the
# pre-step line is "MARK <name> ...".
LINE = re.compile(r"^MARK ([a-z-]+)(?: (.*))?$")


def parse_log(text):
    """Return (order, completed): the MARK names in arrival order and the set
    of names whose completion line (anything but the bare '...') arrived."""
    order = []
    completed = set()
    for line in text.splitlines():
        m = LINE.match(line.strip())
        if not m:
            continue
        name, value = m.group(1), (m.group(2) or "").strip()
        order.append(name)
        if value and value != "...":
            completed.add(name)
    return order, completed


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("log", type=Path, help="captured GDB session log")
    args = ap.parse_args()

    text = args.log.read_text(encoding="utf-8", errors="replace")
    order, completed = parse_log(text)

    failures = []
    print(f" MARK lines seen: {len(order)}; completed steps: {len(completed)}")
    for name in dict.fromkeys(order):
        tag = "required" if name in REQUIRED else ("optional" if name in OPTIONAL else "extra")
        state = "completed" if name in completed else "not-completed"
        print(f"  MARK {name:<22} [{tag}] {state}")

    for name in REQUIRED:
        if name not in completed:
            failures.append(f"required step never completed: {name}")
    seen = set(order)
    for name in REQUIRED_ARRIVAL_ONLY:
        if name not in seen:
            failures.append(f"required step never arrived: {name}")
    for name in OPTIONAL:
        if name in completed:
            print(f"  note: optional step '{name}' completed on this server")

    # The resume workaround must leave the program at main.c:33 with the
    # first call's total (3).  Check the value when the step completed.
    value = ""
    for line in text.splitlines():
        m = LINE.match(line.strip())
        if m and m.group(1) == "disable-and-resume":
            value = (m.group(2) or "")
    m = re.search(r"total=(-?\d+)", value)
    if m and m.group(1) != "3":
        failures.append(f"disable-and-resume total={m.group(1)}, expected 3")

    if failures:
        for f in failures:
            print(f"FAIL: {f}", file=sys.stderr)
        return 1
    print("PASS: every required MARK step completed")
    return 0


if __name__ == "__main__":
    sys.exit(main())