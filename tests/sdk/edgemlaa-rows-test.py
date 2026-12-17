"""Run by edgemlaa-rows-test.sh: check the antialiasing of libedgepost against a plain
version that follows the description in mlaa_rows.cpp.

usage: edgemlaa-rows-test.py KERNELS.so"""
import ctypes
import math
import random
import struct
import sys

lib = ctypes.CDLL(sys.argv[1])
rng = random.Random(5)
SKIP_SHORT = 4


def aligned(size, data=b""):
    """SIZE bytes at a multiple of 16, with 64 bytes on both sides that must stay."""
    raw = ctypes.create_string_buffer(b"\xa5" * (size + 144), size + 144)
    start = -ctypes.addressof(raw) % 16 + 64
    raw[start:start + len(data)] = data

    def read():
        assert set(raw[:start] + raw[start + size:]) <= {0xa5}, "bytes outside"
        return raw[start:start + size]
    address = ctypes.c_void_p(ctypes.addressof(raw) + start)
    address.owner = raw
    return address, read


def colors(p):
    return p >> 16 & 255, p >> 8 & 255, p & 255


def limit(p, base, scale):
    return max(base, max(colors(p)) * scale >> 8)


def differ(p, q, base, scale):
    return max(abs(a - b) for a, b in zip(colors(p), colors(q))) > min(limit(p, base, scale), limit(q, base, scale))


def area(i, length):
    """What a line from height 1/2 at 0 to height 0 at LENGTH / 2 cuts off pixel I."""
    half, end = length / 2, min(i + 1, length / 2)
    height = lambda x: (1 - x / half) / 2
    return (end - i) * (height(i) + height(end)) / 2 if end > i else 0.0


def plain(rows, last, base, scale, flags):
    height = len(rows)
    out = [[[float(c) for c in colors(p)] for p in row] for row in rows]
    between = [[y + 1 < height and differ(rows[y][x], rows[y + 1][x], base, scale) for x in range(last)] for y in range(height)]
    along = [[x + 1 < last and differ(row[x], row[x + 1], base, scale) for x in range(last)] for row in rows]
    for y in range(height - 1):
        x = 0
        while x < last:
            if not between[y][x]:
                x += 1
                continue
            start = x
            while x < last and between[y][x]:
                x += 1
            length = x - start
            if length == 1 and flags & SKIP_SHORT:
                continue
            ends = [e for e in ((start, start - 1), (x - 1, x - 1))
                    if e[1] >= 0 and e[1] + 1 < last and along[y][e[1]] != along[y + 1][e[1]]]
            if len(ends) == 1:
                length = min(length, 16)
            for end, step in ends:
                into, source = (y, y + 1) if along[y][step] else (y + 1, y)
                for i in range(length):
                    a, px = area(i, length), end + i if end == start and step < start else end - i
                    if a:
                        out[into][px] = [o + (s - o) * a for o, s in zip(out[into][px], colors(rows[source][px]))]
    return out, between, along


def run(rows, last, base, scale, flags=0):
    width, height = len(rows[0]), len(rows)
    data = struct.pack(">%dI" % (width * height), *(p for row in rows for p in row))
    source, read_source = aligned(len(data), data)
    target, read_target = aligned(len(data))
    bits, read_bits = aligned(width // 8 * 2 * height, bytes(width // 4 * height))
    lib.mlaa_pass(target, source, bits, width, last, height, base, scale, flags)
    assert read_source() == data, "the input was changed"
    got = struct.unpack(">%dI" % (width * height), read_target())
    words = struct.unpack("%dI" % (width // 16 * height), read_bits())
    per = width // 32
    flag = lambda y, kind, x: bool(words[(2 * y + kind) * per + x // 32] >> (31 - x % 32) & 1)
    return [got[y * width:(y + 1) * width] for y in range(height)], flag


def check(name, rows, last, base, scale, flags=0):
    want, between, along = plain(rows, last, base, scale, flags)
    got, flag = run(rows, last, base, scale, flags)
    changed = 0
    for y, row in enumerate(rows):
        for x, p in enumerate(row):
            if x < last:
                if y + 1 < len(rows):
                    assert flag(y, 0, x) == between[y][x], "%s: edge below %d, %d" % (name, x, y)
                assert flag(y, 1, x) == along[y][x], "%s: edge right of %d, %d" % (name, x, y)
            assert got[y][x] >> 24 == p >> 24, "%s: alpha of %d, %d" % (name, x, y)
            for g, w in zip(colors(got[y][x]), want[y][x]):
                # Rounded after each end of a run; a pixel can have part in four.
                assert abs(g - w) <= 1.6, "%s: pixel %d, %d is %r, not %r" % (name, x, y, colors(got[y][x]), want[y][x])
            changed += got[y][x] != p
    return changed


def picture(width, height, kind):
    if kind == "noise":
        return [[rng.randrange(1 << 32) for _ in range(width)] for _ in range(height)]
    if kind == "few colors":
        table = [rng.randrange(1 << 32) for _ in range(3)]
        return [[rng.choice(table) for _ in range(width)] for _ in range(height)]
    # Straight outlines of any slope.
    rows = [[0x80102030] * width for _ in range(height)]
    for _ in range(4):
        a, d, c = rng.uniform(0, 2 * math.pi), rng.uniform(0, min(width, height) / 2), rng.randrange(1 << 32)
        for y in range(height):
            for x in range(width):
                if (x - width / 2) * math.cos(a) + (y - height / 2) * math.sin(a) > d:
                    rows[y][x] = c
    return rows


# A step of 1 in 8 pixels, worked out by hand: from the step to the middle, half the
# first pixel less one sixteenth, and so on.
black, white = 0xff000000, 0xffffffff
rows = [[black] * 32, [black] * 8 + [white] * 8 + [black] * 16, [white] * 32]
got, _ = run(rows, 32, 10, 0)
assert [p & 255 for p in got[1]][8:16] == [round(255 * (1 - (7 - 2 * i) / 16)) for i in range(4)] + [round(255 * (1 - (2 * i + 1) / 16)) for i in range(4)], \
    [p & 255 for p in got[1]]
# The long runs next to it end at the border of the picture on one side.
assert got[0] == tuple(rows[0]) and got[2][0] == white

# A straight edge that meets another outline: not more than 8 pixels change.
rows = [[black] * 20 + [white] * 76, [black] * 21 + [white] * 75, [white] * 96]
got, _ = run(rows, 96, 10, 0)
assert [x for x in range(96) if got[1][x] != rows[1][x]] == list(range(13, 21)), got[1]

total = 0
for kind in ("noise", "few colors", "outlines"):
    for width, last, height in ((32, 32, 9), (64, 45, 12), (96, 96, 20), (160, 129, 33), (32, 1, 5), (64, 33, 6)):
        for base, scale in ((10, 0x59), (32, 0), (0, 0), (0, 255), (200, 255)):
            for flags in (0, SKIP_SHORT):
                total += check("%s %dx%d, threshold %d, %d, flags %d" % (kind, last, height, base, scale, flags),
                               picture(width, height, kind), last, base, scale, flags)
assert total > 10000
for size in (64, 128):
    data = bytes(rng.randrange(256) for _ in range(size * size * 4))
    source, _ = aligned(len(data), data)
    target, read = aligned(len(data))
    lib.mlaa_turn(target, source, size)
    assert read() == b"".join(data[4 * (y * size + x):4 * (y * size + x) + 4] for x in range(size) for y in range(size)), "turn_block"
print("%d pixels changed as they should" % total)
