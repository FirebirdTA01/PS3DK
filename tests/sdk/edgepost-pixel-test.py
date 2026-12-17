"""Run by edgepost-pixel-test.sh: check the pixel functions of libedgepost against
plain versions that follow the description of each function.

usage: edgepost-pixel-test.py KERNELS.so"""
import ctypes
import math
import mmap
import random
import struct
import sys

lib = ctypes.CDLL(sys.argv[1])
rng = random.Random(11)
F = ctypes.c_float
checks = 0


class Address(ctypes.c_void_p):
    """Keeps its page as long as it is in use."""


class Page:
    """SIZE bytes, rounded up to 16, directly before a page that can be read but not
    written: a write behind the end stops the test, also one that changes nothing.
    LEAD bytes before them must stay as they are."""
    libc = ctypes.CDLL(None, use_errno=True)

    def __init__(self, size, data=b"", lead=64):
        page, whole = mmap.PAGESIZE, -(-(size + lead + 16) // mmap.PAGESIZE) * mmap.PAGESIZE + mmap.PAGESIZE
        self.map = mmap.mmap(-1, whole)
        self.view = ctypes.c_char.from_buffer(self.map)
        self.start = whole - page - -(-size // 16) * 16
        self.map[:self.start] = b"\xa5" * self.start
        self.map[self.start:self.start + len(data)] = data
        assert self.libc.mprotect(ctypes.c_void_p(ctypes.addressof(self.view) + whole - page), ctypes.c_size_t(page), 1) == 0

    def at(self, offset=0):
        address = Address(ctypes.addressof(self.view) + self.start + offset)
        address.page = self
        return address

    def data(self, size):
        assert set(self.map[:self.start]) <= {0xa5}, "bytes before the buffer"
        return self.map[self.start:self.start + size]


def floats(values):
    return struct.pack(">%df" % len(values), *values)


def halves(values):
    return struct.pack(">%dH" % len(values), *values)


def native(values):
    """Vectors in memory of the build host."""
    return struct.pack("%df" % len(values), *values)


def unpack(data, code):
    return struct.unpack(">%d%s" % (len(data) // struct.calcsize(code), code), data)


def single(value):
    return struct.unpack("f", struct.pack("f", value))[0]


def cut(value, top):
    return max(0, min(top, math.floor(value)))


def same(name, got, want, limit):
    """LIMIT: difference of one number."""
    global checks
    assert len(got) == len(want), name
    for i, (g, w) in enumerate(zip(got, want)):
        assert abs(g - w) <= (limit(w) if callable(limit) else limit), "%s: number %d is %r, not %r" % (name, i, g, w)
    checks += len(got)


def close(want):
    return abs(want) * 2e-5 + 2e-5


# ---- pixel formats: four numbers a, r, g, b -------------------------------------
TO = ((.2209, .3390, .4184), (.1138, .6780, .7319), (.0102, .1130, .2969))


def inverse(m):
    def minor(i, j):
        (a, b), (c, d) = [[m[x][y] for y in range(3) if y != j] for x in range(3) if x != i]
        return (a * d - b * c) * (-1) ** (i + j)
    whole = sum(m[0][j] * minor(0, j) for j in range(3))
    return [[minor(j, i) / whole for j in range(3)] for i in range(3)]


BACK = inverse(TO)


def times(v, m):
    return [sum(v[i] * m[i][j] for i in range(3)) for j in range(3)]


def chroma(pixel):
    x, y, z = times(pixel[1:], TO)
    z = max(z, 1e-6)
    return x / z * 255, y / z * 255, max(y, 0.0)


def colour(x, y, luminance):
    z = luminance / (max(y, 1) / 255)
    return [0.0] + times((x / 255 * z, luminance, z), BACK)


def half_bits(value):
    if abs(value) < 2.0 ** -14:
        return 0
    m, e = math.frexp(abs(value))
    return (value < 0) << 15 | min((e + 14) << 10 | int((m * 2 - 1) * 1024), 0x7bff)


SIZE = {"8": 4, "F4": 16, "X": 8, "H": 8, "LUV": 4, "HLUV": 4, "LOG": 4}


def decode(kind, b):
    p = [b[i:i + SIZE[kind]] for i in range(0, len(b), SIZE[kind])]
    return {"8": lambda q: [x / 255 for x in q],
            "F4": lambda q: list(unpack(q, "f")),
            "X": lambda q: [x / 2048 for x in unpack(q, "H")],
            "H": lambda q: list(unpack(q, "e")),
            "LUV": lambda q: colour(q[0], q[1], (q[2] << 8 | q[3]) / 2048),
            "HLUV": lambda q: colour(q[1], q[2], unpack(bytes((q[0], q[3])), "e")[0]),
            "LOG": lambda q: colour(q[1], q[2], 2 ** ((q[3] + q[0] / 256 - 127) / 2))}[kind], p


def numbers(kind, pixel):
    """The numbers of a pixel as they are stored, before rounding."""
    if kind == "8":
        return [max(0, min(255, x * 255)) for x in pixel]
    if kind == "X":
        return [max(0, min(65535, x * 2048)) for x in pixel]
    if kind in ("F4", "H"):
        return list(pixel)
    x, y, l = chroma(pixel)
    x, y = [max(0, min(255, v)) for v in (x, y)]
    if kind == "LUV":
        return [x, y, min(65535, l * 2048)]
    if kind == "HLUV":
        return [x, y, l]
    return [x, y, max(0, min(65535, (2 * math.log2(max(l, 1e-6)) + 127) * 256))]


def stored(kind, b):
    if kind == "8":
        return list(b)
    if kind == "F4":
        return list(unpack(b, "f"))
    if kind == "X":
        return list(unpack(b, "H"))
    if kind == "H":
        return list(unpack(b, "e"))
    out = []
    for i in range(0, len(b), 4):
        q = b[i:i + 4]
        out += {"LUV": lambda: [q[0], q[1], q[2] << 8 | q[3]],
                "HLUV": lambda: [q[1], q[2], unpack(bytes((q[0], q[3])), "e")[0]],
                "LOG": lambda: [q[1], q[2], q[3] << 8 | q[0]]}[kind]()
    return out


def half_is(got, want):
    """GOT is WANT cut off to a half float: sign, 11 bits, and 0 for very small numbers."""
    size = abs(want)
    return got * want >= 0 and -size / 1024 - 6.2e-5 - 1e-5 * size <= abs(got) - size <= 1e-5 * size


def check_pixels(name, kind, got, pixels, slack=0.01, part=2e-5):
    """Whole numbers are cut off, with SLACK of one where the result is near to the next,
    and PART of the largest number of the pixel."""
    global checks
    wide = {"8": 4, "X": 4, "F4": 4, "H": 4}.get(kind, 3)
    out = stored(kind, got)
    assert len(out) == wide * len(pixels), name
    for k, pixel in enumerate(pixels):
        for c, want in enumerate(numbers(kind, pixel)):
            g = out[k * wide + c]
            if kind == "F4":
                # A dark colour is the difference of large products.
                ok = abs(g - want) <= 1e-4 * max([1.0] + [abs(x) for x in pixel])
            elif kind == "H" or (kind == "HLUV" and c == 2):
                ok = half_is(g, want)
            else:
                t = max(slack + part * (255 if wide == 3 and c < 2 else max(numbers(kind, pixel))), 0.05 if kind in ("LUV", "LOG") and c == 2 else 0)
                ok = want - 1 - t <= g <= want + t
            assert ok, "%s: pixel %d, number %d is %r, not %r" % (name, k, c, g, want)
            checks += 1


def some(kind, count):
    if kind == "8":
        return bytes(rng.randrange(256) for _ in range(4 * count))
    if kind == "X":
        return halves([rng.choice((rng.randrange(2049), rng.randrange(65536), 0, 2048, 65535)) for _ in range(4 * count)])
    if kind == "H":
        return halves([rng.randrange(2) << 15 | rng.randrange(0, 0x7c00) for _ in range(4 * count)])
    if kind == "F4":
        return floats([rng.choice((rng.random(), rng.random(), rng.uniform(0, 31), 0.0, 1.0)) for _ in range(4 * count)])
    out = b""
    for _ in range(count):
        x, y, l = rng.randrange(60, 120), rng.randrange(60, 160), rng.uniform(0, 8)
        out += {"LUV": lambda: bytes((x, y)) + halves([int(l * 2048)]),
                "HLUV": lambda: (lambda h: bytes((h >> 8, x, y, h & 255)))(half_bits(l)),
                "LOG": lambda: (lambda e: bytes((e & 255, x, y, e >> 8)))(rng.randrange(110 * 256, 133 * 256))}[kind]()
    return out


CONVERSIONS = """Argb8ToFloats 8 F4  FloatsToArgb8 F4 8  FX16ToFloats X F4  FX16ToArgb8 X 8  FP16ToFloats H F4
 FloatsToFP16 F4 H  FX16ToFP16 X H  LogLuvToFloats LOG F4  LogLuvToFX16 LOG X  LogLuvToArgb LOG 8  FloatsToLogLuv F4 LOG
 FX16ToLogLuv X LOG  FloatsToLuv F4 LUV  FX16ToLuv X LUV  LuvToFloats LUV F4  LuvToFX16 LUV X  LuvToArgb LUV 8
 FP16LuvToFloats HLUV F4  FP16LuvToFX16 HLUV X  FloatsToFP16Luv F4 HLUV  FX16ToFP16Luv X HLUV""".split()


def conversions():
    for name, source, target in zip(*[iter(CONVERSIONS)] * 3):
        function = getattr(lib, "edgePost" + name)
        for count in (4, 8, 20, 256):
            data = some(source, count)
            read, parts = decode(source, data)
            pixels = [read(p) for p in parts]
            for in_place in (False, True):
                size = count * max(SIZE[target], SIZE[source] if in_place else 0)
                out = Page(size, data if in_place else b"")
                function(out.at(), out.at() if in_place else Page(len(data), data).at(), count)
                check_pixels(name, target, out.data(size)[:count * SIZE[target]], pixels, part=1e-4 if len(stored(source, data)) < 4 * count else 2e-5)
    # Both signs, and the check itself: it must see a wrong sign.
    values = [s * v for v in (1.0, .5, 3.14159, 1e-3, 65000.0, 2.0 ** -14, 1e-6, 0.0) for s in (1, -1)]
    out = Page(32)
    lib.edgePostFloatsToFP16(out.at(), Page(64, floats(values)).at(), 4)
    got = unpack(out.data(32), "e")
    assert all(map(half_is, got, values)), "FloatsToFP16, signs: %r" % (got,)
    for g, v in zip(got, values):
        assert g == 0 or not half_is(-g, v), "a wrong sign is not seen"
    assert not half_is(math.nan, 1.0) and not half_is(0.0, 1.0)
    # Out of range.
    out = Page(16)
    lib.edgePostFloatsToArgb8(out.at(), Page(64, floats([-1, 0, 1, 2, 1e9, -1e9, .5, 256 / 255] * 2)).at(), 4)
    same("FloatsToArgb8, range", out.data(16), [0, 0, 255, 255, 255, 0, 127, 255] * 2, 0)
    bits = halves([rng.randrange(0x7c00) | rng.randrange(2) << 15 for _ in range(64)])
    for k, name in enumerate(("Hi", "Lo")):
        out = Page(128)
        getattr(lib, "edgePostFP16%sToFloats" % name)(out.at(), Page(128, bits).at(), 32)
        same(name, unpack(out.data(128), "f"), unpack(bits, "e")[k::2], 0)
    words = [rng.randrange(1 << 32) for _ in range(30)] + [0, 0xffffffff]
    for near, far in ((1.0, 100.0), (0.5, 2000.0)):
        out = Page(128)
        lib.edgePostExtractDepth(out.at(), Page(128, struct.pack(">32I", *words)).at(), 32, F(near), F(far))
        want = [(near * far / (far - (w >> 8) / 0xffffff * (far - near)) - near) / (far - near) for w in words]
        same("ExtractDepth", unpack(out.data(128), "f"), want, 3e-4)
    values = [rng.uniform(-.2, 1.2) for _ in range(32)]
    bytes_of = [max(0, min(255, int(single(v) * 255))) if v > 0 else 0 for v in values]
    out = Page(128)
    lib.edgePostFloatToGrayscale(out.at(), Page(128, floats(values)).at(), 32)
    same("FloatToGrayscale", out.data(128), [x for b in bytes_of for x in (0, b, b, b)], 0)
    out = Page(32)
    lib.edgePostMakeMaskFromFloats(out.at(), Page(128, floats(values)).at(), 32)
    same("MakeMaskFromFloats", out.data(32), bytes_of, 0)


# ---- two pictures to one ----------------------------------------------------------
def rops():
    plain, alphas = bytes(range(16)), bytes(i & 12 for i in range(16))
    reverse = bytes([6, 7, 4, 5, 2, 3, 0, 1, 14, 15, 12, 13, 10, 11, 8, 9])
    for count in (4, 12, 64):
        a, b = some("8", count), some("8", count)
        x, y = some("X", count), some("X", count)
        xs, ys = unpack(x, "H"), unpack(y, "H")
        pa, pb, px, py = Page(len(a), a), Page(len(b), b), Page(len(x), x), Page(len(y), y)

        def run(name, size, *arguments):
            out = Page(size)
            getattr(lib, name)(out.at(), *arguments)
            return out.data(size)

        def moved(data, order):
            return bytes(data[i & ~15 | order[i & 15]] for i in range(len(data)))
        for order in (plain, alphas):
            got = run("p_Modulate8", len(a), pa.at(), plain, pb.at(), order, count)
            same("Modulate8", got, [round(p * q / 255) for p, q in zip(a, moved(b, order))], 0)
        for order in (plain, reverse):
            got = run("p_ModulateFX16", len(x), px.at(), plain, py.at(), order, count)
            same("ModulateFX16", unpack(got, "H"), [min(65535, p * q >> 11) for p, q in zip(xs, unpack(moved(y, order), "H"))], 0)
        constant = [255, 200, 0, 31]
        got = run("p_ConstantModulate8", len(a), pa.at(), plain, struct.pack(">4I", *constant), count)
        same("ConstantModulate8", got, [round(p * constant[i & 3] / 255) for i, p in enumerate(a)], 0)
        for m in (255, 128, 0, 600):
            got = run("p_AddSat8", len(a), pa.at(), pb.at(), m, count)
            same("AddSat8", got, [min(255, p + (q * (m + 1) >> 8)) for p, q in zip(a, b)], 0)
        for m in (2047, 2048, 100, 5000):
            got = run("p_AddSatFX16", len(x), px.at(), py.at(), m, count)
            same("AddSatFX16", unpack(got, "H"), [min(65535, p + (q * (m + 1) >> 11)) for p, q in zip(xs, ys)], 0)
        got = run("edgePostBlend8", len(a), pa.at(), pb.at(), count)
        same("Blend8", got, [min(255, (p * (256 - b[i & ~3]) >> 8) + b[i]) for i, p in enumerate(a)], 0)
        got = run("edgePostBlendFX16", len(x), px.at(), py.at(), count)
        same("BlendFX16", unpack(got, "H"), [min(65535, (p * max(0, 2048 - ys[i & ~3]) >> 11) + ys[i]) for i, p in enumerate(xs)], 0)
        got = run("edgePostPremultiplyFX16", len(x), px.at(), count)
        same("PremultiplyFX16", unpack(got, "H"), [min(65535, p * xs[i & ~3] >> 11) if i & 3 else p for i, p in enumerate(xs)], 0)
        order = bytes(rng.randrange(32) for _ in range(16))
        got = run("p_Combine", len(a), pa.at(), pb.at(), order, count)
        same("Combine", got, [(a if order[i & 15] < 16 else b)[i & ~15 | order[i & 15] & 15] for i in range(len(a))], 0)
        assert run("edgePostMemCopy", len(a), pa.at(), len(a)) == a
    for count in (16, 48):
        x, mask = some("X", count), bytes([0, 255] + [rng.randrange(256) for _ in range(count - 2)])
        out = Page(len(x))
        lib.edgePostApplyMaskFX16(out.at(), Page(len(x), x).at(), Page(count, mask).at(), count)
        same("ApplyMaskFX16", unpack(out.data(len(x)), "H"), [p * mask[i >> 2] // 255 for i, p in enumerate(unpack(x, "H"))], 0)


# ---- brightness ---------------------------------------------------------------------
def luminance(p):
    return .2126 * p[1] + .7152 * p[2] + .0722 * p[3]


def light():
    for kind, name in (("8", "BloomCapture8"), ("X", "BloomCaptureFX16")):
        data = some(kind, 64)
        read, parts = decode(kind, data)
        out = Page(len(data))
        getattr(lib, "p_" + name)(out.at(), Page(len(data), data).at(), 64, F(1.5), F(.4), F(2.0))
        want = []
        for p in map(read, parts):
            l = max(.4, 1.5 * luminance(p))
            want.append([0.0] + [1.5 * c * min(1.0, (l - .4) * 2) / l for c in p[1:]])
        check_pixels(name, kind, out.data(len(data)), want)
    data = some("X", 64)
    read, parts = decode("X", data)
    pixels = [read(p) for p in parts]
    out, average, white = Page(256), .3, 4.0
    lib.edgePostTonemapFX16(out.at(), Page(512, data).at(), 64, F(average), F(.18), F(white))
    want = []
    for p in pixels:
        s = luminance(p) * .18 / average
        m = .18 / average * (1 + s / white ** 2) / (1 + s)
        want.append([0.0] + [min(1.0, c * m) ** (1 / 2.2) for c in p[1:]])
    check_pixels("TonemapFX16", "8", out.data(256), want, 0.05)
    out = Page(32)
    lib.edgePostAvgLuminanceFX16(Page(512, data).at(), 64, out.at(), out.at(16))
    got, lights = struct.unpack("8f", out.data(32)), [luminance(p) for p in pixels]
    same("AvgLuminanceFX16", got, [sum(lights) / 64] * 4 + [max(lights)] * 4, close)


# ---- half and double size, Gauss ------------------------------------------------------
def resample():
    wide, rows = 48, 9
    middle = (wide * 4 + 8)             # row 4, pixel 8
    b, x = some("8", wide * rows), halves([rng.randrange(65536) for _ in range(4 * wide * rows)])
    f = floats([rng.uniform(-4, 4) for _ in range(wide * rows)])
    cases = (("8", b, 4, "B"), ("16", x, 4, "H"), ("F", f, 1, "f"))
    for suffix, data, each, code in cases:
        values, size = unpack(data, code), struct.calcsize(code) * each
        source = Page(len(data), data)
        for count in (4, 8, 16):
            def at(px, row, c):
                return values[((4 + row) * wide + 8 + px) * each + c]
            names = [("Downsample" + suffix, None)] + ([("DownsampleFloatMin", min), ("DownsampleFloatMax", max)] if suffix == "F" else [])
            for name, pickup in names:
                out = Page(count * size)
                getattr(lib, "edgePost" + name)(out.at(), source.at(middle * size), wide * size, count)
                want = []
                for p in range(count):
                    for c in range(each):
                        q = [at(2 * p + i, r, c) for i in (0, 1) for r in (0, 1)]
                        if pickup:
                            want.append(pickup(q))
                        elif suffix == "F":
                            want.append(sum(q) / 4)
                        else:
                            up = suffix == "8"
                            want.append(((q[0] + q[1] + up >> 1) + (q[2] + q[3] + up >> 1) + up) >> 1)
                same(name, unpack(out.data(count * size), code), want, close if suffix == "F" and not pickup else 0)
            if count % 8:
                continue
            stride = (count + 4) * size
            out = Page(stride + count * size, b"\x5a" * (stride + count * size))
            getattr(lib, "edgePostUpsample" + suffix)(out.at(), source.at(middle * size), wide * size, stride, count)
            got = out.data(stride + count * size)
            assert set(got[count * size:stride]) == {0x5a}, "between the rows"
            for row in (0, 1):
                want = []
                for p in range(count):
                    for c in range(each):
                        px, dx, dy = p >> 1, (p & 1) * 2 - 1, row * 2 - 1
                        s = 9 * at(px, 0, c) + 3 * at(px + dx, 0, c) + 3 * at(px, dy, c) + at(px + dx, dy, c)
                        want.append(s / 16 if suffix == "F" else s >> 4)
                same("Upsample" + suffix, unpack(got[row * stride:row * stride + count * size], code), want, close if suffix == "F" else 0)
        if suffix == "16":
            continue
        for weights in ((.4, .2, .07, .03), (1.0, 0, 0, 0), (0, 0, 0, .5)):
            w = Page(16, native(weights))
            for count in (4, 12, 24):
                for name, dx, dy in (("7x1", 1, 0), ("1x7", 0, 1)):
                    out = Page(count * size)
                    getattr(lib, "p_Gauss" + name + ("_8" if suffix == "8" else "F"))(out.at(), source.at(middle * size), wide * size, count, w.at())
                    want = [sum(weights[abs(k)] * at(p + k * dx, k * dy, c) for k in range(-3, 4)) for p in range(count) for c in range(each)]
                    if suffix == "8":           # cut off
                        want = [min(255, v) - .5 for v in want]
                    same("Gauss" + name + suffix, unpack(out.data(count * size), code), want, close if suffix == "F" else .52)
    out = Page(64)
    lib.edgePostNearestDownsample(out.at(), Page(128, b[:128]).at(), 16)
    same("NearestDownsample", out.data(64), [b[8 * p + c] for p in range(16) for c in range(4)], 0)


# ---- blur -------------------------------------------------------------------------------
WIDE, HIGH = 64, 33


def blur():
    for name in ("16", "36"):
        n = int(name)
        taps = (F * (4 * n)).in_dll(lib, "g_edgePostDefaultDof%sTaps" % name)
        for k in range(n):
            x, y, z, w = taps[4 * k:4 * k + 4]
            assert abs(x) < 8 and abs(y) < 8 and z == w == 0, "offset %d" % k
        assert abs(sum(taps[0::4])) < .1 * n and abs(sum(taps[1::4])) < .1 * n, "offsets are not around the pixel"

    fuzz = [rng.choice((0, 0xffffffff, rng.randrange(1 << 32))) for _ in range(WIDE * HIGH)]
    colours = [[rng.random() for _ in range(3)] for _ in fuzz]
    image = b"".join(struct.pack(">I3f", f, *c) for f, c in zip(fuzz, colours))
    start, source = 16 * WIDE + 24, Page(len(image), image)
    for n in (16, 5, 23, 1):
        offsets = [(rng.choice((-8, -3.5, 0, 2, 7.3)), rng.choice((-7, -1.25, 0, 1, 6.9))) for _ in range(n)]
        table = Page(16 * n, native([v for x, y in offsets for v in (x, y, 0, 0)]))
        want = []
        for p in range(start, start + 16):
            size = fuzz[p] / 2.0 ** 32
            total, weight = list(colours[p]), 1.0
            for x, y in offsets:
                q = p + int(x * size * 1.0001) + WIDE * int(y * size * 1.0001)
                f = fuzz[q] / 2.0 ** 32
                weight += f
                total = [t + f * c for t, c in zip(total, colours[q])]
            want.append([size] + [t / weight for t in total])
        for kind, suffix in (("8", ""), ("X", "_FX16")):
            out = Page(16 * SIZE[kind])
            getattr(lib, "edgePostDofVsc" + suffix)(out.at(), source.at(16 * start), 16 * WIDE, 16, table.at(), n)
            check_pixels("DofVsc" + suffix, kind, out.data(16 * SIZE[kind]), want)
            if n == 16:
                out = Page(16 * SIZE[kind])
                getattr(lib, "edgePostDof" + suffix)(out.at(), source.at(16 * start), 16 * WIDE, 16, table.at())
                check_pixels("Dof" + suffix, kind, out.data(16 * SIZE[kind]), want)

    alphas = [rng.random() for _ in fuzz]
    image = floats([v for a, c in zip(alphas, colours) for v in [a] + c])
    source = Page(len(image), image)
    motion = bytes(v for k in range(16) for v in ([255, 0, 128, 128, 200, 64, 10, 140][k % 8], [128, 127, 255, 0, 60, 190, 10, 128][k % 8], 0, 0))
    want = []
    for k in range(16):
        v = [(motion[4 * k + c] * 2 - 255) / 255 for c in (0, 1)]
        p, total = start + k, [3 * c for c in colours[start + k]]
        for step in range(-6, 7):
            if step:
                # Each side goes out from the pixel, towards zero.
                x, y = [int(abs(2 * step * a) * 1.0001) * (1 if a * step > 0 else -1) for a in v]
                total = [t + c for t, c in zip(total, colours[p + x + WIDE * y])]
        want.append([max(math.hypot(*v), alphas[p])] + [t / 15 for t in total])
    for kind, suffix in (("8", ""), ("X", "_FX16")):
        out = Page(16 * SIZE[kind])
        getattr(lib, "edgePostMotionblur" + suffix)(out.at(), source.at(16 * start), Page(64, motion).at(), 16 * WIDE, 16)
        check_pixels("Motionblur" + suffix, kind, out.data(16 * SIZE[kind]), want, 0.1)


def fuzziness():
    depth, near = [rng.random() for _ in range(32)], [rng.choice((0.0, rng.random())) for _ in range(32)]
    d, n = Page(128, floats(depth)), Page(128, floats(near))
    for low, high, top in ((.2, .6, 1.0), (.2, .6, .5), (.4, .4, 1.0)):
        out = Page(128)
        lib.edgePostExtractNearFuzziness(out.at(), d.at(), 32, F(low), F(high), F(top))
        same("ExtractNearFuzziness", unpack(out.data(128), "f"), [min(top, max(0, (high - x) / (high - low))) if high > low else 0 for x in depth], 1e-6)
        out = Page(128)
        lib.edgePostExtractFarFuzziness(out.at(), d.at(), n.at(), 32, F(low), F(high), F(top), F(.4))
        want = [min(top, max(0, (x - low) / (high - low) if high > low else 0) + b) for x, b in zip(depth, near)]
        same("ExtractFarFuzziness", [v / 2.0 ** 32 for v in unpack(out.data(128), "I")], want, 1e-6)
    words = struct.pack(">32I", *[rng.randrange(1 << 32) for _ in range(32)])
    for kind, name in (("8", ""), ("F4", "F4")):
        data = some(kind, 32)
        read, parts = decode(kind, data)
        for in_place in (False, True):
            out = Page(512, data if in_place else b"")
            getattr(lib, "edgePostInitializeDofInputBuffer" + name)(out.at(), out.at() if in_place else Page(len(data), data).at(), Page(128, words).at(), 32)
            got = out.data(512)
            assert b"".join(got[i:i + 4] for i in range(0, 512, 16)) == words, "fuzziness is not as it was"
            same("InitializeDofInputBuffer" + name, [v for i in range(32) for v in unpack(got[16 * i + 4:16 * i + 16], "f")],
                 [v for p in parts for v in read(p)[1:]], 1e-6)


# ---- whole pictures -----------------------------------------------------------------------
def lens():
    wide, high = 32, 18
    for kind, name in (("8", ""), ("X", "FX16")):
        data = some(kind, wide * high)
        read, parts = decode(kind, data)
        out = Page(len(data))
        getattr(lib, "edgePostVignette" + name)(out.at(), Page(len(data), data).at(), wide, high)
        want = []
        for k, p in enumerate(map(read, parts)):
            r = (k % wide * 2 / wide - 1) ** 2 + (k // wide * 2 / high - 1) ** 2
            want.append([c * max(0.0, 1 - r * r) for c in p])
        check_pixels("Vignette" + name, kind, out.data(len(data)), want)
    tints = [[rng.uniform(0, .3) for _ in range(4)] for _ in range(8)]
    scales = [(wide / 2, high / 2), (-wide / 2, -high / 2), (5.3, 2.2), (40, 30), (-70, 12), (0, 0), (8, 4.5), (-3.1, -9)]
    tint, scale = Page(128, native(sum(tints, []))), Page(128, native([v for x, y in scales for v in (x, y, 0, 0)]))

    def place(k, size, by):
        return max(0, min(size - 1, size // 2 + int((k - size / 2) * 2 / size * single(by) * 1.00001)))
    for kind, target, name in (("8", "8", ""), ("X", "LUV", "_hdr")):
        data = some("8", wide * high) if kind == "8" else halves([rng.randrange(2049) for _ in range(4 * wide * high)])
        read, parts = decode(kind, data)
        pixels, want = [read(p) for p in parts], []
        for y in range(high):
            for x in range(wide):
                total = [0.0] * 4
                for t, (sx, sy) in zip(tints, scales):
                    p = pixels[place(y, high, sy) * wide + place(x, wide, sx)]
                    total = [a + b * c for a, b, c in zip(total, t, p)]
                want.append(total)
        out = Page(wide * high * 4)
        getattr(lib, "edgePostIlr" + name)(out.at(), Page(len(data), data).at(), wide, high, tint.at(), scale.at())
        check_pixels("Ilr" + name, target, out.data(wide * high * 4), want)


def tiles():
    # The bits of a pixel's number in tiled memory, from those of its number in rows.
    rule = {0: 1, 1: 2, 2: 4, 3: 0x40, 4: 0xa0, 5: 0x100, 6: 0x1080, 7: 8, 8: 0x10, 9: 0x20, 10: 0x300, 11: 0x480, 12: 0x800}
    def number(i):
        to = 0
        for bit, mask in rule.items():
            if i >> bit & 1:
                to ^= mask
        return to
    assert sorted(map(number, range(8192))) == list(range(8192))
    data = struct.pack(">8192I", *[rng.randrange(1 << 32) for _ in range(8192)])
    words = unpack(data, "I")
    out, back = Page(32768), Page(32768)
    lib.edgePostDetileFBTile(out.at(), Page(32768, data).at())
    same("DetileFBTile", unpack(out.data(32768), "I"), [words[number(i)] for i in range(8192)], 0)
    lib.edgePostTileFBTile(back.at(), out.at())
    assert back.data(32768) == data, "TileFBTile is not the way back"


# ---- tiled regions --------------------------------------------------------------------------
PITCHES = [p * 256 for p in range(2, 257) if (p // (p & -p)) in (1, 3, 5, 7, 13)]


def tiled_address(at, pitch, bank):
    """From a byte of a region as the RSX counts them to its place in memory."""
    y, x = divmod(at, pitch)
    columns, column, row = pitch // 256, x // 256, y // 64
    tile = row * columns + column
    if columns % 2:
        bank += tile
    else:
        bank += row + (0, 2, 1, 3)[column % 4]
    bit = lambda v, n: v >> n & 1
    inside = (x % 32 + y % 4 * 32 + (bit(x, 6) ^ bit(y, 2)) * 128 + bit(x, 5) * 256 + (bit(x, 6) ^ bit(y, 4) ^ tile & 1) * 512
              + (bit(x, 7) ^ bit(y, 3)) * 1024 + y // 8 % 8 * 2048)
    return tile // 4 * 65536 + bank % 4 * 16384 + inside


def regions():
    global checks
    assert len(PITCHES) == 32
    for pitch in PITCHES:
        for bank in range(4):
            base = rng.choice((0, 0x30100000, 0xc0000000))
            top = min(0xffffffff - base, 0x0fffffff)
            at = [0, 255, 256, pitch - 1, pitch, 64 * pitch, 64 * pitch - 1, top] + [rng.randrange(1 << rng.randrange(8, 29)) for _ in range(1016)]
            at = [min(a, top) for a in at]
            words = (ctypes.c_uint32 * 1024)(*[base + a for a in at])
            lib.p_LinearToTile(base, pitch, bank, words, 1024)
            for a, got in zip(at, words):
                want = base + tiled_address(a, pitch, bank)
                assert got == want, "pitch %#x, bank %d, %#x: %#x, not %#x" % (pitch, bank, a, got, want)
                checks += 1
    for width in range(128, 16385, 128):
        ea, out = 0x30140000, (ctypes.c_uint32 * 9)()
        pitch = lib.p_SetupTiled(ea, 0x30140000, 3, width, 64, out)
        assert pitch == min(p for p in PITCHES if p >= width * 4), "pitch for %d pixels: %#x" % (width, pitch)
        assert list(out) == [width // 128, 1, 128, 64, 1, ea, 0x30140000, pitch, 3], (width, list(out))
        checks += 1


# ---- tile sizes -----------------------------------------------------------------------------
def sizes():
    """The first size that divides the pictures, fits in the heap and can be transferred."""
    class Image(ctypes.Structure):
        _fields_ = [(n, ctypes.c_uint32) for n in "dir ea pitch width height size border_x border_y multiplier tiled base bank".split()]
    INPUT, OUTPUT, SCRATCH, HEAP, NONE = 1, 2, 3, 220 * 1024, 0xffffffff

    def choose(candidates, *images, heap=HEAP):
        flat = [v for c in candidates for v in c]
        return lib.p_SelectTileSize((ctypes.c_uint32 * len(flat))(*flat), len(candidates), (Image * len(images))(*images), len(images), heap) & NONE

    def image(d, width, height, size, bx=0, by=0, pitch=None, ea=0x10000, tiled=0, multiplier=1, base=0x10000, bank=0):
        return Image(d, ea, width * size if pitch is None else pitch, width, height, size, bx, by, multiplier, tiled, base, bank)

    def pair(width, height, size=4, **more):
        return image(OUTPUT, width, height, size), image(INPUT, width, height, size, **more)
    global checks
    cases = [
        # The bad one fits in the heap each time.
        ("a row of more than 16 KB", [(5000, 1), (1000, 1)], pair(5000, 8), 1),
        ("the same, no other", [(5000, 1)], pair(5000, 8), NONE),
        ("a row of 16 KB", [(4096, 1)], pair(4096, 8), 0),
        ("16 KB and a border", [(4096, 1), (2048, 1)], pair(4096, 8, bx=4), 1),
        ("more than 2048 rows", [(4, 4096), (4, 2048)], pair(64, 4096), 1),
        ("the same, no other", [(4, 4096)], pair(64, 4096), NONE),
        ("three transfers for a row", [(4, 1024), (4, 512)], pair(64, 1024, bx=4), 1),
        ("rows of the border", [(4, 2048), (4, 1024)], pair(64, 2048, by=1), 1),
        ("a pitch that is no multiple of 16", [(16, 16)], pair(64, 64, pitch=264), NONE),
        ("an address that is no multiple of 16", [(16, 16)], pair(64, 64, ea=0x10004), NONE),
        ("tiled memory", [(64, 64), (128, 32), (256, 64), (128, 64)], pair(1280, 640, tiled=1), 3),
        ("tiled, a border", [(128, 64)], pair(1280, 640, tiled=1, by=1), NONE),
        ("tiled, two bytes for a pixel", [(128, 64)], (image(OUTPUT, 256, 64, 4), image(INPUT, 256, 64, 2, tiled=1)), NONE),
        ("tiled, a pitch that the RSX does not have", [(128, 64)], pair(1152, 640, tiled=1), NONE),
        ("tiled, another pitch", [(128, 64)], pair(1152, 640, tiled=1, pitch=0x1400), 0),
        ("tiled, an odd number of tiles in a row", [(128, 64)], pair(256, 64, tiled=1, pitch=0x500), NONE),
        ("tiled, a pitch above 64 KB", [(128, 64)], pair(1280, 640, tiled=1, pitch=0x14000), NONE),
        ("tiled, 64 rows and 128 pixels down", [(128, 64)], pair(1152, 640, tiled=1, pitch=0x1400, ea=0x10000 + 64 * 0x1400 + 512), 0),
        ("tiled, 256 pixels to the right", [(128, 64)], pair(1152, 640, tiled=1, pitch=0x1400, ea=0x10000 + 1024), NONE),
        ("tiled, 64 pixels to the right", [(128, 64)], pair(1024, 640, tiled=1, pitch=0x1400, ea=0x10000 + 256), NONE),
        ("tiled, 32 rows down", [(128, 64)], pair(1280, 640, tiled=1, ea=0x10000 + 32 * 0x1400), NONE),
        ("tiled, a region that is no multiple of 64 KB", [(128, 64)], pair(1280, 640, tiled=1, base=0x8000, ea=0x8000), NONE),
        ("tiled, before the region", [(128, 64)], pair(1280, 640, tiled=1, base=0x20000), NONE),
        ("tiled, bank 4", [(128, 64)], pair(1280, 640, tiled=1, bank=4), NONE),
        ("a border larger than a tile", [(16, 4), (16, 8)], pair(64, 64, by=5), 1),
        ("does not divide", [(48, 16), (32, 16)], pair(64, 64), 1),
        ("does not fit", [(640, 360), (80, 45)], pair(1280, 720), 1),
        ("a scratch picture has no transfers", [(64, 64)], pair(64, 64) + (image(SCRATCH, 8192, 2, 4, pitch=0, ea=0),), 0),
        ("a scratch picture of 4 GB", [(64, 64)], pair(64, 64) + (image(SCRATCH, 32768, 32768, 4, pitch=0, ea=0),), NONE),
    ]
    for name, candidates, images, want in cases:
        got = choose(candidates, *images)
        assert got == want, "tile size, %s: %d, not %d" % (name, got, want)
        checks += 1


for part in (conversions, rops, light, resample, blur, fuzziness, lens, tiles, regions, sizes):
    part()
print("%d numbers" % checks)
