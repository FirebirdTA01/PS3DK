"""The pose kernels of libedgeanim against plain versions in double precision,
written from the definitions.  usage: edgeanim-pose-test.py KERNELS.so"""
import ctypes
import math
import random
import struct
import sys

lib = ctypes.CDLL(sys.argv[1])
rnd = random.Random(20261217)
worst = {}


class Block:
    """Memory aligned to 16 bytes, with a guard behind it."""
    GUARD = b"\xa5" * 64

    def __init__(self, data):
        self.size = len(data)
        self.raw = ctypes.create_string_buffer(self.size + 80)
        self.at = (ctypes.addressof(self.raw) + 15) & ~15
        ctypes.memmove(self.at, bytes(data) + self.GUARD, self.size + 64)

    def bytes(self):
        got = ctypes.string_at(self.at, self.size + 64)
        assert got[self.size:] == self.GUARD, "written behind the end"
        return got[:self.size]

    def floats(self):
        return list(struct.unpack(f"={self.size // 4}f", self.bytes()))

    @property
    def p(self):
        return ctypes.c_void_p(self.at)


def floats(v):
    return Block(struct.pack(f"={len(v)}f", *v))


# ---- plain versions ----

def mul(a, b):
    ax, ay, az, aw = a
    bx, by, bz, bw = b
    return (aw * bx + ax * bw + ay * bz - az * by, aw * by - ax * bz + ay * bw + az * bx,
            aw * bz + ax * by - ay * bx + az * bw, aw * bw - ax * bx - ay * by - az * bz)


def conj(q):
    return (-q[0], -q[1], -q[2], q[3])


def rotate(q, v):
    return mul(mul(q, (*v, 0.0)), conj(q))[:3]


HALF_TURN = 1e-6      # below this dot product both ways round are equally short


def slerp(a, b, f, other_way=False):
    d = sum(x * y for x, y in zip(a, b))
    if (d < 0) != other_way:
        d, b = -d, tuple(-x for x in b)
    angle = math.acos(max(-1.0, min(d, 1.0)))
    if angle < 1e-7:
        wa, wb = 1 - f, f
    else:
        wa, wb = math.sin((1 - f) * angle) / math.sin(angle), math.sin(f * angle) / math.sin(angle)
    return tuple(x * wa + y * wb for x, y in zip(a, b))


def lerp(a, b, f):
    return tuple(x + (y - x) * f for x, y in zip(a, b))


def add(a, b):
    return (mul(a[0], b[0]), tuple(x + y for x, y in zip(a[1], b[1])), tuple(x * y for x, y in zip(a[2], b[2])))


def subtract(a, b):
    return (mul(a[0], conj(b[0])), tuple(x - y for x, y in zip(a[1], b[1])), tuple(x / y for x, y in zip(a[2], b[2])))


def mix(a, b, f):
    return (slerp(a[0], b[0], f), lerp(a[1], b[1], f), lerp(a[2], b[2], f))


def matrix(j):
    """Columns x, y, z and translation."""
    q, t, s = j
    return [tuple(c * k for c in rotate(q, e)) for e, k in zip(((1, 0, 0), (0, 1, 0), (0, 0, 1)), s)] + [tuple(t)]


def times(m, v, w):
    return tuple(m[0][i] * v[0] + m[1][i] * v[1] + m[2][i] * v[2] + m[3][i] * w for i in range(3))


def matmul(a, b):
    return [times(a, b[k], 1 if k == 3 else 0) for k in range(4)]


# ---- data ----

def joint(scale=(0.5, 2.0), uniform=False):
    while True:
        q = [rnd.gauss(0, 1) for _ in range(4)]
        n = math.sqrt(sum(x * x for x in q))
        if n > 0.1:
            break
    if rnd.random() < 0.15:
        q[rnd.randrange(4)] = 0.0
        n = math.sqrt(sum(x * x for x in q)) or 1.0
    s = [rnd.uniform(*scale)] * 3 if uniform else [rnd.uniform(*scale) for _ in range(3)]
    return (tuple(x / n for x in q), tuple(rnd.uniform(-10, 10) for _ in range(3)), tuple(s))


