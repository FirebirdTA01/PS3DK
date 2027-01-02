#!/usr/bin/env python3
"""check-render-checkpoints.py — compare pixel colours at checkpoint points.

Usage: check-render-checkpoints.py PICTURE.png CHECKPOINTS.txt
       [--bars X Y] [--frame N]

CHECKPOINTS.txt: '#' starts a comment. Two comment lines have meaning:
  '# capture: WxH bars bx by'  required, exactly once: the size the points
                               were taken at, and the bars of that capture
  '# frame: N'                 optional: the points hold for this frame only
Every other line: six integers x y R G B tolerance.

--bars X Y describes black columns (left and right) and black rows (top and
bottom) of PICTURE; default 0 0.  They are cut off before the aspect check
and the mapping.

Point coordinates are in capture coordinates, bars included.  A point is
checked against the pixel the mapping sends it to:

  cw = W - 2*bx, ch = H - 2*by          (capture area, bars removed)
  pw_eff = pw - 2*pbx, ph_eff = ph - 2*pby  (picture area, --bars removed)
  px = pbx + ((2*(x-bx)+1)*pw_eff) // (2*cw)
  py = pby + ((2*(y-by)+1)*ph_eff) // (2*ch)

A point passes when abs(measured - wanted) <= tolerance for R, G and B.
Exit 0 all pass; 1 at least one point fails; 2 unusable input.
"""

import re
import struct
import sys
import zlib


def die(msg):
    sys.stderr.write(msg + "\n")
    sys.exit(2)


# ---------------------------------------------------------------- PNG reader

def read_png(path):
    """Return (width, height, pixels) with pixels[y][x] = (R, G, B).
    8-bit colour type 2 and 6, no interlace, all five row filters.
    Raises ValueError on anything else."""
    with open(path, "rb") as f:
        data = f.read()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError("not a PNG file")
    pos = 8
    width = height = None
    colour_type = None
    idat = bytearray()
    while True:
        if pos + 12 > len(data):
            raise ValueError("PNG file is cut off (no IEND chunk)")
        (length,) = struct.unpack(">I", data[pos:pos + 4])
        if pos + 12 + length > len(data):
            raise ValueError("PNG file is cut off inside a chunk")
        tag = data[pos + 4:pos + 8]
        chunk = data[pos + 8:pos + 8 + length]
        pos += 12 + length
        if tag == b"IHDR":
            w, h, depth, ct, comp, filt, interlace = struct.unpack(">IIBBBBB", chunk)
            if depth != 8 or ct not in (2, 6) or interlace != 0:
                raise ValueError("unsupported PNG (need 8-bit RGB/RGBA, non-interlaced)")
            width, height, colour_type = w, h, ct
        elif tag == b"IDAT":
            idat += chunk
        elif tag == b"IEND":
            break
    if width is None:
        raise ValueError("no IHDR chunk")
    raw = zlib.decompress(bytes(idat))
    bpp = 3 if colour_type == 2 else 4
    stride = width * bpp
    if len(raw) != height * (stride + 1):
        raise ValueError("pixel data length does not match IHDR")

    pixels = [[None] * width for _ in range(height)]
    prev = bytearray(stride)
    pos = 0
    for y in range(height):
        ft = raw[pos]
        pos += 1
        line = bytearray(raw[pos:pos + stride])
        pos += stride
        if ft == 0:  # None
            pass
        elif ft == 1:  # Sub
            for i in range(bpp, stride):
                line[i] = (line[i] + line[i - bpp]) & 0xFF
        elif ft == 2:  # Up
            for i in range(stride):
                line[i] = (line[i] + prev[i]) & 0xFF
        elif ft == 3:  # Average
            for i in range(stride):
                left = line[i - bpp] if i >= bpp else 0
                line[i] = (line[i] + ((left + prev[i]) >> 1)) & 0xFF
        elif ft == 4:  # Paeth
            for i in range(stride):
                left = line[i - bpp] if i >= bpp else 0
                upleft = prev[i - bpp] if i >= bpp else 0
                up = prev[i]
                p = left + up - upleft
                pa, pb, pc = abs(p - left), abs(p - up), abs(p - upleft)
                if pa <= pb and pa <= pc:
                    pred = left
                elif pb <= pc:
                    pred = up
                else:
                    pred = upleft
                line[i] = (line[i] + pred) & 0xFF
        else:
            raise ValueError("unknown row filter %d" % ft)
        prev = line
        for x in range(width):
            pixels[y][x] = tuple(line[x * bpp:x * bpp + 3])
    return width, height, pixels


# ---------------------------------------------------------------- checkpoints

CAPTURE_RE = re.compile(r"# capture: (\d+)x(\d+) bars (\d+) (\d+)")
FRAME_RE = re.compile(r"# frame: (\d+)")


