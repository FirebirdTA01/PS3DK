"""Run by edgedxt-codec-test.sh: check the block codec of libedgedxt against a
plain decoder that follows the description of the format.

usage: edgedxt-codec-test.py CODEC.so"""
import ctypes
import math
import random
import sys

codec = ctypes.CDLL(sys.argv[1])
rng = random.Random(3)
GUARD = 0xa5


def aligned(size, skew=0):
    """A buffer at a multiple of 16, plus SKEW, with 64 guard bytes on both sides."""
    raw = ctypes.create_string_buffer(bytes([GUARD]) * (size + 160 + skew), size + 160 + skew)
    start = (-ctypes.addressof(raw)) % 16 + 64 + skew
    return raw, start


def run(function, data, size, stride, count, *more, skew=0):
    src, s = aligned(len(data))
    dst, d = aligned(size, skew)
    src[s:s + len(data)] = data
    function(ctypes.c_void_p(ctypes.addressof(dst) + d), ctypes.c_void_p(ctypes.addressof(src) + s),
             ctypes.c_uint32(stride), ctypes.c_uint32(count), *more)
    assert set(dst[:d] + dst[d + size:]) <= {GUARD}, "bytes outside the output"
    return dst[d:d + size]


def decompress(function, data, size, stride, count):
    return run(lambda out, into, *rest: function(into, out, *rest), data, size, stride, count)


def nearest(total, parts):
    return (2 * total + parts) // (2 * parts)


def ends(block):
    out = []
    for c in (block[0] | block[1] << 8, block[2] | block[3] << 8):
        r, g, b = c >> 11, c >> 5 & 63, c & 31
        out.append((c, (r << 3 | r >> 2, g << 2 | g >> 4, b << 3 | b >> 2)))
    return out


def colours(block, dxt1):
    (c0, e0), (c1, e1) = ends(block)
    mix = lambda a, b: tuple(nearest(x * a + y * b, a + b) for x, y in zip(e0, e1))
    if c0 > c1 or not dxt1:
        points = [(255,) + e0, (255,) + e1, (255,) + mix(2, 1), (255,) + mix(1, 2)]
    else:
        points = [(255,) + e0, (255,) + e1, (255,) + mix(1, 1), (0, 0, 0, 0)]
    bits = int.from_bytes(block[4:8], "little")
    return [points[bits >> 2 * i & 3] for i in range(16)]


def alphas(block, dxt5):
    if not dxt5:
        bits = int.from_bytes(block, "little")
        return [(bits >> 4 * i & 15) * 17 for i in range(16)]
    a, b = block[0], block[1]
    ramp = [a, b]
    if a > b:
        ramp += [nearest(a * (7 - k) + b * k, 7) for k in range(1, 7)]
    else:
        ramp += [nearest(a * (5 - k) + b * k, 5) for k in range(1, 5)] + [0, 255]
    bits = int.from_bytes(block[2:8], "little")
    return [ramp[bits >> 3 * i & 7] for i in range(16)]