def single(j):
    """As the kernels see it."""
    return tuple(tuple(struct.unpack("=f", struct.pack("=f", x))[0] for x in part) for part in j)


def garbage():
    return (tuple(rnd.choice((1e18, -1e18, 0.0, 3e4)) for _ in range(4)),) + tuple(
        tuple(rnd.choice((1e30, -1e30, 0.0)) for _ in range(3)) for _ in range(2))


def pack(joints):
    return floats([x for q, t, s in joints for x in (*q, *t, 1.0, *s, 1.0)])


def unpack(f):
    return [(tuple(f[i:i + 4]), tuple(f[i + 4:i + 7]), tuple(f[i + 8:i + 11])) for i in range(0, len(f), 12)]


def pack_matrices(ms, rows):
    return floats([x for m in ms for x in ([m[c][r] for r in range(3) for c in range(4)] if rows else
                                           [x for c in range(4) for x in (*m[c], float(c == 3))])])


def unpack_matrices(f, rows):
    if rows:
        return [[tuple(f[i + 4 * r + c] for r in range(3)) for c in range(4)] for i in range(0, len(f), 12)]
    for i in range(0, len(f), 16):
        assert [f[i + 3], f[i + 7], f[i + 11], f[i + 15]] == [0, 0, 0, 1]
    return [[tuple(f[i + 4 * c:i + 4 * c + 3]) for c in range(4)] for i in range(0, len(f), 16)]


def near(name, got, want, limit, size=1.0):
    # max() leaves out a NaN that is not the first.
    assert len(got) == len(want) and all(map(math.isfinite, got)), f"{name}: {got} for {want}"
    e = max(abs(g - w) for g, w in zip(got, want)) / size
    worst[name] = max(worst.get(name, 0.0), e)
    assert e <= limit, f"{name}: {got} for {want}, error {e:g}"


def near_rotation(name, got, want, limit):
    flip = sum(g * w for g, w in zip(got, want)) < 0
    near(name, got, [-w for w in want] if flip else want, limit)


def near_control():
    """near() must refuse each of these."""
    for lane in range(4):
        for bad in (math.nan, math.inf, -math.inf, 1e-3):
            try:
                near("control", [bad if i == lane else 0.0 for i in range(4)], [0.0] * 4, 1e-6)
            except AssertionError:
                continue
            raise SystemExit(f"near() accepts {bad} in element {lane}")
    worst.pop("control", None)


# ---- tests ----

def weights(n):
    return [rnd.choice((0, 0, 255, 255, rnd.randrange(1, 255), rnd.randrange(1, 255))) for _ in range(n)]


def share(lw, rw, alpha):
    """The blend factor of partial animations, for weights that are not both 0."""
    if rw > lw:
        return alpha * lw / rw + 1 - lw / rw
    return alpha * rw / lw


def result(mode, l, r, lw, rw, alpha, user, flag):
    """Value (None: not defined) and weight."""
    plus = (lambda a, b: a + b) if user else add
    minus = (lambda a, b: a - b) if user else subtract
    blended = (lambda a, b, f: a + (b - a) * f) if user else mix
    if user and flag & 2:
        compose_plus, compose_minus = max, min
    else:
        compose_plus, compose_minus = plus, minus
    if mode == 3:
        if not lw and not rw:
            return None, 0
        f = share(lw, rw, alpha)
        v = r if not lw else l if not rw else blended(l, r, f)
        return v, (1 - f) * lw + f * rw
    if mode == 0:
        if not lw:
            return None, 0
        return (blended(l, plus(l, r), alpha * rw / 255) if rw else l), lw
    if mode == 1:
        if not lw and not rw:
            return None, 0
        return (r if not lw else l if not rw else compose_plus(l, r)), min(255, lw + rw)
    if not lw or not rw:
        return None, 0
    return compose_minus(l, r), min(255, lw + rw)


