"""Run by edgezlib-codec-test.sh: compare the codec of libedgezlib with zlib.

usage: edgezlib-codec-test.py CODEC.so FILE...   (the files are more test data)
"""
import ctypes
import random
import sys
import zlib

SEGMENT = 65536
GUARD = b"\xa5" * 64
codec = ctypes.CDLL(sys.argv[1])
rng = random.Random(5)


def call(function, data, capacity, *more):
    """Run a codec function on an output buffer with guard bytes after it."""
    out = ctypes.create_string_buffer(GUARD[:1] * (capacity + len(GUARD)), capacity + len(GUARD))
    written = ctypes.c_uint32()
    rc = function(out, ctypes.c_uint32(capacity), data, ctypes.c_uint32(len(data)),
                  *more, ctypes.byref(written))
    assert out.raw[capacity:] == GUARD, "written past the end of the output"
    return rc, out.raw[:written.value]


def inflate(data, capacity):
    return call(codec.ps3dk_inflate_raw, data, capacity)


def deflate(data, capacity, level):
    return call(codec.ps3dk_deflate_raw, data, capacity, ctypes.c_uint32(level))


def zlib_deflate(data, level, strategy=0):
    c = zlib.compressobj(level, 8, -15, 9, strategy)
    return c.compress(data) + c.flush()


def zlib_inflate(data, capacity):
    """The output, or None if zlib refuses the data or it gives more."""
    d = zlib.decompressobj(-15)
    try:
        out = d.decompress(data, capacity + 1)
    except zlib.error:
        return None
    return out if d.eof and len(out) <= capacity else None


def skewed():
    """Byte frequencies of a Fibonacci series: codes longer than 15 bits."""
    counts = [1, 1]
    while sum(counts) < 60000:
        counts.append(counts[-1] + counts[-2])
    values = [value for value, count in enumerate(counts) for _ in range(count)]
    rng.shuffle(values)
    return bytes(values[:SEGMENT])


def repetitive():
    """Random bytes of a small alphabet, mixed with copies of earlier ones."""
    size, alphabet, out = rng.randrange(9000), rng.choice((2, 4, 17, 64, 200)), bytearray()
    while len(out) < size:
        if out and rng.random() < 0.3:
            distance = rng.randrange(1, len(out) + 1)
            for _ in range(rng.randrange(3, 300)):
                out.append(out[-distance])
        else:
            out += bytes(rng.randrange(alphabet) for _ in range(rng.randrange(1, 40)))
    return bytes(out[:size])


segments = [b"", b"a", b"ab", b"abc", b"aaa", b"a" * 258, b"a" * 259, b"a" * SEGMENT,
            bytes(range(256)) * 256, rng.randbytes(SEGMENT), rng.randbytes(SEGMENT - 1)]
segments.append(skewed())
for name in sys.argv[2:]:
    with open(name, "rb") as f:
        content = f.read(16 * SEGMENT)
    segments += [content[k:k + SEGMENT] for k in range(0, len(content), SEGMENT)]
segments += [repetitive() for _ in range(200)]

cases = 0
ours, theirs = [0] * 10, [0] * 10
for data in segments:
    size = len(data)
    for level in (1, 6, 9):
        for strategy in (zlib.Z_DEFAULT_STRATEGY, zlib.Z_HUFFMAN_ONLY, zlib.Z_FIXED):
            packed = zlib_deflate(data, level, strategy)
            assert inflate(packed, size) == (0, data), "a stream from zlib"
            assert size == 0 or inflate(packed, size - 1)[0] != 0, "more output than room"
            assert inflate(packed[:-1], size)[0] != 0, "a stream that is cut off"
            cases += 3
    for level in range(10):
        rc, packed = deflate(data, 0x10300, level)
        assert rc == 0 and zlib_inflate(packed, size) == data, "zlib reads our stream"
        assert inflate(packed, size) == (0, data), "we read our stream"
        assert deflate(data, len(packed), level) == (0, packed), "an output buffer of the exact size"
        assert deflate(data, len(packed) - 1, level)[0] == -1, "an output buffer that is too small"
        ours[level] += len(packed)
        theirs[level] += len(zlib_deflate(data, level))
        cases += 4
for level in range(1, 10):
    assert ours[level] <= theirs[level] * 1.03, "level %d: %d bytes, zlib %d" % (level, ours[level], theirs[level])

refused = 0
for _ in range(20000):
    data = rng.choice(segments[11:])[:rng.randrange(1, 3000)]
    packed = bytearray(zlib_deflate(data, rng.choice((1, 6, 9)), rng.choice((0, 0, zlib.Z_FIXED))))
    for _ in range(rng.randrange(1, 4)):
        # half of the time in the first bytes, which describe the codes
        packed[rng.randrange(min(len(packed), rng.choice((8, len(packed)))))] ^= 1 << rng.randrange(8)
    want = zlib_inflate(bytes(packed), 4000)
    rc, out = inflate(bytes(packed), 4000)
    assert (rc == 0) == (want is not None), "another verdict than zlib on damaged data"
    assert rc != 0 or out == want, "other data than zlib"
    refused += rc != 0
assert 2000 < refused < 19000, "the damage does not test both verdicts"
print("%d round trips and limits; %d of 20000 damaged streams refused, as by zlib" % (cases, refused))
