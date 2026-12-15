"""Extended NV40 fragment-program evaluator for the differential generator.

Builds on tests/shader-compiler/fp_eval.py without modifying it:
  1. patch_fp_uniforms(blob, uniforms): patches FP inline constant blocks from
     the container's embedded-constant offset table so uniform / uniform-array /
     uniform-matrix FP shaders can be evaluated numerically.
  2. Thread-safe support for NV40 FP opcodes RSQ (0x1B), NRM (0x39), and
     DIVRSQ (0x3B) so normalize() and rsqrt() evaluate numerically on FP.
"""
import math
from pathlib import Path
import struct
import sys
import threading

_SHADER_TEST_DIR = Path(__file__).resolve().parent.parent
if str(_SHADER_TEST_DIR) not in sys.path:
    sys.path.insert(0, str(_SHADER_TEST_DIR))
import fp_eval  # noqa: E402
import fp_sources  # noqa: E402

RSQ = 0x1B
NRM = 0x39
DIVRSQ = 0x3B

_EXT_LOCK = threading.Lock()
EXT_ARITY = dict(fp_sources.ARITY)
EXT_ARITY[RSQ] = 1
EXT_ARITY[NRM] = 1
EXT_ARITY[DIVRSQ] = 2
EXT_MODELLED = set(fp_eval.MODELLED) | {RSQ, NRM, DIVRSQ}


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


def _ext_op(opc, a, b, c):
    f32 = fp_eval.f32
    if opc == RSQ:
        x = a[0]
        r = math.inf if x == 0.0 else (math.nan if (math.isnan(x) or x < 0.0) else f32(1.0 / math.sqrt(x)))
        return [r, r, r, r]
    if opc == DIVRSQ:
        x = b[0]
        if math.isnan(x) or x < 0.0:
            return [math.nan] * 4
        if x == 0.0:
            return [math.copysign(math.inf, v) if v != 0.0 else math.nan for v in a]
        inv = 1.0 / math.sqrt(x)
        return [f32(v * inv) for v in a]
    if opc == NRM:
        d = f32(a[0] * a[0] + a[1] * a[1] + a[2] * a[2])
        if math.isnan(d) or d <= 0.0:
            return [math.nan] * 4
        inv = 1.0 / math.sqrt(d)
        return [f32(a[0] * inv), f32(a[1] * inv), f32(a[2] * inv), a[3]]
    return fp_eval._op(opc, a, b, c)


def evaluate_fp(blob, inputs, uniforms=None, zero_temps=True):
    if uniforms:
        blob = patch_fp_uniforms(blob, uniforms)
    try:
        return fp_eval.evaluate(blob, inputs, zero_temps=zero_temps)
    except fp_eval.Unmodelled as exc:
        if str(exc) not in ("opcode 0x1b", "opcode 0x39", "opcode 0x3b"):
            raise

    with _EXT_LOCK:
        old_arity = dict(fp_sources.ARITY)
        old_modelled = set(fp_eval.MODELLED)
        try:
            fp_sources.ARITY.update(EXT_ARITY)
            program_off = struct.unpack_from(">I", blob, 20)[0]
            h0 = bool(blob[program_off + 19])
            code = list(fp_sources.instructions(fp_sources.ucode_words(blob)))
            if any(((w[0] >> 24) & 0x3F) in (0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27) for w, _ in code):
                orig_op = fp_eval._op
                fp_eval.MODELLED.update({RSQ, NRM, DIVRSQ})
                fp_eval._op = lambda opc, a, b, c: _ext_op(opc, a, b, c) if opc in (RSQ, NRM, DIVRSQ) else orig_op(opc, a, b, c)
                try:
                    return fp_eval.evaluate(blob, inputs, zero_temps=zero_temps)
                finally:
                    fp_eval._op = orig_op
                    fp_eval.MODELLED.clear()
                    fp_eval.MODELLED.update(old_modelled)

            regs = fp_eval._Regs(zero_temps=zero_temps)
            cc = [None] * 4
            ended = False
            for w, const in code:
                opc = (w[0] >> 24) & 0x3F
                if opc not in EXT_MODELLED:
                    raise fp_eval.Unmodelled("opcode %#x" % opc)
                if opc not in (fp_eval.FENCBR, fp_eval.FENCTR):
                    cond = (w[1] >> 18) & 7
                    ccswz = [(w[1] >> (21 + 2 * i)) & 3 for i in range(4)]
                    cc_write = (w[0] >> 8) & 1
                    prec = (w[0] >> 22) & 3
                    if prec == 3:
                        raise fp_eval.Unmodelled("precision 3")
                    _scale = {0: 1.0, 1: 2.0, 2: 4.0, 3: 8.0, 5: 0.5, 6: 0.25, 7: 0.125}.get((w[2] >> 28) & 7)
                    if _scale is None:
                        raise fp_eval.Unmodelled("output scale")
                    n = EXT_ARITY.get(opc, 0)
                    out_none = (w[0] >> 30) & 1
                    mask = (w[0] >> 9) & 0xF
                    if out_none and not cc_write:
                        lanes = []
                    elif opc in (fp_eval.DP2, fp_eval.DP3, fp_eval.DP4):
                        lanes = list(range({fp_eval.DP2: 2, fp_eval.DP3: 3, fp_eval.DP4: 4}[opc]))
                    elif opc == NRM:
                        lanes = [0, 1, 2]
                    else:
                        lanes = [i for i in range(4) if mask & (1 << i)]
                    read_lanes = {
                        1: [0] if opc in (fp_eval.RCP, RSQ) else ([0, 1, 2] if opc == NRM else lanes),
                        2: [0] if opc in (fp_eval.DIV, DIVRSQ) else lanes,
                        3: lanes,
                    }
                    srcs = [fp_eval._read(w, slot, regs, inputs, const, read_lanes[slot]) for slot in range(1, n + 1)]
                    while len(srcs) < 3:
                        srcs.append([0.0] * 4)
                    res = _ext_op(opc, *srcs)
                    if _scale != 1.0:
                        res = [fp_eval.f32(x * _scale) for x in res]
                    if (w[0] >> 31) & 1:
                        res = [min(1.0, max(0.0, x)) for x in res]
                    half = (w[0] >> 7) & 1
                    if half or prec == 1:
                        res = [fp_eval.f16(x) for x in res]
                    commit = mask
                    if cond != 7:
                        commit = 0
                        for i in range(4):
                            if mask & (1 << i):
                                v = cc[ccswz[i]]
                                if v is None:
                                    raise fp_eval.Unmodelled("CC unwritten")
                                if fp_eval._CC_TEST[cond](v):
                                    commit |= 1 << i
                    if cc_write:
                        for i in range(4):
                            if commit & (1 << i):
                                cc[i] = res[i]
                    if not out_none and commit:
                        dst = (w[0] >> 1) & 0x3F
                        regs.write(("H" if half else "R", dst), commit, res)
                if w[0] & 1:
                    ended = True
                    break
            if not ended:
                raise fp_eval.Unmodelled("no END flag")
            return regs.read(("H" if h0 else "R", 0), (0, 1, 2, 3))
        finally:
            fp_sources.ARITY.clear()
            fp_sources.ARITY.update(old_arity)
