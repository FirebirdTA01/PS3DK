"""Run by edgelz-codec-test.sh: compare the codecs of libedgelzma and libedgelzo
with liblzma (Python's lzma module) and with liblzo2, if it is installed.

usage: edgelz-codec-test.py CODEC.so FILE...   (the files are more test data)
"""
import ctypes
import ctypes.util
import lzma
import random
import re
import sys

SEGMENT = 65536
LZO_ROOM = SEGMENT + SEGMENT // 16 + 64 + 3
GUARD = b"\xa5" * 64
codec = ctypes.CDLL(sys.argv[1])
codec.ps3dk_lzo1x_encode.restype = ctypes.c_uint32
rng = random.Random(5)

name = ctypes.util.find_library("lzo2")
lzo = ctypes.CDLL(name) if name else None


def buffer(capacity):
    return ctypes.create_string_buffer(GUARD[:1] * (capacity + len(GUARD)), capacity + len(GUARD))


def decode(function, data, capacity, *more):
    """Run one of our decoders; guard bytes follow the output."""
    out, written = buffer(capacity), ctypes.c_uint32()
    rc = function(out, ctypes.c_uint32(capacity), data, ctypes.c_uint32(len(data)), *more,
                  ctypes.byref(written))
    assert out.raw[capacity:] == GUARD, "written past the end of the output"
    return rc, out.raw[:written.value] if rc == 0 else None


def unlzma(data, capacity, properties):
    return decode(codec.ps3dk_lzma_decode, data, capacity, ctypes.c_uint32(properties))


def unlzo(data, capacity):
    return decode(codec.ps3dk_lzo1x_decode, data, capacity)


def lzo_pack(data, capacity):
    out = buffer(capacity)
    n = codec.ps3dk_lzo1x_encode(out, ctypes.c_uint32(capacity), data, ctypes.c_uint32(len(data)))
    assert out.raw[capacity:] == GUARD, "written past the end of the output"
    return out.raw[:n]


def liblzo_pack(data):
    out, size = ctypes.create_string_buffer(LZO_ROOM), ctypes.c_size_t()
    work = ctypes.create_string_buffer(16384 * 8)
    assert lzo.lzo1x_1_compress(data, ctypes.c_size_t(len(data)), out, ctypes.byref(size), work) == 0
    return out.raw[:size.value]


def liblzo_unpack(data, capacity):
    out, size = ctypes.create_string_buffer(capacity + 1), ctypes.c_size_t(capacity)
    rc = lzo.lzo1x_decompress_safe(data, ctypes.c_size_t(len(data)), out, ctypes.byref(size), None)
    return out.raw[:size.value] if rc == 0 else None


def long_marker(packed, want):
    """Whether an end marker that is longer than 3 is all that we refuse:
    liblzo2 takes any length, other decoders want 3, as we do.  With the usual
    marker in its place we must read the same data."""
    form = re.compile(rb"(?:[\x12-\x17]|\x10\0*[^\0])[\0-\3]\0\Z", re.DOTALL)
    return any(form.match(packed, start) and unlzo(packed[:start] + b"\x11\0\0", len(want)) == (0, want)
               for start in range(len(packed)))


def lzma_filters(which, lc, lp, pb):
    return [{"id": which, "preset": 6, "lc": lc, "lp": lp, "pb": pb, "dict_size": 1 << 16}]


def lzma_pack(data, lc, lp, pb):
    """A raw stream with the end marker."""
    return lzma.compress(data, lzma.FORMAT_RAW, filters=lzma_filters(lzma.FILTER_LZMA1, lc, lp, pb))


def lzma_pack_unmarked(data, lc, lp, pb):
    """A raw stream without end marker: the content of an LZMA2 chunk, or None
    if the data was stored or takes more than one chunk."""
    d = lzma.compress(data, lzma.FORMAT_RAW, filters=lzma_filters(lzma.FILTER_LZMA2, lc, lp, pb))
    if not d or d[0] < 0xe0:
        return None
    size, packed = ((d[0] & 31) << 16 | d[1] << 8 | d[2]) + 1, (d[3] << 8 | d[4]) + 1
    return d[6:6 + packed] if size == len(data) and d[6 + packed] == 0 else None


def liblzma_unpack(data, capacity, lc, lp, pb):
    d = lzma.LZMADecompressor(lzma.FORMAT_RAW, filters=lzma_filters(lzma.FILTER_LZMA1, lc, lp, pb))
    try:
        out = d.decompress(data, capacity + 1)
    except lzma.LZMAError:
        return None
    return out if d.eof and not d.unused_data and len(out) <= capacity else None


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


def far_copies():
    """Copies from all over 64 KB, so that every form of a distance occurs."""
    out = bytearray(rng.randbytes(3000))
    while len(out) < SEGMENT:
        distance = min(len(out), rng.choice((2048, 2049, 16384, 16385, 32767, 32768, 49151, 49152, 60000)))
        for _ in range(rng.choice((4, 8, 9, 10, 33, 34, 300))):
            out.append(out[-distance])
        out += rng.randbytes(rng.choice((0, 1, 2, 3, 4, 17, 18, 19, 238, 239, 273, 274, 600)))
    return bytes(out[:SEGMENT])


segments = [b"", b"a", b"ab", b"abc", b"abcd", b"a" * 5, b"a" * 258, b"a" * 259, b"a" * SEGMENT,
            bytes(range(256)) * 256, rng.randbytes(SEGMENT), rng.randbytes(SEGMENT - 1)]
