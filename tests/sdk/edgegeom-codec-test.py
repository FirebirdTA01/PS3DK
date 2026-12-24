"""Run by edgegeom-codec-test.sh: check the kernels of libedgegeom against plain
versions that follow the description of each format.

usage: edgegeom-codec-test.py KERNELS.so"""
import ctypes
import math
import mmap
import random
import struct
import sys

lib = ctypes.CDLL(sys.argv[1])
rng = random.Random(7)
GUARD = 0xa5
I16N, F32, F16, U8N, I16, X11, U8, FIXED, UNIT = range(1, 10)
ROOT = math.sqrt(0.5)


class Memory:
    """SIZE bytes at a multiple of 16, plus SKEW, with guard bytes on both sides."""

    def __init__(self, size, data=b"", skew=0):
        self.raw = ctypes.create_string_buffer(bytes([GUARD]) * (size + 160 + skew), size + 160 + skew)
        self.start = (-ctypes.addressof(self.raw)) % 16 + 64 + skew
        self.size = size
        self.raw[self.start:self.start + len(data)] = data

    def at(self, offset=0):
        return ctypes.c_void_p(ctypes.addressof(self.raw) + self.start + offset)

    def data(self):
        assert set(self.raw[:self.start] + self.raw[self.start + self.size:]) <= {GUARD}, "bytes outside"
        return self.raw[self.start:self.start + self.size]


