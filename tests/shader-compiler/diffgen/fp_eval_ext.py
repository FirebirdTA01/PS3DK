"""Extended NV40 fragment-program evaluator for the differential generator.

Builds on tests/shader-compiler/fp_eval.py, which walks the program:
  1. patch_fp_uniforms(blob, uniforms): patches FP inline constant blocks from
     the container's embedded-constant offset table so uniform / uniform-array /
     uniform-matrix FP shaders can be evaluated numerically.
  2. Support for NV40 FP opcodes RSQ (0x1B), NRM (0x39), and
     DIVRSQ (0x3B) so normalize() and rsqrt() evaluate numerically on FP.
"""
import math
from pathlib import Path
import struct
import sys

_SHADER_TEST_DIR = Path(__file__).resolve().parent.parent
if str(_SHADER_TEST_DIR) not in sys.path:
    sys.path.insert(0, str(_SHADER_TEST_DIR))
import fp_eval  # noqa: E402

RSQ = 0x1B
NRM = 0x39
DIVRSQ = 0x3B

def _swap_f32_words(vals4):
    out = bytearray(16)
    for i, v in enumerate(vals4):
        w = struct.unpack(">I", struct.pack(">f", float(v)))[0]
        sw = ((w & 0xFFFF) << 16) | ((w >> 16) & 0xFFFF)
        struct.pack_into(">I", out, 4 * i, sw)
    return bytes(out)


def patch_fp_uniforms(blob, uniforms):
    if not uniforms:
        return blob
    buf = bytearray(blob)
    u32 = lambda off: struct.unpack_from(">I", buf, off)[0]
    cnt, tbl, uoff = u32(12), u32(16), u32(28)
    for i in range(cnt):
        base = tbl + 48 * i
        _, _, _, _, name_off, _, emb_off, _, _, _, _ = struct.unpack_from(">11I", buf, base)
        if not emb_off or not name_off:
            continue
        name = buf[name_off:buf.index(0, name_off)].decode()
        if name not in uniforms:
            continue
        val = uniforms[name]
        v4 = [float(val), 0.0, 0.0, 0.0] if isinstance(val, (int, float)) else (list(val) + [0.0] * 4)[:4]
        packed = _swap_f32_words(v4)
        ecnt = u32(emb_off)
        for j in range(ecnt):
            rel = u32(emb_off + 4 + 4 * j)
            pos = uoff + rel
            if pos + 16 <= len(buf):
                buf[pos:pos + 16] = packed
    return bytes(buf)


def _rsq(a):
    x = a[0]
    r = math.inf if x == 0.0 else (math.nan if (math.isnan(x) or x < 0.0) else fp_eval.f32(1.0 / math.sqrt(x)))
    return [r] * 4


def _divrsq(a, b):
    x = b[0]
    if math.isnan(x) or x < 0.0:
        return [math.nan] * 4
    if x == 0.0:
        return [math.copysign(math.inf, v) if v != 0.0 else math.nan for v in a]
    inv = 1.0 / math.sqrt(x)
    return [fp_eval.f32(v * inv) for v in a]


def _nrm(a):
    d = fp_eval.f32(a[0] * a[0] + a[1] * a[1] + a[2] * a[2])
    if math.isnan(d) or d <= 0.0:
        return [math.nan] * 4
    inv = 1.0 / math.sqrt(d)
    return [fp_eval.f32(a[0] * inv), fp_eval.f32(a[1] * inv), fp_eval.f32(a[2] * inv), a[3]]


# opcode: (lanes each operand is read in, arithmetic)
EXTRA_OPS = {
    RSQ: (lambda lanes: [[0]], _rsq),
    DIVRSQ: (lambda lanes: [lanes, [0]], _divrsq),
    NRM: (lambda lanes: [sorted({0, 1, 2} | set(lanes))], _nrm),
}


def evaluate_fp(blob, inputs, uniforms=None, zero_temps=True, color=0):
    if uniforms:
        blob = patch_fp_uniforms(blob, uniforms)
    return fp_eval.evaluate(blob, inputs, zero_temps=zero_temps, color=color, extra_ops=EXTRA_OPS)
