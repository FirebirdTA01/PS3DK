"""Make source/streams.h: the LZMA and LZO1X streams that edge-lz-queue unpacks.
Needs liblzo2.  usage: python3 make_streams.py > source/streams.h"""
import ctypes
import ctypes.util
import lzma

WORDS = ["cell ", "spurs ", "task ", "queue ", "segment ",
         "effective ", "address ", "local ", "store ", "\n"]


def text(size):
    """The same text as text() in main.cpp."""
    seed, out = 12345, ""
    while len(out) < size:
        seed = (seed * 1103515245 + 12345) & 0xffffffff
        out += WORDS[(seed >> 8) % 10]
    return out[:size].encode()


def array(name, data):
    print("const uint8_t %s[] = {" % name)
    for k in range(0, len(data), 16):
        print("    " + " ".join("0x%02x," % b for b in data[k:k + 16]))
    print("};")


def filters(which):
    return [{"id": which, "preset": 9, "lc": 3, "lp": 0, "pb": 2, "dict_size": 1 << 16}]


data = text(16384)
lzo, packed, size = ctypes.CDLL(ctypes.util.find_library("lzo2")), ctypes.create_string_buffer(20000), ctypes.c_size_t()
assert lzo.lzo1x_1_compress(data, ctypes.c_size_t(len(data)), packed, ctypes.byref(size),
                            ctypes.create_string_buffer(131072)) == 0
chunk = lzma.compress(data, lzma.FORMAT_RAW, filters=filters(lzma.FILTER_LZMA2))
print("/* 16 KB of text() as made by other programs; see make_streams.py.  */")
array("kLzmaMarked", lzma.compress(data[:400], lzma.FORMAT_RAW, filters=filters(lzma.FILTER_LZMA1)))
print("/* The content of an LZMA2 chunk: no end marker.  */")
array("kLzma", chunk[6:7 + (chunk[3] << 8 | chunk[4])])
array("kLzo", packed.raw[:size.value])
