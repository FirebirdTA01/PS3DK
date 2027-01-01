#!/usr/bin/env python3
"""Test for the render-checkpoints.txt files under samples/toolchain/.

Loads parse_checkpoints from check-render-checkpoints.py (importlib, because
of the hyphens in the name), finds all samples/toolchain/*/render-checkpoints.txt
and checks for each file: (a) it parses, (b) every point lies inside the
capture and outside the bars, same rule as in main().  Also checks (c) that
exactly 11 files were found, and (d) that hello-psgl-rotating-quad is the
only file that fails to parse, named in KNOWN_WITHOUT_CAPTURE.
"""

import glob
import importlib.util
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
CHECKER = os.path.join(HERE, "check-render-checkpoints.py")
SAMPLES_GLOB = os.path.join(HERE, "..", "..", "samples", "toolchain", "*",
                            "render-checkpoints.txt")

KNOWN_WITHOUT_CAPTURE = {"hello-psgl-rotating-quad"}

FAILURES = []
CHECKS = 0


def check(name, ok, detail=""):
    global CHECKS
    CHECKS += 1
    if not ok:
        FAILURES.append(name)
        print("FAIL %s %s" % (name, detail))


def load_parse_checkpoints():
    spec = importlib.util.spec_from_file_location("crc", CHECKER)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod.parse_checkpoints


def main():
    parse_checkpoints = load_parse_checkpoints()
    files = sorted(glob.glob(os.path.normpath(SAMPLES_GLOB)))

    check("count", len(files) == 11,
          "expected 11 files, found %d: %s" % (len(files), files))

    parse_failures = set()
    for path in files:
        name = os.path.basename(os.path.dirname(path))
        try:
            W, H, cbx, cby, frame, points = parse_checkpoints(path)
        except ValueError:
            parse_failures.add(name)
            continue
        # every point lies inside the capture and outside the bars,
        # same rule as in main(): cbx <= x < W - cbx and cby <= y < H - cby
        for x, y, r, g, b, tol in points:
            check("%s:point-in-capture" % name,
                  cbx <= x < W - cbx and cby <= y < H - cby,
                  "point (%d, %d) outside capture %dx%d bars %d %d"
                  % (x, y, W, H, cbx, cby))

    # (d) hello-psgl-rotating-quad is the only file that fails to parse
    check("parse-failures", parse_failures == KNOWN_WITHOUT_CAPTURE,
          "expected only %s to fail, got %s"
          % (KNOWN_WITHOUT_CAPTURE, parse_failures))

    print("%d checks, %d failed" % (CHECKS, len(FAILURES)))
    sys.exit(1 if FAILURES else 0)


if __name__ == "__main__":
    main()