class Page:
    """SIZE bytes, rounded up to 16, directly before a page that can be read but not
    written: a write behind the end stops the test, also one that changes nothing."""
    libc = ctypes.CDLL(None, use_errno=True)

    def __init__(self, size, data=b""):
        page, whole = mmap.PAGESIZE, -(-size // mmap.PAGESIZE) * mmap.PAGESIZE + mmap.PAGESIZE
        self.map = mmap.mmap(-1, whole)
        self.view = ctypes.c_char.from_buffer(self.map)
        self.start = whole - page - -(-size // 16) * 16
        self.map[self.start:self.start + len(data)] = data
        assert self.libc.mprotect(ctypes.c_void_p(ctypes.addressof(self.view) + whole - page), ctypes.c_size_t(page), 1) == 0

    def at(self, offset=0):
        return ctypes.c_void_p(ctypes.addressof(self.view) + self.start + offset)

    def data(self, size):
        return self.map[self.start:self.start + size]


def signed(value, bits):
    return value - (1 << bits) if value >> (bits - 1) else value


def half(value):
    sign, power, rest = value >> 15, value >> 10 & 31, value & 1023
    size = rest / 2.0 ** 24 if power == 0 else (1024 + rest) * 2.0 ** (power - 25)
    return -size if sign else size


def plain_unpack(data, kind, count, fixed=(), offsets=(0, 0, 0, 0)):
    """Four numbers from the bytes of one attribute."""
    out = [0.0, 0.0, 0.0, 1.0]
    if kind in (I16N, I16):
        for c, x in enumerate(struct.unpack(">%dh" % count, data)):
            out[c] = x / 32767 if kind == I16N else float(x)
    elif kind == F32:
        out[:count] = struct.unpack(">%df" % count, data)
    elif kind == F16:
        out[:count] = [half(x) for x in struct.unpack(">%dH" % count, data)]
    elif kind in (U8N, U8):
        out[:count] = [x / 255 if kind == U8N else float(x) for x in data]
    elif kind == X11:
        word, = struct.unpack(">I", data)
        out[:3] = signed(word & 2047, 11) / 1023, signed(word >> 11 & 2047, 11) / 1023, signed(word >> 22, 10) / 511
    elif kind == FIXED:
        left, word = 8 * len(data), int.from_bytes(data, "big")
        for c, (whole, part) in enumerate(fixed):
            left -= whole + part
            out[c] = ((word >> left & (1 << whole + part) - 1) + offsets[c]) / 2.0 ** part
    elif kind == UNIT:
        word = int.from_bytes(data, "big")
        small = [((x + 0.5) / 512 - 1) * ROOT for x in (word >> 14, word >> 4 & 1023)]
        big = math.sqrt(max(0.0, 1 - small[0] ** 2 - small[1] ** 2)) * (1 if word & 1 else -1)
        small.insert(min(word >> 2 & 3, 2), big)
        out = small + [1.0 if word & 2 else -1.0]
    return out


SIZE = {I16N: 2, F32: 4, F16: 2, U8N: 1, I16: 2, U8: 1}


def size_of(kind, count, fixed=()):
    if kind == FIXED:
        return sum(map(sum, fixed)) // 8
    return {X11: 4, UNIT: 3}.get(kind) or SIZE[kind] * count


def close(got, want, size, exact=False):
    return got == want if exact else abs(got - want) <= size


def check_unpack(kind, count, fixed=(), offsets=(0, 0, 0, 0)):
    size = size_of(kind, count, fixed)
    vertexes, offset = rng.choice((1, 3, 4, 8, 61)), rng.randrange(20)
    stride, rows = offset + size + rng.randrange(8), []
    stream = bytearray()
    for _ in range(vertexes):
        row = bytearray(rng.randbytes(stride))
        if kind == F32:
            row[offset:offset + size] = struct.pack(">%df" % count, *[rng.uniform(-9, 9) for _ in range(count)])
        rows.append(bytes(row[offset:offset + size]))
        stream += row
    # The kernels can read, and not write, up to three vertexes after the last.
    source = Memory(len(stream) + 4 * stride + 32, stream, rng.randrange(16))
    table = Memory(16 * ((vertexes + 3) & -4))
    block = (ctypes.c_uint8 * 8)(*[x for pair in fixed for x in pair])
    lib.geom_unpack(table.at(), source.at(offset), stride, vertexes, kind, count, block, (ctypes.c_int32 * 4)(*offsets))
    got, source_after = struct.unpack("<%df" % (4 * vertexes), table.data()[:16 * vertexes]), source.data()
    assert source_after[:len(stream)] == stream
    for i, row in enumerate(rows):
        want = plain_unpack(row, kind, count, fixed, offsets)
        for c in range(4):
            near = 1e-3 if kind == UNIT else abs(want[c]) * 2e-7 + 1e-12
            assert close(got[4 * i + c], want[c], near, kind == F32), (kind, count, fixed, offsets, i, c, want, got[4 * i:4 * i + 4])


def check_pack(kind, count):
    size = size_of(kind, count)
    vertexes, offset = rng.choice((1, 2, 3, 4, 7, 61)), rng.randrange(20)
    stride = offset + size + rng.randrange(8)
    stride = rng.choice((stride, stride + 24, stride + 15 & -16))
    span = {I16: 40000, U8: 300, F16: 70000}.get(kind, 1.3)
    values = [rng.choice((rng.uniform(-span, span), rng.uniform(-1, 1), rng.uniform(-1e-4, 1e-4), float(rng.randrange(-1, 3))))
              for _ in range(4 * vertexes)]
    values = struct.unpack("<%df" % len(values), struct.pack("<%df" % len(values), *values))
    table = Memory(16 * vertexes, struct.pack("<%df" % len(values), *values))
    out = Memory(stride * vertexes, skew=rng.randrange(16))
    lib.geom_pack(out.at(offset), stride, vertexes, kind, count, table.at())
    data = out.data()
    low, high, step = {I16N: (-1, 1, 1 / 32767), U8N: (0, 1, 1 / 255), I16: (-32768, 32767, 1), U8: (0, 255, 1),
                       F32: (-1e9, 1e9, 0), F16: (-65504, 65504, 0), X11: (-1, 1, 1 / 1023)}[kind]
    for i in range(vertexes):
        row = data[i * stride:(i + 1) * stride]
        assert set(row[:offset] + row[offset + size:]) <= {GUARD}, "bytes between the attributes"
        got = plain_unpack(row[offset:offset + size], kind, count)
        for c in range(3 if kind == X11 else count):
            want = min(max(values[4 * i + c], low), high)
            unit = step * (1023 / 511 if kind == X11 and c == 2 else 1)
            near = max(abs(want) / 2048, 2.0 ** -25) if kind == F16 else unit / 2
            # 1%: near 32767 a float has steps of 1/512, so a half is not exact.
            assert close(got[c], want, near * 1.01, kind == F32), (kind, count, i, c, want, got)


def bits(values, width):
    """VALUES of WIDTH bits, one after the other, as whole bytes."""
    word = 0
    for x in values:
        word = word << width | x
    size = (len(values) * width + 7) // 8
    return (word << 8 * size - len(values) * width).to_bytes(size, "big")


EDGES = ((0, 2), (2, 1), (1, 0))


def compress(triangles):
    """The compressed form of a triangle list."""
    codes, fresh, last = [], [], None
    for t in triangles:
        code = next((k for k, (a, b) in enumerate(EDGES) if last and t[:2] == (last[a], last[b])), 3)
        codes.append(code)
        fresh += t if code == 3 else t[2:]
        last = t
    flags, numbers, following = [], [], 0
    for x in fresh:
        flags.append(int(x != following))
        if x == following:
            following += 1
        else:
            numbers.append(x)
    steps = [signed((x - (numbers[i - 8] if i >= 8 else 0)) & 65535, 16) for i, x in enumerate(numbers)]
    base = -min(steps, default=0)
    if max(steps, default=0) + base > 65535:        # as they are
        base, steps = 0, [s & 65535 for s in steps]
    width = max((s + base).bit_length() for s in steps) if steps else 0
    first = bits(flags, 1)
    return (struct.pack(">HHHBB", len(numbers), base & 65535, len(first), width, 0) + first + bits(codes, 2)
            + bits([s + base for s in steps], width))


def mesh(count, vertexes, reuse):
    out = []
    following = 0
    for _ in range(count):
        new = []
        for _ in range(3):
            if rng.random() < reuse or following >= vertexes:
                new.append(rng.randrange(vertexes))
            else:
                new.append(following)
                following += 1
        if out and rng.random() < 0.8:
            a, b = rng.choice(EDGES)
            new[:2] = out[-1][a], out[-1][b]
        out.append(tuple(new))
    return out


def check_indexes(count, vertexes, reuse, spare):
    triangles = mesh(count, vertexes, reuse)
    data = compress(triangles)
    size = max((6 * count + 15 & -16) + 48, len(data) + 15 & -16)
    table = Memory(size + spare, data)
    lib.geom_decode_indexes(table.at(), 3 * count, table.at(size + spare))
    got = struct.unpack(">%dH" % (3 * count), table.data()[:6 * count])
    want = tuple(x for t in triangles for x in t)
    assert got == want, (count, vertexes, reuse, next(i for i in range(3 * count) if got[i] != want[i]))
    # Room for the list and its compressed form only.
    size = max(6 * count + 15 & -16, len(data) + 15 & -16)
    table = Page(size, data)
    lib.geom_decode_indexes(table.at(), 3 * count, table.at(size))
    assert table.data(6 * count) == struct.pack(">%dH" % (3 * count), *want), "without room behind the list"


def floats(rows):
    flat = [x for row in rows for x in row]
    return struct.pack("<%df" % len(flat), *flat)


def rows_of(memory, n):
    flat = struct.unpack("<%df" % (4 * n), memory.data()[:16 * n])
    return [flat[4 * i:4 * i + 4] for i in range(n)]


def mul(m, v):
    return [sum(a * b for a, b in zip(row, v)) for row in m]


def turn():
    """A random rotation, three rows."""
    q = [rng.gauss(0, 1) for _ in range(4)]
    size = math.sqrt(sum(x * x for x in q))
    w, x, y, z = (a / size for a in q)
    return [[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
            [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
            [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]]


def unit(v):
    size = math.sqrt(sum(x * x for x in v))
    return [x / size for x in v]


def check_skin(layout, single, scaling):
    n, count = rng.choice((1, 5, 7, 40)), rng.choice((1, 4, 100))
    matrices = []
    for _ in range(count):
        size = [1, 1, 1] if scaling == 0 else [rng.uniform(.3, 3)] * 3 if scaling == 1 else [rng.uniform(.3, 3) for _ in range(3)]
        matrices.append([[r[c] * size[c] for c in range(3)] + [rng.uniform(-9, 9)] for r in turn()])
    whole = [m + [[0, 0, 0, 1]] for m in matrices]
    stored = matrices if layout == 0 else whole if layout == 1 else [[list(c) for c in zip(*m)] for m in whole]
    influences, weights = bytearray(), []
    for _ in range(n):
        if single:
            weights.append([(1.0, rng.randrange(count))])
            influences.append(weights[-1][0][1])
        else:
            cuts = sorted(rng.randrange(256) for _ in range(3))
            parts = [(b - a, rng.randrange(count)) for a, b in zip([0] + cuts, cuts + [255])]
            weights.append([(w / 255, m) for w, m in parts])
            for pair in parts:
                influences += bytes(pair)
    tables = [[[rng.uniform(-5, 5) for _ in range(3)] + [1.0] for _ in range(n)]]
    tables += [[unit([rng.gauss(0, 1) for _ in range(3)]) + [rng.choice((-1.0, 1.0))] for _ in range(n)] for _ in range(3)]
    memory = [Memory(16 * (n + 3 & -4), floats(t)) for t in tables]     # whole groups of four are written
    palette, bones = Memory(64 * count, floats([r for m in stored for r in m])), Memory(len(influences) + 16, influences)
    lib.geom_skin(*[m.at() for m in memory], n, palette.at(), count, layout, bones.at(), single, scaling)
    palette.data(), bones.data()
    got = [rows_of(m, n) for m in memory]
    for i in range(n):
        m = [[sum(w * matrices[k][r][c] for w, k in weights[i]) for c in range(4)] for r in range(3)]
        for t in range(4):
            v = tables[t][i]
            if t == 0:
                want, near = mul(m, v), 2e-4
            else:
                if t == 1 and scaling == 2:
                    x, y, z = [[m[r][c] for r in range(3)] for c in range(3)]
                    cross = lambda a, b: [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]
                    want = mul(list(zip(cross(y, z), cross(z, x), cross(x, y))), v[:3])
                else:
                    want = mul([r[:3] for r in m], v[:3])
                size = math.sqrt(sum(a * a for a in want))
                if scaling and size < 0.05:
                    continue
                want, near = unit(want) if scaling else want, 1e-3 if scaling else 1e-5
            assert all(close(a, b, near) for a, b in zip(got[t][i], want)) and got[t][i][3] == struct.unpack("f", struct.pack("f", v[3]))[0], \
                (layout, single, scaling, i, t, want, got[t][i])


def clip(polygon, plane):
    out = []
    for a, b in zip(polygon, polygon[1:] + polygon[:1]):
        da, db = (sum(p * x for p, x in zip(plane, v)) for v in (a, b))
        if da >= 0:
            out.append(a)
        if (da >= 0) != (db >= 0):
            t = da / (da - db)
            out.append([x + (y - x) * t for x, y in zip(a, b)])
    return out


SAMPLES = {1: [(.5, .5)], 2: [(.25, .25), (.75, .75), (.25, .75), (.75, .25)],
           4: [(.125, .625), (.375, .125), (.625, .875), (.875, .375)]}


PLANES = (0, 0, 1, 1), (0, 0, -1, 1), (1, 0, 0, 1), (-1, 0, 0, 1), (0, 1, 0, 1), (0, -1, 0, 1)


def covers(corners, width, height, samples):
    """Whether a triangle in clip space has a sample on the screen; also by how
    much the nearest edge passes it."""
    polygon = corners
    for plane in PLANES:
        polygon = clip(polygon, plane)
        if not polygon:
            return False
    points = [((x / w + 1) * width / 2, (1 - y / w) * height / 2) for x, y, _, w in polygon]
    area = sum(a[0] * b[1] - a[1] * b[0] for a, b in zip(points, points[1:] + points[:1]))
    side = 1 if area > 0 else -1
    for py in range(int(min(p[1] for p in points)) - 1, int(max(p[1] for p in points)) + 2):
        for px in range(int(min(p[0] for p in points)) - 1, int(max(p[0] for p in points)) + 2):
            for sx, sy in SAMPLES[samples]:
                x, y = px + sx, py + sy
                if all(((b[0] - a[0]) * (y - a[1]) - (b[1] - a[1]) * (x - a[0])) * side > 1e-6
                       for a, b in zip(points, points[1:] + points[:1])):
                    return True
    return False


def project(p):
    return (p[0] / p[3], p[1] / p[3])


def check_cull(samples, clockwise, size):
    width, height = 64, 48
    view = [[1.2, 0, 0, 0], [0, 1.6, 0, 0], [0, 0, -1.02, -0.2], [0, 0, -1, 0]]
    world = [r + [rng.uniform(-1, 1)] for r in turn()]
    points, triangles = [], []
    for k in range(60):
        middle = [rng.uniform(-6, 6), rng.uniform(-6, 6), rng.uniform(-9, 2)]
        corners = [[m + rng.uniform(-size, size) for m in middle] for _ in range(3)]
        if k < 5:       # one corner behind the eye, and all on the same pixel
            corners = [[.02, .01, -5], [-.02, .02, -5], [0, .05, 5]]
            corners = [[c + rng.uniform(-.005, .005) for c in corner] for corner in corners]
        for eye in corners:
            points.append([sum(world[r][c] * (eye[r] - world[r][3]) for r in range(3)) for c in range(3)] + [1.0])
        triangles.append([len(points) - 3, len(points) - 2, len(points) - 1])
    triangles += [[0, 0, 1], [5, 4, 5]]
    bias = rng.choice((0, 40))
    table = Memory(16 * len(points), floats(points))
    out = Memory(16 * len(points))
    # 0 to 1 for the depth, as with the usual viewport.
    screen = Memory(64, floats([[width / 2, -height / 2, .5, 0], [width / 2, height / 2, .5, 0], [0, 0, 0, 0], [width, height, 1, 0]]))
    camera, place = Memory(64, floats(view)), Memory(48, floats(world))
    lib.geom_project(out.at(), table.at(), len(points), camera.at(), place.at(), screen.at(), ctypes.c_float(samples))
    data = struct.pack(">%dH" % (3 * len(triangles)), *[i + bias for t in triangles for i in t])
    results = []
    for counts in (None, Memory(16, bytes(16))):
        indexes = Memory(len(data) + 15 & -16, data)
        left = lib.geom_cull(indexes.at(), len(data) // 2, out.at(), -bias, clockwise, counts and counts.at())
        flat = struct.unpack(">%dH" % left, indexes.data()[:2 * left])
        results.append([tuple(x - bias for x in flat[i:i + 3]) for i in range(0, left, 3)])
    assert results[0] == results[1] and struct.unpack("<8H", counts.data())[4] == len(triangles) - len(results[0])
    kept, wasted = set(results[0]), 0
    assert results[0] == [tuple(t) for t in triangles if tuple(t) in kept], "order"
    # Of those that stay, all stay again.  What is behind the list is not touched.
    for n in {min(n, len(results[0])) for n in (0, 3, 4, 5, 8, 9, 99)}:
        data = struct.pack(">%dH" % (3 * n), *[i + bias for t in results[0][:n] for i in t])
        data += b"\xa5" * (-len(data) % 16)
        indexes = Memory(len(data), data)
        assert lib.geom_cull(indexes.at(), 3 * n, out.at(), -bias, clockwise, None) == 3 * n, "all stay"
        assert indexes.data() == data, "all stay, but not as they were"
        indexes = Page(len(data), data)
        assert lib.geom_cull(indexes.at(), 3 * n, out.at(), -bias, clockwise, None) == 3 * n and indexes.data(len(data)) == data
    for t in triangles:
        clip_space = [mul(view, mul(world, points[i]) + [1]) for i in t]
        seen = len(set(t)) == 3 and covers(clip_space, width, height, samples)
        outside = any(all(sum(a * x for a, x in zip(plane, p)) < -1e-3 for p in clip_space) for plane in PLANES)
        assert not (outside and tuple(t) in kept), ("kept, but outside", clip_space)
        facing = False
        if all(p[3] > 1e-3 for p in clip_space):
            a, b, c = map(project, clip_space)
            area = (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0])      # y up: > 0 is counter-clockwise
            facing = clockwise != 0 and (-area if clockwise > 0 else area) > 1e-5
            if facing:
                assert tuple(t) not in kept, ("kept a back face", clip_space)
                continue
            if clockwise and abs(area) <= 1e-5:
                continue
        if seen:
            assert tuple(t) in kept, ("dropped", samples, clip_space)
        else:
            wasted += tuple(t) in kept
    assert (0, 0, 1) not in kept or any(mul(view, mul(world, points[i]) + [1])[3] <= 0 for i in (0, 1))
    return len(triangles) - len(kept), wasted


def check_hidden():
    view = [[1.2, 0, 0, 0], [0, 1.6, 0, 0], [0, 0, -1.02, -0.2], [0, 0, -1, 0]]
    walls = []
    for _ in range(rng.choice((1, 3, 8))):
        x, y, z = rng.uniform(-2, 2), rng.uniform(-1.5, 1.5), rng.uniform(-9, -5)
        half_x, half_y, slope = rng.uniform(.5, 2), rng.uniform(.5, 2), rng.uniform(-.3, .3)
        wall = [[x + a * half_x, y + b * half_y, z + a * slope, 1.0] for a, b in ((-1, -1), (1, -1), (1, 1), (-1, 1))]
        walls.append((wall if rng.random() < .5 else wall[::-1], x, y, z, half_x, half_y, slope))
    points = [[rng.uniform(-6, 6), rng.uniform(-6, 6), rng.uniform(-20, 1), 1.0] for _ in range(240)]
    for i in range(0, 240, 3):
        for k in (1, 2):
            points[i + k] = [points[i][c] + rng.uniform(-.5, .5) for c in range(3)] + [1.0]
    table, out = Memory(16 * 240, floats(points)), Memory(16 * 240)
    indexes = Memory(480, struct.pack(">240H", *range(240)))
    camera, corners = Memory(64, floats(view)), Memory(64 * len(walls), floats([c for w in walls for c in w[0]]))
    left = lib.geom_cull_hidden(out.at(), table.at(), 240, camera.at(), corners.at(), len(walls), indexes.at(), 240)
    kept = set(struct.unpack(">%dH" % left, indexes.data()[:2 * left])[::3])
    dropped = 0
    for i in range(0, 240, 3):
        def behind(p, wall, margin):
            _, x, y, z, half_x, half_y, slope = wall
            if p[2] >= -1e-6:
                return False
            # The ray from the eye (0, 0, 0) to P meets the wall at T * P.
            k = slope / half_x
            t = (z - k * x) / (p[2] - k * p[0]) if abs(p[2] - k * p[0]) > 1e-9 else -1
            return 0 < t < 1 + margin and abs(t * p[0] - x) < half_x + margin and abs(t * p[1] - y) < half_y + margin
        sure = any(all(behind(points[i + k], w, -1e-3) for k in range(3)) for w in walls)
        maybe = any(all(behind(points[i + k], w, 1e-3) for k in range(3)) for w in walls)
        assert (i in kept) if not maybe else (i not in kept) if sure else True, (i, sure, maybe, points[i:i + 3])
        dropped += i not in kept
    return dropped


for kind in (I16N, F32, F16, U8N, I16, U8):
    for count in (1, 2, 3, 4):
        for _ in range(40):
            check_unpack(kind, count)
            check_pack(kind, count)
for _ in range(100):
    check_unpack(X11, 1)
    check_pack(X11, 1)
    check_unpack(UNIT, rng.choice((3, 4)))
shapes = [((4, 12),) * 3, ((0, 10), (0, 10), (0, 10), (2, 0)), ((1, 23), (8, 16), (0, 24), (3, 21)), ((1, 10), (1, 10), (0, 10)),
          ((8, 0),), ((5, 2), (7, 18)), ((0, 30), (0, 2))]
for fixed in shapes:
    for _ in range(40):
        check_unpack(FIXED, len(fixed), fixed, [rng.randrange(-70000, 70000) if rng.random() < .8 else 0 for _ in range(4)])
tried = 0
for spare in (0, 40000):
    for vertexes in (3, 40, 600, 5000, 65535):
        for reuse in (0, 0.1, 0.6, 1):
            for count in (1, 2, 5, 8, 9, 17, 200, 3500):
                check_indexes(count, vertexes, reuse, spare)
                tried += 1
for layout in (0, 1, 2):
    for single in (0, 1):
        for scaling in (0, 1, 2):
            for _ in range(15):
                check_skin(layout, single, scaling)
dropped = wasted = total = 0
for samples in (1, 2, 4):
    for clockwise in (0, 1, -1):
        for size in (3, .5, .05):
            for _ in range(12):
                a, b = check_cull(samples, clockwise, size)
                dropped, wasted, total = dropped + a, wasted + b, total + 62
hidden = sum(check_hidden() for _ in range(100))
assert hidden > 500
print("  formats: every one read and written as described, nothing between or after the attributes changed")
print("  indexes: %d lists equal" % tried)
print("  skinning: positions, normals, tangents, binormals equal for each flavor and matrix format")
print("  culling: %d of %d triangles dropped, none of them visible; %d kept that have no sample" % (dropped, total, wasted))
print("  occluders: %d triangles dropped, all of them hidden" % hidden)
