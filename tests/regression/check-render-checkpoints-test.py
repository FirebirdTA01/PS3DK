#!/usr/bin/env python3
"""Test for check-render-checkpoints.py.

Writes its own PNG files in a temporary directory, calls the checker as a
subprocess, and checks both the exit code and the printed text.
"""

import os
import struct
import subprocess
import sys
import tempfile
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
CHECKER = os.path.join(HERE, "check-render-checkpoints.py")

FAILURES = []
CHECKS = 0


def check(name, ok, detail=""):
    global CHECKS
    CHECKS += 1
    if not ok:
        FAILURES.append(name)
        print("FAIL %s %s" % (name, detail))


# ---------------------------------------------------------------- PNG writer

def _png_chunk(tag, data):
    return (struct.pack(">I", len(data)) + tag + data
            + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF))


def write_png(path, width, height, rows, colour_type=2, filter_mode=0,
              bit_depth=8, interlace=0):
    """rows: height rows of width pixels, each (R, G, B) or (R, G, B, A).
    filter_mode selects which of the five row filters the encoder applies.
    bit_depth and interlace are written into IHDR for the reject tests."""
    bpp = 3 if colour_type == 2 else 4
    stride = width * bpp

    def filt(prev, cur, mode):
        if mode == 0:
            return bytes(cur)
        prev_row = prev if prev is not None else bytearray(stride)
        out = bytearray(stride)
        if mode == 1:  # Sub
            for i in range(stride):
                left = cur[i - bpp] if i >= bpp else 0
                out[i] = (cur[i] - left) & 0xFF
        elif mode == 2:  # Up
            for i in range(stride):
                out[i] = (cur[i] - prev_row[i]) & 0xFF
        elif mode == 3:  # Average
            for i in range(stride):
                left = cur[i - bpp] if i >= bpp else 0
                out[i] = (cur[i] - ((left + prev_row[i]) >> 1)) & 0xFF
        elif mode == 4:  # Paeth
            for i in range(stride):
                left = cur[i - bpp] if i >= bpp else 0
                upleft = prev_row[i - bpp] if i >= bpp else 0
                up = prev_row[i]
                p = left + up - upleft
                pa, pb, pc = abs(p - left), abs(p - up), abs(p - upleft)
                if pa <= pb and pa <= pc:
                    pred = left
                elif pb <= pc:
                    pred = up
                else:
                    pred = upleft
                out[i] = (cur[i] - pred) & 0xFF
        else:
            raise ValueError("bad filter_mode")
        return bytes(out)

    out = bytearray(b"\x89PNG\r\n\x1a\n")
    ihdr = struct.pack(">IIBBBBB", width, height, bit_depth, colour_type,
                       0, 0, interlace)
    out += _png_chunk(b"IHDR", ihdr)
    idat = bytearray()
    prev = None
    for y in range(height):
        cur = bytearray()
        for px in rows[y]:
            cur += bytes(px)
        idat += bytes([filter_mode])
        idat += filt(prev, cur, filter_mode)
        prev = cur
    out += _png_chunk(b"IDAT", zlib.compress(bytes(idat), 9))
    out += _png_chunk(b"IEND", b"")
    with open(path, "wb") as f:
        f.write(bytes(out))


def checker(args):
    return subprocess.run([sys.executable, CHECKER] + args,
                          capture_output=True, text=True)


def expect_case(name, args, want_code, want_substrs=None):
    r = checker(args)
    check(name + ":exit", r.returncode == want_code,
          "want %d got %d, stderr=%r stdout=%r"
          % (want_code, r.returncode, r.stderr, r.stdout))
    for s in (want_substrs or []):
        check(name + ":text", s in r.stdout,
              "missing %r in:\n%s" % (s, r.stdout))
    return r


