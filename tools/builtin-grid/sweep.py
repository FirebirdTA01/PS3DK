#!/usr/bin/env python3
"""Mixed-width and mixed-type built-in overload grid comparing two rsx-cg-compiler builds.

Compares --old against --new across built-in functions with mixed argument widths
(1..4) and scalar types (float, half, fixed, int, plus bool for any/all) on both
fragment (sce_fp_rsx) and vertex (sce_vp_rsx) profiles, using only the two builds
under test.

Each call is wrapped in pack4(float/float2/float3/float4) with sentinel lanes
(11.0, 22.0, 33.0) so:
  - scalar and vector return types all compile cleanly without scalar-colour quirks;
  - an overload change that alters the return width shows up immediately as a
    changed value in the sentinel lanes.
"""
import argparse
import concurrent.futures
import json
import math
import os
import pathlib
import re
import struct
import subprocess
import sys
import tempfile
import threading
import time
from collections import Counter

if os.name == "nt":
    import ctypes
    from ctypes import wintypes as _wintypes

    _K32 = ctypes.WinDLL("kernel32", use_last_error=True)
    _K32.CreateNamedPipeW.restype = _wintypes.HANDLE
    _K32.CreateNamedPipeW.argtypes = [
        _wintypes.LPCWSTR, _wintypes.DWORD, _wintypes.DWORD, _wintypes.DWORD,
        _wintypes.DWORD, _wintypes.DWORD, _wintypes.DWORD, ctypes.c_void_p,
    ]
    _K32.ConnectNamedPipe.restype = _wintypes.BOOL
    _K32.ConnectNamedPipe.argtypes = [_wintypes.HANDLE, ctypes.c_void_p]
    _K32.ReadFile.restype = _wintypes.BOOL
    _K32.ReadFile.argtypes = [
        _wintypes.HANDLE, ctypes.c_void_p, _wintypes.DWORD,
        ctypes.POINTER(_wintypes.DWORD), ctypes.c_void_p,
    ]
    _K32.DisconnectNamedPipe.restype = _wintypes.BOOL
    _K32.DisconnectNamedPipe.argtypes = [_wintypes.HANDLE]
    _K32.CloseHandle.restype = _wintypes.BOOL
    _K32.CloseHandle.argtypes = [_wintypes.HANDLE]

    _PIPE_SEQ = [0]
    _PIPE_LOCK = threading.Lock()
    _INVALID_HANDLE_VALUE = _wintypes.HANDLE(-1).value
    _PIPE_ACCESS_DUPLEX = 3
    _PIPE_TYPE_BYTE = 0
    _ERROR_PIPE_CONNECTED = 535

REPO_ROOT = pathlib.Path(__file__).resolve().parents[2]
SHADER_TESTS = REPO_ROOT / "tests" / "shader-compiler"
sys.path.insert(0, str(SHADER_TESTS))
import fp_eval  # noqa: E402
import fp_sources  # noqa: E402

# ---------------------------------------------------------------------------
# Extended FP & VP evaluators (self-contained on top of tests/shader-compiler)
# ---------------------------------------------------------------------------
DST, RSQ, EX2, LG2, LIT, COS, SIN, DP2A, NRM, DIVRSQ, LITEX2 = (
    0x07, 0x1B, 0x1C, 0x1D, 0x1E, 0x22, 0x23, 0x2E, 0x39, 0x3B, 0x3C
)
EXT_ARITY = dict(fp_sources.ARITY)
EXT_ARITY.update({
    DST: 2, RSQ: 1, EX2: 1, LG2: 1, LIT: 1, COS: 1, SIN: 1,
    DP2A: 3, NRM: 1, DIVRSQ: 2, LITEX2: 1,
})
EXT_MODELLED = set(fp_eval.MODELLED) | {
    DST, RSQ, EX2, LG2, LIT, COS, SIN, DP2A, NRM, DIVRSQ, LITEX2,
}


def fx12(x):
    if math.isnan(x):
        return x
    x = max(-2.0, min(2.0 - 1.0 / 1024.0, x))
    return round(x * 1024.0) / 1024.0


class _ExtRegs:
    def __init__(self):
        self.vals = {}

    def read(self, key, lanes):
        return self.vals.get(key, [0.0, 0.0, 0.0, 0.0])

    def write(self, key, mask, res):
        cur = list(self.vals.get(key, [0.0, 0.0, 0.0, 0.0]))
        for i in range(4):
            if mask & (1 << i):
                cur[i] = res[i]
        self.vals[key] = cur