def blend_test():
    cases = half_turns = 0
    for mode in range(4):
        for round_ in range(60):
            n = 4 * rnd.randrange(1, 9)
            alpha = rnd.choice((0.0, 1.0, 0.5, rnd.random(), rnd.random()))
            alpha = struct.unpack("=f", struct.pack("=f", alpha))[0]
            close = round_ % 7 == 3         # close together, and the same
            lw, rw = ([255] * n, [255] * n) if close else (weights(n), weights(n))
            null_l, null_r = round_ % 5 == 1, round_ % 5 == 2
            if null_l:
                lw = [255] * n
            if null_r:
                rw = [255] * n
            left = [single(joint()) if w else garbage() for w in lw]
            right = [single(joint()) if w else garbage() for w in rw]
            if close:
                right = [l if i % 2 else single((slerp(l[0], joint()[0], 1e-3), l[1], l[2])) for i, l in enumerate(left)]
            a, b, wa, wb, ow = pack(left), pack(right), Block(lw), Block(rw), Block([7] * n)
            out = a if round_ % 3 == 0 else Block(b"\xee" * 48 * n)      # also in place
            args = (a.p, None if null_l else wa.p, b.p, None if null_r else wb.p, ctypes.c_float(alpha))
            if mode == 3:
                lib.anim_blend(out.p, ow.p, *args, n)
            else:
                lib.anim_blend_relative(out.p, ow.p, *args, mode, n)
            for i, (g, gw) in enumerate(zip(unpack(out.floats()), ow.bytes())):
                v, w = result(mode, left[i], right[i], lw[i], rw[i], alpha, False, 0)
                assert abs(gw - w) <= 0.51, (mode, lw[i], rw[i], alpha, gw, w)
                if v is not None:
                    want = v[0]
                    if mode in (0, 3) and lw[i] and rw[i]:
                        to = right[i][0] if mode == 3 else mul(left[i][0], right[i][0])
                        if abs(sum(x * y for x, y in zip(left[i][0], to))) < HALF_TURN:
                            f = share(lw[i], rw[i], alpha) if mode == 3 else alpha * rw[i] / 255
                            want = min((slerp(left[i][0], to, f, way) for way in (False, True)),
                                       key=lambda q: min(math.dist(q, g[0]), math.dist(q, [-x for x in g[0]])))
                            half_turns += 1
                    near_rotation("blend rotation", g[0], want, 2e-6)
                    near("blend translation", g[1], v[1], 4e-6, 10)
                    near("blend scale", g[2], v[2], 4e-6, 4)
                    if not lw[i] or not rw[i]:
                        assert g == v, ("a joint that only one side has must stay the same", mode, g, v)
                cases += 1
            # user channels
            fl = [rnd.randrange(0, 32) for _ in range(n)]
            null_f = round_ % 4 == 1
            if null_f:
                fl = [0] * n
            left = [struct.unpack("=f", struct.pack("=f", rnd.uniform(-2, 2)))[0] if w else 1e30 for w in lw]
            right = [struct.unpack("=f", struct.pack("=f", rnd.uniform(-2, 2)))[0] if w else -1e30 for w in rw]
            a, b, ow, f = floats(left), floats(right), Block([7] * n), Block(fl)
            lib.anim_blend_user(b.p if round_ % 2 else a.p, ow.p, a.p, None if null_l else wa.p, b.p, None if null_r else wb.p,
                                None if null_f else f.p, ctypes.c_float(alpha), mode, n)
            for i, (g, gw) in enumerate(zip((b if round_ % 2 else a).floats(), ow.bytes())):
                v, w = result(mode, left[i], right[i], lw[i], rw[i], alpha, True, fl[i])
                assert abs(gw - w) <= 0.51, (mode, lw[i], rw[i], alpha, gw, w)
                if v is not None:
                    near("user channel", [g], [min(max(v, 0.0), 1.0) if fl[i] & 1 else v], 2e-6, 2)
    print(f"  blending: {cases} joints and channels in 4 modes, with weights, undefined sides, "
          f"{half_turns} half turns and in place")