def expect_exit2(name, args, reason_word):
    """exit 2 with exactly one stderr line naming the reason, and no
    'checkpoints:' line on stdout."""
    r = checker(args)
    check(name + ":exit", r.returncode == 2,
          "want 2 got %d, stderr=%r" % (r.returncode, r.stderr))
    check(name + ":no-checkpoints-line",
          "checkpoints:" not in r.stdout,
          "stdout has a checkpoints line: %r" % r.stdout)
    err_lines = [l for l in r.stderr.splitlines() if l.strip()]
    check(name + ":stderr-one-line", len(err_lines) == 1,
          "expected one stderr line, got %d: %r" % (len(err_lines), r.stderr))
    if err_lines:
        check(name + ":stderr-reason", reason_word in err_lines[0],
              "reason word %r not in: %r" % (reason_word, err_lines[0]))


def write_cp(path, lines):
    with open(path, "w") as f:
        f.write("\n".join(lines) + "\n")


def solid(width, height, colour):
    return [[tuple(colour)] * width for _ in range(height)]


def quarters(width, height, colours):
    """colours order: top-left, top-right, bottom-left, bottom-right."""
    tl, tr, bl, br = colours
    rows = []
    for y in range(height):
        top = y < height // 2
        row = []
        for x in range(width):
            left = x < width // 2
            row.append(tl if (top and left) else tr if (top and not left)
                       else bl if (not top and left) else br)
        rows.append(row)
    return rows


def varying(width, height):
    """A picture whose neighbouring pixels all differ."""
    return [[((x * 7 + y * 3) & 0xFF, (x * 3 + y) & 0xFF, (x + y * 5) & 0xFF)
             for x in range(width)] for y in range(height)]


def main():
    with tempfile.TemporaryDirectory(prefix="crc-test-") as tmp:
        run_tests(tmp)
    print("%d checks, %d failed" % (CHECKS, len(FAILURES)))
    sys.exit(1 if FAILURES else 0)


# The six points of case (e): capture 2560x1600 bars 0 80, colours
# cols = [(255,0,0) TL, (0,0,255) TR, (0,255,0) BL, (255,255,0) BR].
def six_points():
    return ["# capture: 2560x1600 bars 0 80",
            "0 80 255 0 0 0",
            "2559 1519 255 255 0 0",
            "1279 800 0 255 0 0",
            "1280 800 255 255 0 0",
            "1280 80 0 0 255 0",
            "0 1519 0 255 0 0"]