def eval_fp_ext(blob, inputs):
    f32 = fp_eval.f32
    f16 = fp_eval.f16
    regs = _ExtRegs()
    cc = [None, None, None, None]
    prog = []
    slot = 0
    for w, const in fp_sources.instructions(fp_sources.ucode_words(blob)):
        prog.append((w, const, slot))
        slot += 2 if const is not None else 1
    at_slot = {s: i for i, (_, _, s) in enumerate(prog)}
    pc, loops, steps = 0, [], 0
    ended = False

    def close():
        nonlocal pc
        while loops and pc == loops[-1][1]:
            if loops[-1][2] > 0:
                loops[-1][2] -= 1
                pc = loops[-1][0]
                return
            loops.pop()

    while pc < len(prog):
        steps += 1
        if steps > 100000:
            raise fp_eval.Unmodelled("step budget")
        w, const, _ = prog[pc]
        if (w[2] >> 31) & 1:
            bop = (w[0] >> 24) & 0x3F
            if bop == 0x03:
                count = (w[2] >> 2) & 0xFF
                target = w[3] & 0x7FFFFFFF
                end = at_slot[target // 4]
                if count == 0:
                    pc = end
                else:
                    loops.append([pc + 1, end, count - 1])
                    pc += 1
            elif bop == 0x00:
                cond = (w[1] >> 18) & 7
                swz = [(w[1] >> (21 + 2 * i)) & 3 for i in range(4)]
                v = cc[swz[0]]
                if cond == 7 or (cond != 0 and v is not None and fp_eval._CC_TEST[cond](v)):
                    pc = loops.pop()[1]
                else:
                    pc += 1
            else:
                raise fp_eval.Unmodelled(f"branch {bop:#x}")
            close()
            continue

        opc = (w[0] >> 24) & 0x3F
        if opc not in EXT_MODELLED:
            raise fp_eval.Unmodelled(f"opcode {opc:#x}")
        if opc not in (fp_eval.FENCBR, fp_eval.FENCTR):
            cond = (w[1] >> 18) & 7
            ccswz = [(w[1] >> (21 + 2 * i)) & 3 for i in range(4)]
            cc_write = (w[0] >> 8) & 1
            prec = (w[0] >> 22) & 3
            scale = {0: 1.0, 1: 2.0, 2: 4.0, 3: 8.0, 5: 0.5, 6: 0.25, 7: 0.125}.get((w[2] >> 28) & 7)
            if scale is None:
                raise fp_eval.Unmodelled("scale")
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
            rl1 = (
                [0] if opc in (fp_eval.RCP, RSQ, EX2, LG2, SIN, COS)
                else ([0, 1, 2] if opc == NRM
                      else ([0, 1, 3] if opc in (LIT, LITEX2)
                            else ([1, 2] if opc == DST
                                  else ([0, 1] if opc == DP2A else lanes))))
            )
            rl2 = (
                [0] if opc in (fp_eval.DIV, DIVRSQ)
                else ([1, 3] if opc == DST else ([0, 1] if opc == DP2A else lanes))
            )
            rl3 = [0] if opc == DP2A else lanes
            rls = {1: rl1, 2: rl2, 3: rl3}
            srcs = [fp_eval._read(w, s, regs, inputs, const, rls[s]) for s in range(1, n + 1)]
            while len(srcs) < 3:
                srcs.append([0.0] * 4)
            a, b, c = srcs
            if opc == RSQ:
                x = a[0]
                r = math.inf if x == 0.0 else (math.nan if (math.isnan(x) or x < 0.0) else f32(1.0 / math.sqrt(x)))
                res = [r, r, r, r]
            elif opc == DIVRSQ:
                x = b[0]
                inv = 1.0 / math.sqrt(x) if x > 0.0 else math.nan
                res = [f32(v * inv) for v in a]
            elif opc == NRM:
                d = f32(a[0] * a[0] + a[1] * a[1] + a[2] * a[2])
                inv = 1.0 / math.sqrt(d) if d > 0.0 else math.nan
                res = [f32(a[0] * inv), f32(a[1] * inv), f32(a[2] * inv), a[3]]
            elif opc == EX2:
                r = f32(2.0 ** a[0]) if a[0] < 128.0 else math.inf
                res = [r, r, r, r]
            elif opc == LG2:
                r = f32(math.log2(a[0])) if a[0] > 0.0 else (-math.inf if a[0] == 0.0 else math.nan)
                res = [r, r, r, r]
            elif opc == SIN:
                r = f32(math.sin(a[0]))
                res = [r, r, r, r]
            elif opc == COS:
                r = f32(math.cos(a[0]))
                res = [r, r, r, r]
            elif opc == LIT:
                ndotl, ndoth, pw = max(0.0, a[0]), max(0.0, a[1]), min(128.0, max(-128.0, a[3]))
                res = [1.0, f32(ndotl), (f32(ndoth ** pw) if a[0] > 0.0 else 0.0), 1.0]
            elif opc == LITEX2:
                ndotl, pw = max(0.0, a[0]), min(128.0, max(-128.0, a[3]))
                res = [1.0, f32(ndotl), (f32(2.0 ** (a[1] * pw)) if a[0] > 0.0 else 0.0), 1.0]
            elif opc == DST:
                res = [1.0, f32(a[1] * b[1]), f32(a[2]), f32(b[3])]
            elif opc == DP2A:
                s = f32(a[0] * b[0] + a[1] * b[1] + c[0])
                res = [s, s, s, s]
            else:
                res = fp_eval._op(opc, a, b, c)

            if scale != 1.0:
                res = [f32(x * scale) for x in res]
            if prec == 3:
                res = [min(1.0, max(-1.0, x)) for x in res]
            if (w[0] >> 31) & 1:
                res = [min(1.0, max(0.0, x)) for x in res]
            half = (w[0] >> 7) & 1
            if half or prec == 1:
                res = [f16(x) for x in res]
            elif prec == 2:
                res = [fx12(x) for x in res]
            commit = mask
            if cond != 7:
                commit = 0
                for i in range(4):
                    if mask & (1 << i):
                        v = cc[ccswz[i]]
                        if v is not None and fp_eval._CC_TEST[cond](v):
                            commit |= 1 << i
            if cc_write:
                for i in range(4):
                    if commit & (1 << i):
                        cc[i] = res[i]
            if not out_none:
                regs.write(("H" if half else "R", (w[0] >> 1) & 0x3F), commit, res)
        if w[0] & 1:
            ended = True
            break
        pc += 1
        close()
    if not ended:
        raise fp_eval.Unmodelled("no END")
    prog_off = struct.unpack_from(">8I", blob, 0)[5]
    key = ("H", 0) if blob[prog_off + 19] else ("R", 0)
    return regs.read(key, [0, 1, 2, 3])


def eval_vp_ext(blob, inps):
    f32 = fp_eval.f32
    hdr = struct.unpack_from(">8I", blob, 0)
    nparam, poff = hdr[3], hdr[4]
    ucode_sz, ucode_off = hdr[6], hdr[7]
    count = ucode_sz // 16
    consts = {}
    for i in range(nparam):
        p0 = poff + i * 48
        _pt, _res, var, ridx, _no, defo, _eco, _so, _dir, _pno, _isr, _issh = struct.unpack_from(">12I", blob, p0)
        if defo and var in (4102, 4103, 3258):
            consts[ridx] = list(struct.unpack_from(">4f", blob, defo))
    regs = {i: [0.0, 0.0, 0.0, 0.0] for i in range(48)}
    outs = {}
    cc = [0.0, 0.0, 0.0, 0.0]
    addr = [0, 0, 0, 0]
    SAT, COND_TEST, COND_UPDATE, INDEX_CONST = 1 << 24, 1 << 13, 1 << 14, 1 << 2

    def read_src(w, slot_i):
        if slot_i == 0:
            raw = ((w[1] & 0xFF) << 9) | (w[2] >> 23)
        elif slot_i == 1:
            raw = (w[2] >> 6) & 0x1FFFF
        else:
            raw = ((w[2] & 0x3F) << 11) | (w[3] >> 21)
        kind = raw & 3
        neg = (raw >> 16) & 1
        abs_bit = (w[0] >> (21 + slot_i)) & 1
        swz = [(raw >> (14 - 2 * k)) & 3 for k in range(4)]
        if kind == 1:
            reg = (raw >> 2) & 0x3F
            base = regs.get(reg, [0.0] * 4)
        elif kind == 2:
            inp_idx = (w[1] >> 8) & 0xF
            base = inps.get(inp_idx, [0.0] * 4)
        elif kind == 3:
            cidx = (w[1] >> 12) & 0x1FF
            if w[3] & INDEX_CONST:
                alane = (w[0] >> 2) & 3
                cidx += addr[alane]
            base = consts.get(cidx, [0.0] * 4)
        else:
            base = [0.0] * 4
        v = [base[k] for k in swz]
        if abs_bit:
            v = [abs(x) for x in v]
        if neg:
            v = [-x for x in v]
        return v

    pc, steps = 0, 0
    while pc < count:
        steps += 1
        if steps > 10000:
            raise AssertionError("VP step limit")
        w = struct.unpack_from(">4I", blob, ucode_off + 16 * pc)
        pc += 1
        sat = bool(w[0] & SAT)
        vop, sop = (w[1] >> 22) & 31, (w[1] >> 27) & 31
        enabled = [True, True, True, True]
        if w[0] & COND_TEST:
            cmode = (w[0] >> 10) & 7
            cswz = [(w[0] >> (4 + 2 * (3 - k))) & 3 for k in range(4)]
            for k in range(4):
                cv = cc[cswz[k]]
                enabled[k] = (cmode == 7) or (cmode != 0 and fp_eval._CC_TEST[cmode](cv))
        if sop == 9:
            cmode = (w[0] >> 10) & 7
            cswz = [(w[0] >> (4 + 2 * (3 - k))) & 3 for k in range(4)]
            if cmode == 7 or (cmode != 0 and fp_eval._CC_TEST[cmode](cc[cswz[0]])):
                pc = ((w[2] & 63) << 3) | (w[3] >> 29)
            continue
        writes = []
        if vop:
            s0 = read_src(w, 0)
            s1 = read_src(w, 1) if vop not in (1, 3, 13, 14, 15, 17, 21, 22) else [0.0] * 4
            s2 = read_src(w, 2) if vop in (3, 4) else [0.0] * 4
            if vop == 1: vr = s0
            elif vop == 2: vr = [f32(a * b) for a, b in zip(s0, s1)]
            elif vop == 3: vr = [f32(a + c) for a, c in zip(s0, s2)]
            elif vop == 4: vr = [f32(a * b + c) for a, b, c in zip(s0, s1, s2)]
            elif vop == 5: d = f32(sum(s0[k] * s1[k] for k in range(3))); vr = [d] * 4
            elif vop == 6: d = f32(sum(s0[k] * s1[k] for k in range(3)) + s1[3]); vr = [d] * 4
            elif vop == 7: d = f32(sum(s0[k] * s1[k] for k in range(4))); vr = [d] * 4
            elif vop == 8: vr = [1.0, f32(s0[1] * s1[1]), s0[2], s1[3]]
            elif vop == 9: vr = [min(a, b) for a, b in zip(s0, s1)]
            elif vop == 10: vr = [max(a, b) for a, b in zip(s0, s1)]
            elif vop == 11: vr = [1.0 if a < b else 0.0 for a, b in zip(s0, s1)]
            elif vop == 12: vr = [1.0 if a >= b else 0.0 for a, b in zip(s0, s1)]
            elif vop == 13:
                vm = (w[3] >> 13) & 15
                for k in range(4):
                    if (vm & (8 >> k)) and enabled[k]:
                        addr[k] = int(math.floor(s0[k]))
                vr = None
            elif vop == 14: vr = [f32(x - math.floor(x)) for x in s0]
            elif vop == 15: vr = [f32(math.floor(x)) for x in s0]
            elif vop == 16: vr = [1.0 if a == b else 0.0 for a, b in zip(s0, s1)]
            elif vop == 17: vr = [0.0] * 4
            elif vop == 18: vr = [1.0 if a > b else 0.0 for a, b in zip(s0, s1)]
            elif vop == 19: vr = [1.0 if a <= b else 0.0 for a, b in zip(s0, s1)]
            elif vop == 20: vr = [1.0 if a != b else 0.0 for a, b in zip(s0, s1)]
            elif vop == 21: vr = [1.0] * 4
            elif vop == 22: vr = [1.0 if x > 0 else (-1.0 if x < 0 else 0.0) for x in s0]
            else: raise AssertionError(f"vop {vop}")
            if vr is not None:
                if sat:
                    vr = [min(1.0, max(0.0, x)) for x in vr]
                vm = (w[3] >> 13) & 15
                lanes = [k for k in range(4) if (vm & (8 >> k)) and enabled[k]]
                out = bool(w[0] & (1 << 30))
                dst = (w[3] >> 2) & 31 if out else (w[0] >> 15) & 63
                if w[0] & COND_UPDATE:
                    for k in lanes:
                        cc[k] = vr[k]
                writes.append((out, dst, lanes, vr))
        if sop:
            s2 = read_src(w, 2)
            x = s2[0]
            if sop == 1: sr = [x] * 4
            elif sop == 2: sr = [f32(1.0 / x) if x != 0 else math.copysign(math.inf, x)] * 4
            elif sop == 4: sr = [f32(1.0 / math.sqrt(abs(x))) if x != 0 else math.inf] * 4
            elif sop == 7:
                ndotl, ndoth, pw = max(0.0, s2[0]), max(0.0, s2[1]), min(128.0, max(-128.0, s2[3]))
                sr = [1.0, f32(ndotl), (f32(ndoth ** pw) if s2[0] > 0.0 else 0.0), 1.0]
            elif sop == 13: sr = [f32(math.log2(abs(x))) if x != 0 else -math.inf] * 4
            elif sop == 14: sr = [f32(2.0 ** x)] * 4
            elif sop == 15: sr = [f32(math.sin(x))] * 4
            elif sop == 16: sr = [f32(math.cos(x))] * 4
            else: raise AssertionError(f"sop {sop}")
            if sat:
                sr = [min(1.0, max(0.0, v)) for v in sr]
            sm = (w[3] >> 17) & 15
            lanes = [k for k in range(4) if (sm & (8 >> k)) and enabled[k]]
            out = bool(w[3] & (1 << 12))
            dst = (w[3] >> 2) & 31 if out else (w[3] >> 7) & 31
            writes.append((out, dst, lanes, sr))
        for out, dst, lanes, vals in writes:
            if out:
                cur = outs.setdefault(dst, [0.0] * 4)
                for k in lanes:
                    cur[k] = vals[k]
            elif dst != 63:
                cur = regs.setdefault(dst, [0.0] * 4)
                for k in lanes:
                    cur[k] = vals[k]
        if w[3] & 1:
            break
    return outs.get(0, [0.0, 0.0, 0.0, 0.0])


# ---------------------------------------------------------------------------
# Grid construction
# ---------------------------------------------------------------------------
TYPES = ("float", "half", "fixed", "int")
WIDTHS = (1, 2, 3, 4)

UNARY = [
    "sin", "cos", "tan", "asin", "acos", "atan", "radians", "degrees",
    "exp", "exp2", "log", "log2", "log10", "sqrt", "rsqrt",
    "abs", "sign", "floor", "ceil", "frac", "fract", "round", "trunc", "saturate",
    "ddx", "ddy", "fwidth",
    "pack_2half", "pack_2ushort", "pack_4ubyte", "pack_4byte",
    "unpack_2half", "unpack_2ushort", "unpack_4ubyte", "unpack_4byte",
    "length", "normalize", "determinant", "any", "all", "isnan", "isinf", "isfinite",
]

BINARY = [
    "atan2", "pow", "min", "max", "step", "fmod", "mod",
    "dot", "cross", "distance", "reflect",
]

TERNARY = [
    "clamp", "lerp", "mix", "smoothstep", "refract", "faceforward", "lit",
]

TEX_BUILTINS = [
    ("tex1D", "sampler1D"),
    ("tex2D", "sampler2D"),
    ("tex3D", "sampler3D"),
    ("texCUBE", "samplerCUBE"),
    ("texRECT", "samplerRECT"),
    ("tex2Dlod", "sampler2D"),
    ("tex2Dbias", "sampler2D"),
    ("tex2Dproj", "sampler2D"),
]


def tname(t, w):
    return t if w == 1 else f"{t}{w}"


def build_cases(mode="full", only_builtins=None):
    cases = []
    if mode == "quick":
        # Compact high-signal grid (~140 calls/stage): covers representative
        # unary/binary/ternary/texture builtins with mixed widths (1, 2, 3) and
        # mixed types (float, half, fixed, int) including scalar+vector mixes.
        q_unary = ["sin", "abs", "normalize", "pack_2half", "length", "any"]
        for fn in q_unary:
            for t in TYPES:
                for w in (1, 3):
                    cases.append((fn, None, [(t, w)]))
        q_binary = ["min", "max", "dot", "step", "pow", "reflect"]
        q_bin_pairs = [
            (("float", 3), ("float", 3)),
            (("fixed", 2), ("half", 1)),
            (("half", 1), ("fixed", 3)),
            (("int", 1), ("half", 1)),
            (("float", 3), ("half", 1)),
            (("half", 2), ("fixed", 2)),
            (("float", 1), ("float", 1)),
            (("int", 3), ("int", 3)),
        ]
        for fn in q_binary:
            for a, b in q_bin_pairs:
                cases.append((fn, None, [a, b]))
        q_ternary = ["clamp", "lerp", "smoothstep", "refract", "faceforward", "lit"]
        q_tern_triples = [
            (("float", 3), ("float", 3), ("float", 1)),
            (("fixed", 1), ("fixed", 2), ("fixed", 1)),
            (("fixed", 3), ("fixed", 1), ("fixed", 1)),
            (("int", 1), ("int", 3), ("int", 1)),
            (("float", 1), ("half", 3), ("int", 1)),
            (("half", 3), ("fixed", 3), ("half", 1)),
            (("float", 1), ("float", 1), ("half", 1)),
            (("fixed", 3), ("fixed", 3), ("half", 1)),
        ]
        for fn in q_ternary:
            for a, b, c in q_tern_triples:
                cases.append((fn, None, [a, b, c]))
        cases.append(("tex2D", "sampler2D", [("float", 2)]))
        cases.append(("tex2D", "sampler2D", [("half", 2)]))
    else:
        for fn in UNARY:
            tlist = TYPES + (("bool",) if fn in ("any", "all") else ())
            for t in tlist:
                for w in WIDTHS:
                    cases.append((fn, None, [(t, w)]))
        for fn, sty in TEX_BUILTINS:
            for t in TYPES:
                for w in WIDTHS:
                    cases.append((fn, sty, [(t, w)]))
        for fn in BINARY:
            for t1 in TYPES:
                for w1 in WIDTHS:
                    for t2 in TYPES:
                        for w2 in WIDTHS:
                            cases.append((fn, None, [(t1, w1), (t2, w2)]))
        tern_type_sets = [
            ("float", "float", "float"),
            ("half", "half", "half"),
            ("fixed", "fixed", "fixed"),
            ("int", "int", "int"),
            ("float", "half", "int"),
            ("half", "fixed", "float"),
        ]
        tern_key_widths = [
            (1, 1, 1), (2, 2, 2), (3, 3, 3), (4, 4, 4), (3, 3, 1), (1, 1, 3),
        ]
        for fn in TERNARY:
            seen = set()
            for t1, t2, t3 in tern_type_sets:
                for w1 in WIDTHS:
                    for w2 in WIDTHS:
                        for w3 in WIDTHS:
                            k = ((t1, w1), (t2, w2), (t3, w3))
                            if k not in seen:
                                seen.add(k)
                                cases.append((fn, None, list(k)))
            for w1, w2, w3 in tern_key_widths:
                for t1 in TYPES:
                    for t2 in TYPES:
                        for t3 in TYPES:
                            k = ((t1, w1), (t2, w2), (t3, w3))
                            if k not in seen:
                                seen.add(k)
                                cases.append((fn, None, list(k)))
    if only_builtins:
        allow = set(only_builtins)
        cases = [c for c in cases if c[0] in allow]
    return cases


HEADER = """float4 pack4(float  v) { return float4(v, 11.0, 22.0, 33.0); }
float4 pack4(float2 v) { return float4(v.x, v.y, 22.0, 33.0); }
float4 pack4(float3 v) { return float4(v.x, v.y, v.z, 33.0); }
float4 pack4(float4 v) { return v; }
"""


def make_shader(stage, fn, sty, args):
    ret_sem = "COLOR" if stage == "fp" else "POSITION"
    params = []
    call_args = []
    if sty is not None:
        params.append(f"uniform {sty} s0")
        call_args.append("s0")
    names = ("a", "b", "c")
    for idx, (t, w) in enumerate(args):
        params.append(f"{tname(t, w)} {names[idx]} : TEXCOORD{idx}")
        call_args.append(names[idx])
    call = f"{fn}({', '.join(call_args)})"
    return HEADER + f"float4 main({', '.join(params)}) : {ret_sem} {{ return pack4({call}); }}\n"


def input_sets_for(fn, args):
    def pick(t, raw_f, raw_i):
        if t == "int":
            return list(raw_i)
        if t == "bool":
            return [1.0 if x > 0 else 0.0 for x in raw_f]
        if t == "fixed":
            return [max(-1.75, min(1.75, x)) for x in raw_f]
        return list(raw_f)

    if fn in ("log", "log2", "log10", "sqrt", "rsqrt", "pow"):
        s1 = ([0.37, 1.41, 0.83, 1.79], [2.0, 3.0, 4.0, 5.0],
              [0.61, 1.23, 0.47, 1.53], [1.0, 2.0, 3.0, 2.0],
              [0.31, 0.67, 0.43, 0.59], [1.0, 2.0, 3.0, 4.0])
        s2 = ([1.27, 0.53, 1.63, 0.29], [3.0, 2.0, 5.0, 4.0],
              [1.37, 0.41, 1.19, 0.73], [2.0, 1.0, 2.0, 3.0],
              [0.49, 0.23, 0.77, 0.35], [2.0, 1.0, 4.0, 3.0])
    elif fn == "clamp":
        s1 = ([-0.17, 0.95, -0.89, 0.23], [0.0, 5.0, -5.0, 1.0],
              [-0.73, -0.41, -0.29, -0.57], [-3.0, -2.0, -1.0, -4.0],
              [0.63, 0.81, 0.59, 0.91], [3.0, 4.0, 2.0, 5.0])
        s2 = ([0.85, -0.65, 0.11, -0.95], [4.0, -4.0, 1.0, -5.0],
              [-0.51, -0.33, -0.67, -0.43], [-2.0, -3.0, -4.0, -1.0],
              [0.47, 0.71, 0.39, 0.83], [2.0, 3.0, 5.0, 4.0])
    elif fn == "smoothstep":
        s1 = ([-0.73, -0.41, -0.29, -0.57], [-3.0, -2.0, -1.0, -4.0],
              [0.63, 0.81, 0.59, 0.91], [3.0, 4.0, 2.0, 5.0],
              [-0.17, 0.35, 0.13, -0.23], [-1.0, 2.0, 1.0, 0.0])
        s2 = ([-0.51, -0.33, -0.67, -0.43], [-2.0, -3.0, -4.0, -1.0],
              [0.47, 0.71, 0.39, 0.83], [2.0, 3.0, 5.0, 4.0],
              [0.19, -0.11, 0.27, 0.61], [1.0, -1.0, 2.0, 3.0])
    elif fn == "refract":
        s1 = ([0.23, -0.31, 0.47, -0.19], [1.0, -1.0, 2.0, -2.0],
              [-0.29, 0.43, 0.37, 0.51], [-1.0, 2.0, 1.0, 3.0],
              [0.35, 0.41, 0.27, 0.31], [1.0, 1.0, 1.0, 1.0])
        s2 = ([-0.37, 0.19, -0.29, 0.41], [-2.0, 1.0, -1.0, 2.0],
              [0.41, -0.23, 0.53, -0.31], [2.0, -1.0, 2.0, -1.0],
              [0.25, 0.33, 0.19, 0.29], [1.0, 1.0, 1.0, 1.0])
    elif fn == "lit":
        s1 = ([0.53, 0.71, 0.39, 0.83], [1.0, 2.0, 1.0, 3.0],
              [0.67, 0.49, 0.77, 0.33], [1.0, 1.0, 2.0, 1.0],
              [1.5, 1.75, 1.25, 1.875], [2.0, 3.0, 2.0, 4.0])
        s2 = ([0.41, 0.63, 0.85, 0.29], [2.0, 1.0, 3.0, 1.0],
              [0.57, 0.81, 0.43, 0.69], [2.0, 2.0, 1.0, 2.0],
              [1.25, 1.625, 1.75, 1.375], [3.0, 2.0, 4.0, 2.0])
    else:
        s1 = ([-0.73, 0.41, -0.29, 0.87], [-3.0, 2.0, -1.0, 4.0],
              [0.63, -0.51, 0.79, -0.37], [2.0, -3.0, 5.0, -2.0],
              [0.31, 0.67, -0.43, 0.59], [1.0, 4.0, -2.0, 3.0])
        s2 = ([0.59, -0.83, 0.37, -0.47], [4.0, -2.0, 3.0, -1.0],
              [-0.43, 0.69, -0.23, 0.77], [-2.0, 5.0, -1.0, 3.0],
              [-0.61, 0.29, 0.73, -0.35], [-3.0, 2.0, 4.0, -1.0])
    out = []
    for af, ai, bf, bi, cf, ci in (s1, s2):
        raws = [(af, ai), (bf, bi), (cf, ci)]
        d = {}
        for idx, (t, _w) in enumerate(args):
            d[idx] = pick(t, raws[idx][0], raws[idx][1])
        out.append(d)
    return out


def eval_prog(stage, blob, inp_map):
    if stage == "fp":
        return eval_fp_ext(blob, {f"TEX{k}": v for k, v in inp_map.items()})
    return eval_vp_ext(blob, {8 + k: v for k, v in inp_map.items()})


def vec_close(a, b, tol):
    if len(a) != len(b):
        return False
    for x, y in zip(a, b):
        if math.isnan(x) or math.isnan(y):
            if not (math.isnan(x) and math.isnan(y) and math.copysign(1.0, x) == math.copysign(1.0, y)):
                return False
            continue
        if math.isinf(x) or math.isinf(y):
            if not (math.isinf(x) and math.isinf(y) and (x > 0) == (y > 0)):
                return False
            continue
        if abs(x - y) > tol * max(1.0, abs(x), abs(y)):
            return False
    return True


def tol_for(fn, args):
    has_fixed = any(t == "fixed" for t, _ in args)
    has_half = any(t == "half" for t, _ in args)
    if fn in ("sin", "cos", "tan", "asin", "acos", "atan", "atan2", "pow",
              "exp", "exp2", "log", "log2", "log10", "lit"):
        return 0.05 if has_fixed else (0.02 if has_half else 0.01)
    if has_fixed:
        return 0.02
    if has_half:
        return 0.01
    return 1e-3


def fmt_vec(v):
    return [round(x, 5) if isinstance(x, float) and math.isfinite(x) else str(x) for x in v]


def classify_outcome(rc, blob):
    if rc == 0:
        return "ok" if blob else "missing_output"
    if rc == 1:
        return "refused"
    if rc == 124:
        return "timeout"
    if rc < 0 or rc >= 128:
        return "crash"
    return "crash"


def norm_err(e):
    m = re.search(r"error:\s*(.*)", e)
    return m.group(1) if m else e[:140]


def _run_via_win_pipe(exe, prof, src, timeout_s):
    """Run the compiler on Windows with --emit-container directed to a named pipe.

    Avoids creating and unlinking per-call container files on disk while
    preserving exact exit status, timeout, and missing-output detection.
    """
    with _PIPE_LOCK:
        _PIPE_SEQ[0] += 1
        pipe_name = rf"\\.\pipe\bgrid-{os.getpid()}-{_PIPE_SEQ[0]}"

    handle = _K32.CreateNamedPipeW(
        pipe_name, _PIPE_ACCESS_DUPLEX, _PIPE_TYPE_BYTE, 1,
        65536, 65536, 0, None,
    )
    if handle == _INVALID_HANDLE_VALUE:
        raise ctypes.WinError(ctypes.get_last_error())

    chunks = []
    connected = threading.Event()

    def _reader():
        if not _K32.ConnectNamedPipe(handle, None):
            if ctypes.get_last_error() != _ERROR_PIPE_CONNECTED:
                return
        connected.set()
        buf = ctypes.create_string_buffer(65536)
        nread = _wintypes.DWORD()
        while _K32.ReadFile(handle, buf, len(buf), ctypes.byref(nread), None) and nread.value:
            chunks.append(buf.raw[:nread.value])

    reader = threading.Thread(target=_reader, daemon=True)
    reader.start()
    timed_out = False
    proc = None
    try:
        proc = subprocess.run(
            [exe, "-p", prof, "-O1", "--emit-container", pipe_name, str(src)],
            capture_output=True, text=True, timeout=timeout_s,
        )
    except subprocess.TimeoutExpired:
        timed_out = True
    finally:
        if not connected.is_set():
            try:
                fd = os.open(pipe_name, os.O_RDWR | os.O_BINARY)
                os.close(fd)
            except OSError:
                pass
        reader.join(10.0)
        if reader.is_alive():
            try:
                fd = os.open(pipe_name, os.O_RDWR | os.O_BINARY)
                os.close(fd)
            except OSError:
                pass
            reader.join(10.0)
        _K32.DisconnectNamedPipe(handle)
        _K32.CloseHandle(handle)
        if reader.is_alive():
            raise RuntimeError(f"named-pipe reader hung for {pipe_name}")

    if timed_out:
        return 124, None, "timeout"
    blob = b"".join(chunks)
    if proc.returncode == 0:
        if blob:
            return 0, blob, ""
        return 0, None, "exit 0 without output container"
    err = (proc.stderr or proc.stdout or "").strip().splitlines()
    return proc.returncode, None, (err[0][:180] if err else f"exit {proc.returncode}")


def worker_chunk(worker_id, old_exe, new_exe, stage, timeout_s, chunk):
    prof = "sce_fp_rsx" if stage == "fp" else "sce_vp_rsx"
    results = []
    with tempfile.TemporaryDirectory(prefix=f"bgrid_{stage}_{worker_id}_") as td:
        src = pathlib.Path(td) / "s.cg"
        o_old = pathlib.Path(td) / "old.bin"
        o_new = pathlib.Path(td) / "new.bin"

        def run_one(exe, outp):
            if os.name == "nt":
                return _run_via_win_pipe(exe, prof, src, timeout_s)
            if outp.exists():
                outp.unlink()
            try:
                r = subprocess.run(
                    [exe, "-p", prof, "-O1", "--emit-container", str(outp), str(src)],
                    capture_output=True, text=True, timeout=timeout_s,
                )
            except subprocess.TimeoutExpired:
                return 124, None, "timeout"
            if r.returncode == 0:
                if outp.exists() and outp.stat().st_size > 0:
                    return 0, outp.read_bytes(), ""
                return 0, None, "exit 0 without output container"
            err = (r.stderr or r.stdout or "").strip().splitlines()
            return r.returncode, None, (err[0][:180] if err else f"exit {r.returncode}")

        for fn, sty, args in chunk:
            code = make_shader(stage, fn, sty, args)
            src.write_text(code, encoding="ascii")
            rc_old, b_old, e_old = run_one(old_exe, o_old)
            rc_new, b_new, e_new = run_one(new_exe, o_new)

            sig = f"{fn}({', '.join(([sty] if sty else []) + [tname(t, w) for t, w in args])})"
            c_old = classify_outcome(rc_old, b_old)
            c_new = classify_outcome(rc_new, b_new)

            detail = None
            if c_old == "timeout" or c_new == "timeout":
                cls = "TIMEOUT"
                detail = {"old_rc": rc_old, "new_rc": rc_new}
            elif c_old == "crash" or c_new == "crash":
                cls = "CRASH"
                detail = {"old_rc": rc_old, "new_rc": rc_new, "old_err": e_old, "new_err": e_new}
            elif c_old == "missing_output" or c_new == "missing_output":
                cls = "MISSING_OUTPUT"
                detail = {
                    "old_missing": c_old == "missing_output",
                    "new_missing": c_new == "missing_output",
                    "old_rc": rc_old,
                    "new_rc": rc_new,
                }
            elif c_old == "refused" and c_new == "refused":
                cls = "BOTH_REFUSED"
            elif c_old == "ok" and c_new == "refused":
                cls = "NEWLY_REFUSED"
                detail = {"new_err": norm_err(e_new)}
            elif c_old == "refused" and c_new == "ok":
                cls = "NEWLY_ACCEPTED"
                insets = input_sets_for(fn, args)
                try:
                    vn = eval_prog(stage, b_new, insets[0])
                    detail = {"eval": "ok", "new_val": fmt_vec(vn), "old_err": norm_err(e_old)}
                except Exception as ex:
                    detail = {"eval": "uneval", "reason": str(ex)[:100], "old_err": norm_err(e_old)}
            elif b_old == b_new:
                cls = "BOTH_ACCEPTED_IDENTICAL"
            else:
                tol = tol_for(fn, args)
                insets = input_sets_for(fn, args)
                try:
                    diff = None
                    for i_idx, inp in enumerate(insets):
                        vo = eval_prog(stage, b_old, inp)
                        vn = eval_prog(stage, b_new, inp)
                        if not vec_close(vo, vn, tol):
                            diff = {"set": i_idx, "old_val": fmt_vec(vo), "new_val": fmt_vec(vn)}
                            break
                    if diff is not None:
                        cls = "VALUE_CHANGED"
                        detail = diff
                    else:
                        cls = "SAME_VALUE"
                except Exception as ex:
                    cls = "UNEVAL"
                    detail = {"reason": str(ex)[:120]}

            results.append({
                "stage": stage,
                "fn": fn,
                "sig": sig,
                "cls": cls,
                "detail": detail,
            })
    return results


def load_allowlist(path):
    if not path:
        return set()
    p = pathlib.Path(path)
    if not p.is_file():
        raise FileNotFoundError(f"allowlist not found: {p}")
    entries = set()
    for line in p.read_text(encoding="utf-8").splitlines():
        s = line.split("#", 1)[0].strip()
        if s:
            entries.add(s)
    return entries


ALL_CLASSES = (
    "BOTH_ACCEPTED_IDENTICAL",
    "SAME_VALUE",
    "VALUE_CHANGED",
    "UNEVAL",
    "BOTH_REFUSED",
    "NEWLY_REFUSED",
    "NEWLY_ACCEPTED",
    "MISSING_OUTPUT",
    "CRASH",
    "TIMEOUT",
)


def main():
    ap = argparse.ArgumentParser(description="Compare two rsx-cg-compiler builds over mixed-width/type built-ins.")
    ap.add_argument("--old", required=True, help="Path to baseline rsx-cg-compiler binary")
    ap.add_argument("--new", required=True, help="Path to candidate rsx-cg-compiler binary")
    ap.add_argument("--stage", choices=("fp", "vp", "both"), default="both")
    ap.add_argument("--mode", choices=("full", "quick"), default="full")
    ap.add_argument("--builtins", default="", help="Optional comma-separated subset of builtin names")
    ap.add_argument("--jobs", type=int, default=4)
    ap.add_argument("--timeout", type=int, default=30)
    ap.add_argument("--out", default="", help="Optional output directory for SUMMARY.txt and results.jsonl")
    ap.add_argument("--allow-newly-refused", default="", help="Allowlist file of expected newly refused calls ('stage sig')")
    ap.add_argument("--allow-value-change", default="", help="Allowlist file of expected value changes ('stage sig')")
    args = ap.parse_args()

    for label, p in (("--old", args.old), ("--new", args.new)):
        if not pathlib.Path(p).is_file():
            print(f"ERROR: {label} binary not found: {p}", file=sys.stderr)
            return 2

    allow_ref = load_allowlist(args.allow_newly_refused)
    allow_val = load_allowlist(args.allow_value_change)

    only = [x.strip() for x in args.builtins.split(",") if x.strip()] if args.builtins else None
    cases = build_cases(mode=args.mode, only_builtins=only)
    if not cases:
        print("ERROR: zero cases selected", file=sys.stderr)
        return 1

    stages = ("fp", "vp") if args.stage == "both" else (args.stage,)
    t0 = time.perf_counter()
    all_res = []
    for stage in stages:
        nworkers = max(1, min(args.jobs, len(cases)))
        chunks = [cases[i::nworkers] for i in range(nworkers)]
        if nworkers == 1:
            stage_res = worker_chunk(0, args.old, args.new, stage, args.timeout, chunks[0])
        else:
            stage_res = []
            with concurrent.futures.ProcessPoolExecutor(max_workers=nworkers) as ex:
                futs = [ex.submit(worker_chunk, i, args.old, args.new, stage, args.timeout, chunks[i]) for i in range(nworkers)]
                for f in futs:
                    stage_res.extend(f.result())
        all_res.extend(stage_res)

    elapsed = time.perf_counter() - t0
    expected_total = len(cases) * len(stages)
    counts = Counter(r["cls"] for r in all_res)
    sum_total = sum(counts[k] for k in ALL_CLASSES)
    sum_ok = (len(all_res) == expected_total) and (sum_total == expected_total)

    newly_refused = [r for r in all_res if r["cls"] == "NEWLY_REFUSED"]
    newly_refused_unlisted = [r for r in newly_refused if f"{r['stage']} {r['sig']}" not in allow_ref]
    value_changed = [r for r in all_res if r["cls"] == "VALUE_CHANGED"]
    value_changed_unlisted = [r for r in value_changed if f"{r['stage']} {r['sig']}" not in allow_val]
    newly_accepted = [r for r in all_res if r["cls"] == "NEWLY_ACCEPTED"]
    missing_outputs = [r for r in all_res if r["cls"] == "MISSING_OUTPUT"]
    crashes = [r for r in all_res if r["cls"] == "CRASH"]
    timeouts = [r for r in all_res if r["cls"] == "TIMEOUT"]

    lines = [
        f"builtin-grid ({args.mode}, stages={','.join(stages)}) elapsed={elapsed:.1f}s",
        f"  old={args.old}",
        f"  new={args.new}",
        f"  total={len(all_res)} expected={expected_total} {'SUM-CHECK OK' if sum_ok else 'SUM-CHECK FAIL'}",
    ]
    for k in ALL_CLASSES:
        lines.append(f"  {k:25s}: {counts[k]}")
    lines.append(f"  newly_refused_unlisted   : {len(newly_refused_unlisted)} (allowlisted={len(newly_refused) - len(newly_refused_unlisted)})")
    lines.append(f"  value_changed_unlisted   : {len(value_changed_unlisted)} (allowlisted={len(value_changed) - len(value_changed_unlisted)})")

    if missing_outputs:
        lines.append("\nMISSING_OUTPUTS:")
        for r in missing_outputs[:30]:
            lines.append(f"  {r['stage']} {r['sig']} {r['detail']}")
    if crashes:
        lines.append("\nCRASHES:")
        for r in crashes[:30]:
            lines.append(f"  {r['stage']} {r['sig']} {r['detail']}")
    if timeouts:
        lines.append("\nTIMEOUTS:")
        for r in timeouts[:30]:
            lines.append(f"  {r['stage']} {r['sig']} {r['detail']}")
    if newly_refused_unlisted:
        lines.append("\nNEWLY_REFUSED (unlisted):")
        for r in newly_refused_unlisted[:50]:
            lines.append(f"  {r['stage']} {r['sig']} | {r['detail']['new_err']}")
    if value_changed_unlisted:
        lines.append("\nVALUE_CHANGED (unlisted):")
        for r in value_changed_unlisted[:50]:
            d = r["detail"]
            lines.append(f"  {r['stage']} {r['sig']} | old={d['old_val']} new={d['new_val']}")
    if newly_accepted:
        lines.append(f"\nNEWLY_ACCEPTED ({len(newly_accepted)}):")
        for r in newly_accepted[:30]:
            lines.append(f"  {r['stage']} {r['sig']} | {r['detail']}")

    verdict_ok = (
        sum_ok
        and not missing_outputs
        and not crashes
        and not timeouts
        and not newly_refused_unlisted
        and not value_changed_unlisted
    )
    lines.append(f"\nVERDICT: {'PASS' if verdict_ok else 'FAIL'}")
    summary = "\n".join(lines) + "\n"
    print(summary, end="")

    if args.out:
        out_dir = pathlib.Path(args.out)
        out_dir.mkdir(parents=True, exist_ok=True)
        (out_dir / "SUMMARY.txt").write_text(summary, encoding="utf-8")
        with open(out_dir / "results.jsonl", "w", encoding="utf-8") as f:
            for r in all_res:
                f.write(json.dumps(r) + "\n")

    return 0 if verdict_ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