def linkage(parents, flags):
    """Groups of four; a joint comes after the group of its parent."""
    done, left, out = set(), list(range(len(parents))), []
    while left:
        ready = [j for j in left if parents[j] < 0 or parents[j] in done][:4]
        for j in ready + [ready[-1]] * (4 - len(ready)):
            out += [j, (0x7fff if parents[j] < 0 else parents[j]) | (0x8000 if flags[j] else 0)]
        done.update(ready)
        left = [j for j in left if j not in ready]
    return out


def space_test():
    joints_seen = 0
    for round_ in range(120):
        n = rnd.randrange(1, 60)
        parents = [-1 if not i or rnd.random() < 0.05 else rnd.randrange(max(0, i - rnd.choice((1, 4, 60))), i) for i in range(n)]
        compensate = [round_ % 3 == 1 and rnd.random() < 0.4 for _ in range(n)]
        pairs = linkage(parents, compensate)
        link = Block(struct.pack(f"={len(pairs)}H", *pairs))
        count, full = len(pairs) // 2, (n + 4) & ~3
        deep = (0.8, 1.25)
        uniform = round_ % 2 == 0        # joints hold no shear, so only then is world to local exact
        local = [single(joint(deep, uniform)) for _ in range(n)]
        root = single(joint(deep, uniform))
        data, top = pack(local + [joint()] * (full - n)), pack([root])
        own = [tuple(s / p for s, p in zip(local[i][2], local[parents[i]][2])) if compensate[i] and parents[i] >= 0 else local[i][2]
               for i in range(n)]

        # joints
        want = []
        for i in range(n):
            q, t, s = root if parents[i] < 0 else want[parents[i]]
            want.append((mul(q, local[i][0]), tuple(a + b for a, b in zip(t, rotate(q, [a * b for a, b in zip(s, local[i][1])]))),
                         tuple(a * b for a, b in zip(s, own[i]))))
        out = Block(b"\xee" * 48 * full)
        lib.anim_space(out.p, data.p, top.p, link.p, count, 0, 0)
        for g, w in zip(unpack(out.floats()), want):
            near_rotation("world rotation", g[0], w[0], 2e-5)
            near("world translation", g[1], w[1], 2e-5, 10 + max(map(abs, w[1])))
            near("world scale", g[2], w[2], 2e-5, max(w[2]))
        back = Block(b"\xee" * 48 * full)
        lib.anim_space(back.p, out.p, top.p, link.p, count, 0, 1)
        for i, (g, w) in enumerate(zip(unpack(back.floats()), local)):
            size = 1 + max(map(abs, want[i][1])) / min(1.0, *(want[parents[i]][2] if parents[i] >= 0 else root[2]))
            near_rotation("local rotation", g[0], w[0], 5e-5)
            near("local translation", g[1], w[1], 5e-5, 10 + size)
            near("local scale", g[2], w[2], 1e-4, max(w[2]))

        # matrices
        want = []
        for i in range(n):
            up = matrix(root) if parents[i] < 0 else want[parents[i]]
            want.append(matmul(up, matrix((local[i][0], local[i][1], own[i]))))
        for rows in (True, False):
            out = Block(b"\xee" * (48 if rows else 64) * full)
            lib.anim_space(out.p, data.p, top.p, link.p, count, 1 if rows else 2, 0)
            for g, w in zip(unpack_matrices(out.floats()[:n * (12 if rows else 16)], rows), want):
                for c in range(4):
                    near("world matrix", g[c], w[c], 3e-5, (10 if c == 3 else 1) + max(map(abs, w[c])))
            back = Block(b"\xee" * 48 * full)
            lib.anim_space(back.p, out.p, top.p, link.p, count, 1 if rows else 2, 1)
            for i, (g, w) in enumerate(zip(unpack(back.floats()), local)):
                size = 1 + max(map(abs, want[i][3])) * 4
                near_rotation("local rotation from matrix", g[0], w[0], 2e-4)
                near("local translation from matrix", g[1], w[1], 2e-4, 10 + size)
                near("local scale from matrix", g[2], w[2], 2e-4, max(w[2]))
        joints_seen += n
    print(f"  spaces: {joints_seen} joints in 120 skeletons, to world space and back, as joints and matrices")