def run_tests(tmp):
    cols = [(255, 0, 0), (0, 0, 255), (0, 255, 0), (255, 255, 0)]

    # (a) 3 points right = 0
    img = os.path.join(tmp, "a.png")
    cp = os.path.join(tmp, "a.txt")
    write_png(img, 64, 64, solid(64, 64, (10, 20, 30)))
    write_cp(cp, ["# a test", "# capture: 64x64 bars 0 0",
                  "0 0 10 20 30 0", "63 63 10 20 30 0", "32 16 10 20 30 0"])
    expect_case("a", [img, cp], 0, ["checkpoints: 3 points, 0 failed"])

    # (b) one wrong colour = 1, and the line names that point
    write_cp(cp, ["# capture: 64x64 bars 0 0",
                  "0 0 10 20 30 0", "5 5 99 20 30 0", "32 16 10 20 30 0"])
    expect_case("b", [img, cp], 1,
                ["FAIL 5 5", "wanted 99", "checkpoints: 3 points, 1 failed"])

    # (c) difference equal to the tolerance = 0
    write_cp(cp, ["# capture: 64x64 bars 0 0", "1 2 5 15 35 5"])
    expect_case("c", [img, cp], 0, ["checkpoints: 1 points, 0 failed"])

    # (d) difference tolerance + 1 = 1, once each for R, G and B
    write_cp(cp, ["# capture: 64x64 bars 0 0",
                  "3 3 11 20 30 0", "3 3 10 21 30 0", "3 3 10 20 31 0"])
    expect_case("d", [img, cp], 1, ["checkpoints: 3 points, 3 failed"])

    # (e) capture 2560x1600 bars 0 80 on a 1280x720 picture with four
    # quarters; the points directly left and right of the middle line
    # (x=1279 and x=1280) meet the two different quarters
    img_e = os.path.join(tmp, "e.png")
    cp_e = os.path.join(tmp, "e.txt")
    write_png(img_e, 1280, 720, quarters(1280, 720, cols))
    write_cp(cp_e, six_points())
    expect_case("e", [img_e, cp_e], 0, ["checkpoints: 6 points, 0 failed"])

    # (f) a 1280x800 picture: rows 0..39 and 760..799 black, between them
    # the four quarters as in (e).  With --bars 0 40 the six points of (e)
    # pass; without --bars the aspect check refuses; a picture with bars
    # left and right (720 rows, 1280+2*40 columns, --bars 40 0) also passes.
    img_f = os.path.join(tmp, "f.png")
    cp_f = os.path.join(tmp, "f.txt")
    inner = quarters(1280, 720, cols)
    black = [(0, 0, 0)] * 1280
    write_png(img_f, 1280, 800, [black] * 40 + inner + [black] * 40)
    write_cp(cp_f, six_points())
    expect_case("f-bars", [img_f, cp_f, "--bars", "0", "40"], 0,
                ["checkpoints: 6 points, 0 failed"])
    expect_exit2("f-no-bars", [img_f, cp_f], "aspect")

    img_f2 = os.path.join(tmp, "f2.png")
    cp_f2 = os.path.join(tmp, "f2.txt")
    black_cols = [(0, 0, 0)] * 40
    rows_f2 = [black_cols + row + black_cols for row in quarters(1280, 720, cols)]
    write_png(img_f2, 1360, 720, rows_f2)
    write_cp(cp_f2, six_points())
    expect_case("f2-side-bars", [img_f2, cp_f2, "--bars", "40", "0"], 0,
                ["checkpoints: 6 points, 0 failed"])

    # (g) every exit 2 reason, one case each
    good_cp = os.path.join(tmp, "good.txt")
    write_cp(good_cp, ["# capture: 64x64 bars 0 0", "1 2 3 4 5 6"])

    cp_g1 = os.path.join(tmp, "g1.txt")
    write_cp(cp_g1, ["1 2 3 4 5 6"])
    expect_exit2("g-no-capture", [img, cp_g1], "capture")

    cp_g2 = os.path.join(tmp, "g2.txt")
    write_cp(cp_g2, ["# capture: 64x64 bars 0 0", "# capture: 64x64 bars 0 0",
                     "1 2 3 4 5 6"])
    expect_exit2("g-capture-twice", [img, cp_g2], "capture")

    cp_g3 = os.path.join(tmp, "g3.txt")
    write_cp(cp_g3, ["# capture: hello world", "1 2 3 4 5 6"])
    expect_exit2("g-capture-malformed", [img, cp_g3], "capture")

    # 4b: the capture line must match exactly
    cp_g3b = os.path.join(tmp, "g3b.txt")
    write_cp(cp_g3b, ["# capture: 64 64 bars 0 0", "1 2 3 4 5 6"])
    expect_exit2("g-capture-no-x", [img, cp_g3b], "capture")

    cp_g3c = os.path.join(tmp, "g3c.txt")
    write_cp(cp_g3c, ["# capture: 64x64 0 0", "1 2 3 4 5 6"])
    expect_exit2("g-capture-no-bars-word", [img, cp_g3c], "capture")

    cp_g3d = os.path.join(tmp, "g3d.txt")
    write_cp(cp_g3d, ["# capture: 64x64 bars -1 0", "1 2 3 4 5 6"])
    expect_exit2("g-capture-negative", [img, cp_g3d], "capture")

    cp_g4 = os.path.join(tmp, "g4.txt")
    write_cp(cp_g4, ["# capture: 64x64 bars 0 0"])
    expect_exit2("g-no-points", [img, cp_g4], "points")

    cp_g5 = os.path.join(tmp, "g5.txt")
    write_cp(cp_g5, ["# capture: 64x64 bars 0 0", "1 2 3 4 5"])
    expect_exit2("g-not-six", [img, cp_g5], "six")

    cp_g6 = os.path.join(tmp, "g6.txt")
    write_cp(cp_g6, ["# capture: 64x64 bars 0 0", "1 2 3 4 256 0"])
    expect_exit2("g-channel-range", [img, cp_g6], "0..255")

    cp_g7 = os.path.join(tmp, "g7.txt")
    write_cp(cp_g7, ["# capture: 64x64 bars 0 0", "1 2 3 4 5 256"])
    expect_exit2("g-tolerance-range", [img, cp_g7], "0..255")

    # point in the bars: capture 64x224 bars 0 80 has aspect 1.0 like the
    # 64x64 picture; y=40 lies inside the top bar
    cp_g8 = os.path.join(tmp, "g8.txt")
    write_cp(cp_g8, ["# capture: 64x224 bars 0 80", "10 40 1 2 3 0"])
    expect_exit2("g-point-in-bars", [img, cp_g8], "bars")

    cp_g9 = os.path.join(tmp, "g9.txt")
    write_cp(cp_g9, ["# capture: 64x64 bars 0 0", "100 2 3 4 5 0"])
    expect_exit2("g-outside-capture", [img, cp_g9], "bars")

    cp_g10 = os.path.join(tmp, "g10.txt")
    write_cp(cp_g10, ["# capture: 64x64 bars 40 0", "1 2 3 4 5 0"])
    expect_exit2("g-no-picture", [img, cp_g10], "bars")

    cp_g11 = os.path.join(tmp, "g11.txt")
    write_cp(cp_g11, ["# capture: 64x64 bars 0 0", "1 2 3 4 5 0"])
    img_asp = os.path.join(tmp, "aspect.png")
    write_png(img_asp, 64, 32, solid(64, 32, (1, 2, 3)))
    expect_exit2("g-aspect", [img_asp, cp_g11], "aspect")

    cp_g12 = os.path.join(tmp, "g12.txt")
    write_cp(cp_g12, ["# capture: 64x64 bars 0 0", "# frame: 120",
                      "1 2 3 4 5 0"])
    expect_exit2("g-frame-missing", [img, cp_g12], "frame")
    expect_exit2("g-frame-different", [img, cp_g12, "--frame", "5"], "frame")
    expect_exit2("g-frame-extra", [img, good_cp, "--frame", "120"], "frame")

    cp_g13 = os.path.join(tmp, "g13.txt")
    write_cp(cp_g13, ["# capture: 64x64 bars 0 0", "1 2 3 4 5 0"])
    bad_png = os.path.join(tmp, "bad.png")
    with open(bad_png, "wb") as f:
        f.write(b"not a png")
    expect_exit2("g-picture-unreadable", [bad_png, cp_g13], "readable")

    # 4c: --bars with a negative number = exit 2
    expect_exit2("g-bars-negative", [img, good_cp, "--bars", "-1", "0"],
                 "negative")

    # 4e: one picture with 16 bit and one interlaced = exit 2
    img_16 = os.path.join(tmp, "deep.png")
    write_png(img_16, 64, 64, solid(64, 64, (1, 2, 3)), bit_depth=16)
    expect_exit2("g-16bit", [img_16, good_cp], "unsupported")

    img_il = os.path.join(tmp, "interlaced.png")
    write_png(img_il, 64, 64, solid(64, 64, (1, 2, 3)), interlace=1)
    expect_exit2("g-interlaced", [img_il, good_cp], "unsupported")

    # round 3: a CHECKPOINTS file that does not exist
    missing_cp = os.path.join(tmp, "does-not-exist.txt")
    expect_exit2("g-checkpoints-missing", [img, missing_cp], "readable")

    # round 3: a second '# frame:' line
    cp_g14 = os.path.join(tmp, "g14.txt")
    write_cp(cp_g14, ["# capture: 64x64 bars 0 0", "# frame: 120",
                      "# frame: 121", "1 2 3 4 5 0"])
    expect_exit2("g-frame-twice", [img, cp_g14], "frame")

    # round 3: a good capture line AND a malformed one
    cp_g15 = os.path.join(tmp, "g15.txt")
    write_cp(cp_g15, ["# capture: 64x64 bars 0 0",
                      "# capture: hello world", "1 2 3 4 5 0"])
    expect_exit2("g-capture-good-and-malformed", [img, cp_g15], "capture")

    # round 3: a picture with width 0
    img_zero = os.path.join(tmp, "zero-width.png")
    write_png(img_zero, 0, 64, [[] for _ in range(64)])
    expect_exit2("g-picture-zero-width", [img_zero, good_cp], "picture")

    # the aspect may differ by exactly 1 percent, and not by more
    cp_one = os.path.join(tmp, "one-percent.txt")
    write_cp(cp_one, ["# capture: 100x100 bars 0 0", "0 0 1 2 3 0"])
    for w, h, fits in ((99, 100, True), (101, 100, True),
                       (98, 100, False), (102, 100, False)):
        img_one = os.path.join(tmp, "one-%d.png" % w)
        write_png(img_one, w, h, solid(w, h, (1, 2, 3)))
        if fits:
            expect_case("g-aspect-%dx%d" % (w, h), [img_one, cp_one], 0,
                        ["checkpoints: 1 points, 0 failed"])
        else:
            expect_exit2("g-aspect-%dx%d" % (w, h), [img_one, cp_one], "aspect")

    # a PNG that was cut off: without IEND, inside IEND, and with a chunk
    # that claims more bytes than the file has
    whole = os.path.join(tmp, "whole.png")
    write_png(whole, 4, 4, solid(4, 4, (1, 2, 3)))
    with open(whole, "rb") as f:
        png = f.read()
    cp_cut = os.path.join(tmp, "cut.txt")
    write_cp(cp_cut, ["# capture: 4x4 bars 0 0", "0 0 1 2 3 0"])
    expect_case("g-png-whole", [whole, cp_cut], 0,
                ["checkpoints: 1 points, 0 failed"])
    long_chunk = png[:-12] + struct.pack(">I", 100) + b"tEXt" + b"abc"
    for name, data in (("no-iend", png[:-12]), ("half-iend", png[:-4]),
                       ("long-chunk", long_chunk)):
        cut = os.path.join(tmp, name + ".png")
        with open(cut, "wb") as f:
            f.write(data)
        expect_exit2("g-png-" + name, [cut, cp_cut], "readable")

    # (h) each of the five PNG row filters, once RGB and once RGBA, with a
    # picture whose neighbouring pixels differ
    rows = varying(16, 16)
    for mode in range(5):
        img_h = os.path.join(tmp, "h%d.png" % mode)
        write_png(img_h, 16, 16, rows, colour_type=2, filter_mode=mode)
        cp_h = os.path.join(tmp, "h%d.txt" % mode)
        pts = ["%d %d %d %d %d 0" % (x, y,
                                      (x * 7 + y * 3) & 0xFF,
                                      (x * 3 + y) & 0xFF,
                                      (x + y * 5) & 0xFF)
               for x, y in [(0, 0), (15, 15), (7, 8), (3, 12)]]
        write_cp(cp_h, ["# capture: 16x16 bars 0 0"] + pts)
        expect_case("h-filter%d-rgb" % mode, [img_h, cp_h], 0,
                    ["checkpoints: 4 points, 0 failed"])

        rows_a = [[px + (255,) for px in row] for row in rows]
        img_ha = os.path.join(tmp, "ha%d.png" % mode)
        write_png(img_ha, 16, 16, rows_a, colour_type=6, filter_mode=mode)
        expect_case("h-filter%d-rgba" % mode, [img_ha, cp_h], 0,
                    ["checkpoints: 4 points, 0 failed"])


if __name__ == "__main__":
    main()