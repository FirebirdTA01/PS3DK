#!/usr/bin/env python3
"""Test for the files in tests/regression/render-checkpoints/.

Loads parse_checkpoints from check-render-checkpoints.py (importlib, because
of the hyphens in the name), finds all render-checkpoints/<sample>.txt
and checks for each file: (a) it parses, (b) every point lies inside the
capture and outside the bars, same rule as in main().  Also checks (c) that
exactly 11 files were found, and (d) that hello-psgl-rotating-quad is the
only file that fails to parse, named in KNOWN_WITHOUT_CAPTURE.  (e) Every file
is named after a sample in samples/toolchain/, and (f) samples/ holds no such
file: the release package copies that folder as it is.
"""

import glob
import importlib.util
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
CHECKER = os.path.join(HERE, "check-render-checkpoints.py")
FILES_GLOB = os.path.join(HERE, "render-checkpoints", "*.txt")
SAMPLES = os.path.normpath(os.path.join(HERE, "..", "..", "samples"))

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
    files = sorted(glob.glob(FILES_GLOB))

    check("count", len(files) == 11,
          "expected 11 files, found %d: %s" % (len(files), files))

    parse_failures = set()
    for path in files:
        name = os.path.splitext(os.path.basename(path))[0]
        check("%s:sample" % name,
              os.path.isfile(os.path.join(SAMPLES, "toolchain", name, "CMakeLists.txt")),
              "no sample of this name in samples/toolchain")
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

    # The path below samples/, so that a copied folder counts as well.
    shipped = [path for path in (os.path.relpath(os.path.join(d, f), SAMPLES)
                                 for d, _, names in os.walk(SAMPLES) for f in names)
               if "checkpoints" in path.casefold()]
    check("not-in-samples", not shipped, "would ship with the SDK: %s" % shipped)

    print("%d checks, %d failed" % (CHECKS, len(FAILURES)))
    sys.exit(1 if FAILURES else 0)


if __name__ == "__main__":
    main()