def decode(data, kind, count):
    """The pixels as rows without padding."""
    size = 8 if kind == 1 else 16
    rows = [[None] * (4 * count) for _ in range(4)]
    for n in range(count):
        block = data[n * size:(n + 1) * size]
        pixels = colours(block[-8:], kind == 1)
        if kind != 1:
            pixels = [(a,) + p[1:] for a, p in zip(alphas(block[:8], kind == 5), pixels)]
        for i, p in enumerate(pixels):
            rows[i // 4][4 * n + i % 4] = p
    return rows


def to_bytes(rows, stride):
    return b"".join(b"".join(bytes(p) for p in row).ljust(stride, b"\xa5") for row in rows)


DECODERS = {1: codec.edgeDxtDecompress1, 3: codec.edgeDxtDecompress3, 5: codec.edgeDxtDecompress5}
checks = 0

# The decoder: random blocks, with ends in both orders and equal.
for kind, function in DECODERS.items():
    size = 8 if kind == 1 else 16
    for n in range(400):
        count = rng.choice((1, 2, 5, 16))
        data = bytearray(rng.randbytes(size * count))
        if n % 5 == 0:
            data[size - 6:size - 4] = data[size - 8:size - 6]
            data[1] = data[0]
        stride = 16 * count + 16 * (n % 3)
        out = decompress(function, bytes(data), stride * 4, stride, count)
        want = decode(data, kind, count)
        for y in range(4):
            assert out[y * stride:y * stride + 16 * count] == to_bytes([want[y]], 0), ("decoder", kind)
            assert set(out[y * stride + 16 * count:(y + 1) * stride]) <= {GUARD}, ("padding", kind)
        checks += 1


def picture(which, count):
    """Four rows of COUNT blocks."""
    base = [rng.randrange(256) for _ in range(4)]
    slope = [[rng.uniform(-6, 6) for _ in range(2)] for _ in range(4)]
    other = [rng.randrange(256) for _ in range(4)]
    rows = []
    for y in range(4):
        row = []
        for x in range(4 * count):
            if which == "smooth":
                p = [b + s[0] * (x % 16) + s[1] * y for b, s in zip(base, slope)]
            elif which == "edge":
                p = base if x % 4 + y < 4 else other
            elif which == "noise":
                p = [b + rng.gauss(0, 6) for b in base]
            elif which == "flat":
                p = base
            else:
                p = [rng.randrange(256) for _ in range(4)]
            row.append(tuple(max(0, min(255, int(v))) for v in p))
        rows.append(row)
    return rows


def error(a, b, first, last):
    return sum((p[c] - q[c]) ** 2 for r, s in zip(a, b) for p, q in zip(r, s) for c in range(first, last))


FLOOR = {"smooth": 37.0, "edge": 37.0, "noise": 32.0, "flat": 45.0, "random": 13.0}
for which, floor in FLOOR.items():
    total = {1: 0, 3: 0, 5: 0}
    alpha = {3: 0, 5: 0}
    pixels = 0
    for n in range(60):
        count = rng.choice((1, 3, 16))
        rows, stride = picture(which, count), 16 * count + 16 * (n % 2)
        data = to_bytes(rows, stride)
        for kind, function in ((1, codec.edgeDxtCompress1), (3, codec.edgeDxtCompress3), (5, codec.edgeDxtCompress5)):
            size = 8 if kind == 1 else 16
            out = run(function, data, size * count, stride, count, skew=8 if kind == 1 and n % 2 else 0)
            got = decode(out, kind, count)
            if kind == 1:
                assert all(p[0] == 255 for r in got for p in r), "DXT1 has transparent pixels"
            else:
                alpha[kind] += error(rows, got, 0, 1)
                for k in range(count):      # readers that know only one mode
                    c0, c1 = ends(out[k * 16 + 8:k * 16 + 16])
                    assert c0[0] >= c1[0], "colours of DXT3/5 in the wrong order"
            total[kind] += error(rows, got, 1, 4)
            checks += 1
        pixels += 16 * count
        # One bit of alpha.
        for limit in (0, 127, 254, 255, 1000):
            out = run(codec.edgeDxtCompress1a, data, 8 * count, stride, count, ctypes.c_uint32(limit))
            got = decode(out, 1, count)
            for r, s in zip(rows, got):
                for p, q in zip(r, s):
                    assert q[0] == (255 if p[0] > limit else 0), ("alpha test", limit, p, q)
            checks += 1
    quality = {k: 10 * math.log10(255 ** 2 * 3 * pixels / max(v, 1)) for k, v in total.items()}
    clear = {k: 10 * math.log10(255 ** 2 * pixels / max(v, 1)) for k, v in alpha.items()}
    print("%-7s colour %5.2f dB, alpha DXT3 %5.2f dB, DXT5 %5.2f dB" % (which, quality[1], clear[3], clear[5]))
    assert quality[1] == quality[3] == quality[5], "the colour blocks differ between the formats"
    assert quality[1] >= floor, "quality below %.1f dB" % floor

# Colours that the format holds exactly come back exactly.
for n in range(300):
    r, g, b = rng.randrange(32), rng.randrange(64), rng.randrange(32)
    p = (rng.randrange(256), r << 3 | r >> 2, g << 2 | g >> 4, b << 3 | b >> 2)
    out = run(codec.edgeDxtCompress5, to_bytes([[p] * 4] * 4, 16), 16, 16, 1)
    assert decode(out, 5, 1) == [[p] * 4] * 4, ("flat block", p)
    checks += 1
print("%d checks" % checks)