def convert_test():
    n = 2000
    joints = [single(joint()) for _ in range(n)]
    special = [(0, 0, 0, 1), (1, 0, 0, 0), (0, 1, 0, 0), (0, 0, 1, 0), (0.5, 0.5, 0.5, 0.5), (0.5, -0.5, 0.5, -0.5)]
    r = math.sqrt(0.5)
    special += [(r, r, 0, 0), (0, r, r, 0), (r, 0, 0, r), (0, 0, r, -r), (r, 0, -r, 0)]
    for i, q in enumerate(special):
        joints[i] = single((q, joints[i][1], joints[i][2]))
    data = pack(joints)
    for rows in (True, False):
        out = Block(b"\xee" * (48 if rows else 64) * n)
        lib.anim_convert(out.p, data.p, n, 0 if rows else 1)
        for g, j in zip(unpack_matrices(out.floats(), rows), joints):
            for c, w in enumerate(matrix(j)):
                near("matrix", g[c], w, 1e-6, 10 if c == 3 else 2)
        back = Block(b"\xee" * 48 * n)
        lib.anim_convert(back.p, out.p, n, 2 if rows else 3)
        for g, j in zip(unpack(back.floats()), joints):
            near_rotation("rotation of a matrix", g[0], j[0], 2e-6)
            near("scale of a matrix", g[2], j[2], 2e-6, 2)
            assert g[1] == j[1]
    dual, back = Block(b"\xee" * 48 * n), Block(b"\xee" * 48 * n)
    lib.anim_convert(dual.p, data.p, n, 4)
    f = dual.floats()
    for i, j in enumerate(joints):
        want = mul(tuple(x / 2 for x in j[1]) + (0.0,), j[0])
        assert tuple(f[12 * i:12 * i + 4]) == j[0] and tuple(f[12 * i + 8:12 * i + 11]) == j[2]
        near("dual part", f[12 * i + 4:12 * i + 8], want, 1e-6, 10)
    lib.anim_convert(back.p, dual.p, n, 5)
    for g, j in zip(unpack(back.floats()), joints):
        assert g[0] == j[0] and g[2] == j[2]
        near("translation of a dual quaternion", g[1], j[1], 1e-6, 10)
    a, b = [matrix(joint()) for _ in range(500)], [matrix(joint()) for _ in range(500)]
    pa, pb, out = pack_matrices(a, True), pack_matrices(b, True), Block(bytes(48 * 500))
    lib.anim_multiply(out.p, pa.p, pb.p, 500)
    for g, x, y in zip(unpack_matrices(out.floats(), True), a, b):
        for c, w in enumerate(matmul(x, y)):
            near("product", g[c], w, 1e-6, 60 if c == 3 else 12)
    print(f"  conversions: {n} joints to matrices and dual quaternions and back, 500 products")


def mirror_test():
    names = {"none": 0x881122b3, "link": 0xb8219203, "both": 0x08192233}
    pairs, n = [(0, 0, names["none"]), (1, 2, names["link"]), (5, 3, names["both"])], 12
    pairs += [(6 + i, 6 + (i ^ 1), rnd.getrandbits(32) & 0xbbbbbbbb) for i in (0, 2)]
    joints, w = [single(joint()) for _ in range(n)], [rnd.randrange(256) for _ in range(n)]

    def apply(spec, j):
        def field(shift, v):
            x = spec >> shift & 15
            return -v[x & 3] if x & 8 else v[x & 3]
        t = (*j[1], 1.0)
        return (tuple(field(s, j[0]) for s in (28, 20, 12, 4)), tuple(field(s, t) for s in (24, 16, 8)), j[2])

    want, ww = list(joints), list(w)
    for a, b, spec in pairs:
        want[a], want[b] = apply(spec, joints[b]), apply(spec, joints[a])
        ww[a], ww[b] = w[b], w[a]
    data, weights_ = pack(joints), Block(w)
    spec = Block(b"".join(struct.pack("=HHI", *p) for p in pairs))
    lib.anim_mirror(data.p, weights_.p, spec.p, len(pairs))
    assert unpack(data.floats()) == want and list(weights_.bytes()) == ww
    # The three usual ones are reflections at x = 0: for a joint alone, the matrix is M' = X M X.
    one = single(joint())
    got = matrix(apply(names["none"], one))
    for c, column in enumerate(matrix(one)):
        near("reflection", got[c], [x * (-1 if (r == 0) != (c == 0) else 1) for r, x in enumerate(column)], 1e-6, 10)
    print(f"  mirroring: {len(pairs)} pairs")