def parse_checkpoints(path):
    """Return (W, H, cbx, cby, frame, points). Raises ValueError."""
    capture_seen = 0
    frame_seen = 0
    W = H = cbx = cby = frame = None
    points = []
    with open(path, "r", encoding="utf-8") as f:
        for lineno, line in enumerate(f, 1):
            line = line.strip()
            if not line:
                continue
            if line.startswith("#"):
                m = CAPTURE_RE.fullmatch(line)
                if m:
                    capture_seen += 1
                    if capture_seen > 1:
                        raise ValueError("capture line twice (line %d)" % lineno)
                    W, H, cbx, cby = (int(m.group(i)) for i in range(1, 5))
                elif line.startswith("# capture:"):
                    raise ValueError("malformed capture line (line %d)" % lineno)
                elif line.startswith("# frame:"):
                    frame_seen += 1
                    if frame_seen > 1:
                        raise ValueError("frame line twice (line %d)" % lineno)
                    m2 = FRAME_RE.fullmatch(line)
                    if not m2:
                        raise ValueError("malformed frame line (line %d)" % lineno)
                    frame = int(m2.group(1))
                # any other comment line is ignored
                continue
            parts = line.split()
            if len(parts) != 6:
                raise ValueError("line %d does not have exactly six integers" % lineno)
            try:
                vals = [int(p) for p in parts]
            except ValueError:
                raise ValueError("line %d does not have exactly six integers" % lineno)
            x, y, r, g, b, tol = vals
            if not (0 <= r <= 255 and 0 <= g <= 255 and 0 <= b <= 255
                    and 0 <= tol <= 255):
                raise ValueError("line %d has R, G, B or tolerance outside 0..255" % lineno)
            points.append((x, y, r, g, b, tol))
    if capture_seen != 1:
        raise ValueError("capture line missing or duplicated")
    if not points:
        raise ValueError("no points")
    return W, H, cbx, cby, frame, points


# ---------------------------------------------------------------- main

def main(argv):
    args = argv[1:]
    frame_opt = None
    bars_opt = None
    positional = []
    i = 0
    while i < len(args):
        if args[i] == "--bars":
            if i + 2 >= len(args):
                die("--bars needs two numbers")
            try:
                bars_opt = (int(args[i + 1]), int(args[i + 2]))
            except ValueError:
                die("--bars needs two numbers")
            if bars_opt[0] < 0 or bars_opt[1] < 0:
                die("--bars numbers must not be negative")
            i += 3
            continue
        if args[i] == "--frame":
            if i + 1 >= len(args):
                die("--frame needs one number")
            try:
                frame_opt = int(args[i + 1])
            except ValueError:
                die("--frame needs one number")
            i += 2
            continue
        positional.append(args[i])
        i += 1
    if len(positional) != 2:
        die("usage: check-render-checkpoints.py PICTURE.png CHECKPOINTS.txt "
            "[--bars X Y] [--frame N]")
    picture, checkpoints = positional

    try:
        pw, ph, pixels = read_png(picture)
    except Exception as e:
        die("picture not readable: %s" % e)

    try:
        W, H, cbx, cby, file_frame, points = parse_checkpoints(checkpoints)
    except OSError as e:
        die("checkpoints not readable: %s" % e)
    except ValueError as e:
        die(str(e))

    if file_frame is not None and frame_opt is None:
        die("file has '# frame' but --frame is missing")
    if file_frame is not None and frame_opt is not None and file_frame != frame_opt:
        die("file has '# frame: %d' but --frame is %d" % (file_frame, frame_opt))
    if frame_opt is not None and file_frame is None:
        die("--frame given but the file has no '# frame' line")

    # bars that leave no picture
    pbx = pby = 0
    if bars_opt is not None:
        pbx, pby = bars_opt
    if pw <= 0 or ph <= 0 or pw - 2 * pbx <= 0 or ph - 2 * pby <= 0:
        die("bars leave no picture")
    cw = W - 2 * cbx
    ch = H - 2 * cby
    if cw <= 0 or ch <= 0:
        die("bars leave no picture")

    pw_eff = pw - 2 * pbx
    ph_eff = ph - 2 * pby

    # aspect of cw:ch and pw:ph within 1 percent, in integers so that
    # exactly 1 percent is accepted
    if 100 * abs(pw_eff * ch - cw * ph_eff) > cw * ph_eff:
        die("aspect of cw:ch (%.4f) and pw:ph (%.4f) different by more than 1 percent"
            % (cw / ch, pw_eff / ph_eff))

    # check every point is in the capture area before printing anything
    for x, y, r, g, b, tol in points:
        if not (cbx <= x < W - cbx and cby <= y < H - cby):
            die("point (%d, %d) in the bars or outside the capture" % (x, y))

    failed = 0
    for x, y, r, g, b, tol in points:
        px = pbx + ((2 * (x - cbx) + 1) * pw_eff) // (2 * cw)
        py = pby + ((2 * (y - cby) + 1) * ph_eff) // (2 * ch)
        mr, mg, mb = pixels[py][px]
        ok = (abs(mr - r) <= tol and abs(mg - g) <= tol and abs(mb - b) <= tol)
        if not ok:
            failed += 1
        print("%s %d %d %d %d wanted %d %d %d measured %d %d %d tolerance %d"
              % ("ok" if ok else "FAIL", x, y, px, py, r, g, b, mr, mg, mb, tol))
    print("checkpoints: %d points, %d failed" % (len(points), failed))
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main(sys.argv)