segments += [rng.randbytes(n) for n in (4, 5, 18, 19, 237, 238, 239, 240, 273, 274, 528, 529)]
segments += [far_copies() for _ in range(6)]
for name in sys.argv[2:]:
    with open(name, "rb") as f:
        content = f.read(16 * SEGMENT)
    segments += [content[k:k + SEGMENT] for k in range(0, len(content), SEGMENT)]
segments += [repetitive() for _ in range(200)]

settings = [(lc, lp, pb) for lc in range(5) for lp in range(5 - lc) for pb in range(5)]
cases = unmarked = undetected = ours = theirs = 0
for number, data in enumerate(segments):
    size = len(data)
    for lc, lp, pb in [(3, 0, 2)] + [settings[(number * 4 + k) % len(settings)] for k in range(4)]:
        properties = (pb * 5 + lp) * 9 + lc
        streams = [lzma_pack(data, lc, lp, pb)]
        bare = lzma_pack_unmarked(data, lc, lp, pb)
        if bare is not None:
            streams.append(bare)
            unmarked += 1
        for packed in streams:
            assert unlzma(packed, size, properties) == (0, data), "LZMA: a stream from liblzma"
            if size:
                # Without end marker a last symbol can cost no bits: then the
                # stream of the shorter data would be the same.
                rc, out = unlzma(packed, size - 1, properties)
                assert rc != 0 or (packed is bare and out == data[:-1]), "LZMA: more output than room"
                undetected += rc == 0
            assert unlzma(packed[:-1], size, properties)[0] != 0, "LZMA: a stream that is cut off"
            assert unlzma(packed + b"\0", size, properties)[0] != 0, "LZMA: bytes after the stream"
            cases += 4
    packed = lzo_pack(data, LZO_ROOM)
    assert packed and unlzo(packed, size) == (0, data), "LZO: we read our stream"
    assert size == 0 or unlzo(packed, size - 1)[0] != 0, "LZO: more output than room"
    assert unlzo(packed[:-1], size)[0] != 0, "LZO: a stream that is cut off"
    assert unlzo(packed + b"\0", size)[0] != 0, "LZO: bytes after the end marker"
    assert packed[-3:] == b"\x11\0\0", "LZO: the end marker"
    assert unlzo(packed[:-3] + b"\x12\0\0", size)[0] != 0, "LZO: an end marker of another length"
    assert lzo_pack(data, len(packed)) == packed, "LZO: an output buffer of the exact size"
    assert lzo_pack(data, len(packed) - 1) == b"", "LZO: an output buffer that is too small"
    cases += 7
    if lzo:
        assert liblzo_unpack(packed, size) == data, "LZO: liblzo2 reads our stream"
        other = liblzo_pack(data)
        assert unlzo(other, size) == (0, data), "LZO: a stream from liblzo2"
        ours += len(packed)
        theirs += len(other)
        cases += 2
assert unmarked > 200, "LZMA: too few streams without end marker"
assert undetected < unmarked // 20, "LZMA: %d of %d short outputs not seen" % (undetected, unmarked)
assert ours <= theirs * 1.05, "LZO: %d bytes, liblzo2 %d" % (ours, theirs)
for properties in (225, 255, 8 + 9 * 1, 4 * 9 + 1):
    assert unlzma(lzma_pack(b"abc", 3, 0, 2), 3, properties)[0] != 0, "LZMA: properties out of range"


def damaged(packed):
    packed = bytearray(packed)
    for _ in range(rng.randrange(1, 4)):
        packed[rng.randrange(min(len(packed), rng.choice((8, len(packed)))))] ^= 1 << rng.randrange(8)
    return bytes(packed)


def verdicts(what, pack, ours, reference, count, stricter=lambda packed, want: False):
    refused = 0
    for _ in range(count):
        data = rng.choice(segments[30:])[:rng.randrange(1, 3000)]
        packed = damaged(pack(data))
        rc, out = ours(packed, 4000)
        if reference:
            want = reference(packed, 4000)
            assert (rc == 0) == (want is not None) or (rc != 0 and stricter(packed, want)), \
                what + ": another verdict on damaged data"
            assert rc != 0 or out == want, what + ": other data"
        refused += rc != 0
    return refused


assert long_marker(b"\x12\x10\x12\0\0", b"\x10"), "LZO: a marker of length 4 after one literal"
assert not long_marker(b"\x12\x10\x11\0\0", b"\x10"), "LZO: the literal before the usual marker is not part of it"
n = 20000
bad_lzma = verdicts("LZMA", lambda d: lzma_pack(d, 3, 0, 2), lambda d, c: unlzma(d, c, 0x5d),
                    lambda d, c: liblzma_unpack(d, c, 3, 0, 2), n)
bad_lzo = verdicts("LZO", lambda d: lzo_pack(d, LZO_ROOM), unlzo, liblzo_unpack if lzo else None, n, long_marker)
assert bad_lzma > n // 10 and n // 10 < bad_lzo < n, "the damage does not test both verdicts"
print("%d round trips and limits; of %d damaged streams each %d (LZMA) and %d (LZO) refused%s"
      % (cases, n, bad_lzma, bad_lzo,
         "; LZO size %.3f of liblzo2" % (ours / theirs) if lzo else "; liblzo2 not installed"))