# ---- Compressed animations ----

def number(code, field):
    """The value of CODE: 1 bit for a sign, 4 for the exponent's size, 5 for the mantissa's."""
    s, e, m = field >> 9 & 1, field >> 5 & 15, field & 31
    if e:
        x = (1 + (code & ((1 << m) - 1)) / (1 << m)) * 2.0 ** ((code >> m & ((1 << e) - 1)) - ((1 << (e - 1)) - 1))
        return -x if s and code >> (e + m) else x
    return 0.0 if not m else (code - (2 << m) if s and code >> m else code) / ((1 << m) - 1)


def packing(kind):
    """Bits for each component: 32 in all at most."""
    while True:
        fields = [rnd.choice((0, 512)) | rnd.choice((0, 0, rnd.randrange(1, 6))) << 5 | rnd.randrange(0, 14) for _ in range(1 if kind == 3 else 3)]
        if kind == 0:
            fields = [512 | rnd.randrange(4, 11) for _ in range(3)]
        fields = [f if f & 31 or f >> 5 & 15 else 0 for f in fields]
        if sum(width(f) for f in fields) <= 32:
            return sum(f << (22 - 10 * i) for i, f in enumerate(fields)) | (rnd.randrange(4) if kind == 0 else 0)


def width(field):
    return (field >> 9) + (field >> 5 & 15) + (field & 31)


def exact(kind, form, spec):
    """A value that the form holds without a loss."""
    if form == "packed":
        fields = [spec >> (22 - 10 * i) & 1023 for i in range(1 if kind == 3 else 3)]
        while True:
            v = [number(rnd.getrandbits(width(f)) if width(f) else 0, f) for f in fields]
            if kind:
                return v
            rest = 1 - sum(x * x for x in v)
            if rest > 0.01:
                v.insert(spec & 3, math.sqrt(rest))
                return v
    if kind == 0 and form == "small":
        while True:
            v = [(rnd.randrange(32768) - 16383) * 2 / 32767 * math.sqrt(0.5) for _ in range(3)]
            rest = 1 - sum(x * x for x in v)
            if rest > max(x * x for x in v) + 1e-3:
                v.insert(rnd.randrange(4), rnd.choice((-1, 1)) * math.sqrt(rest))
                return v
    return list(joint()[0]) if kind == 0 else [rnd.uniform(-20, 20) for _ in range(1 if kind == 3 else 3)]


def evaluate_test():
    count = stored = 0
    for round_ in range(160):
        joints, channels = rnd.randrange(1, 40), rnd.randrange(0, 12)
        frames, per_set = rnd.choice((1, 2, 3, rnd.randrange(2, 90))), rnd.choice((1, 2, 33, 34, rnd.randrange(1, 60)))
        flags = rnd.choice((0, 16, 15, rnd.randrange(32)))
        forms = ["packed" if flags >> k & 1 else "small" if k == 0 and not flags & 16 else "floats" for k in range(4)]
        constant = [packing(k) for k in range(4)]
        tracks, values, keys, want = [], [], [], {}
        for kind in range(4):
            some = rnd.random()
            for index in range(channels if kind == 3 else joints):
                if rnd.random() > some:
                    continue
                moves = frames > 1 and rnd.random() < 0.6
                spec = packing(kind) if moves else constant[kind]
                v = [exact(kind, forms[kind], spec) for _ in range(frames if moves else 1)]
                key = [f % per_set == 0 or f == frames - 1 or rnd.random() < some for f in range(frames)]
                tracks += [kind, index, len(v), spec]
                values += [x for row in v for x in row]
                if moves:
                    keys += key
                want[kind, index] = [(f, v[f]) for f in range(frames) if key[f]] if moves else [(0, v[0])]
        weights_ = [rnd.randrange(256) for _ in range((joints + 3) // 4 * 4 + (channels + 3) // 4 * 4)] if rnd.random() < 0.5 else []
        u32 = lambda v: (ctypes.c_uint32 * max(1, len(v)))(*v)
        room = 1 << 20
        out, numbers = Block(bytes(room)), floats(values)
        size = lib.anim_write(out.p, room, u32([joints, channels, frames, per_set, flags]), ctypes.c_float(30.0), u32(constant),
                              bytes(weights_), len(weights_), u32(tracks), len(tracks) // 4, numbers.p, bytes(map(int, keys)))
        assert size <= room and size % 16 == 0
        data = out.bytes()[:size]
        stored += size

        def field(form, at):
            return struct.unpack_from(">" + form, data, at)
        header, sets, buffer = field("H", 12)[0], field("H", 18)[0], field("H", 20)[0]
        pose_weights = field("I", 0x28)[0]
        if weights_:
            at = field("I", 0x34)[0]
            assert at == header and list(data[at:at + len(weights_)]) == weights_
        info, entries = 0x3c + field("I", 0x3c)[0], 0x38 + field("I", 0x38)[0]
        head = Block(data[:header])
        for s in range(sets - 1):
            base, intra = field("2H", info + 4 * s)
            size, at = field("2I", entries + 8 * s)
            assert header % 16 == at % 16 == size % 16 == 0 and header + pose_weights + size <= buffer
            frame_set = Block(data[at:at + size])       # what the SPU loads
            for _ in range(6):
                f = rnd.randrange(intra + 2)
                share = single([[rnd.choice((0.0, rnd.random()))]])[0][0] if f <= intra and frames > 1 else 0.0
                mark = -77.0
                pose, user = floats([mark] * 12 * ((joints + 4) // 4 * 4)), floats([mark] * ((channels + 4) // 4 * 4))
                lib.anim_evaluate(pose.p, user.p, head.p, frame_set.p, intra, f, ctypes.c_float(share))
                got_pose, got_user = pose.floats(), user.floats()
                time = base + f + share
                for kind in range(4):
                    for index in range(channels if kind == 3 else joints):
                        got = [got_user[index]] if kind == 3 else got_pose[12 * index + 4 * kind:12 * index + 4 * kind + 4]
                        if (kind, index) not in want:
                            assert got == [mark] * len(got), "a channel that the animation does not have"
                            continue
                        key = want[kind, index]
                        i = max(i for i, (at_, _) in enumerate(key) if at_ <= time)
                        answers = [key[i][1]]
                        if i + 1 < len(key):
                            (f0, a), (f1, b) = key[i], key[i + 1]
                            part = (time - f0) / (f1 - f0)
                            if kind:
                                answers = [[x + (y - x) * part for x, y in zip(a, b)]]
                            else:
                                turn = abs(sum(x * y for x, y in zip(a, b)))
                                answers = [slerp(a, b, part)] + ([slerp(a, b, part, True)] if turn < 1e-4 else [])
                        if kind == 0:
                            answers += [[-x for x in v] for v in answers]
                        elif kind < 3:
                            assert got.pop() == 1
                        scale = max(1.0, max(abs(x) for _, v in key for x in v))
                        best = min(answers, key=lambda v: max(abs(x - y) for x, y in zip(v, got)))
                        near("evaluation", got, best, 3e-6, scale)
                        count += 1
    print(f"  evaluation: {count} values of 160 animations, {stored} bytes")


near_control()
blend_test()
space_test()
convert_test()
mirror_test()
evaluate_test()
print("  largest errors: " + ", ".join(f"{k} {v:.1e}" for k, v in worst.items()))
