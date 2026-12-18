#!/usr/bin/env python3
"""Fragment programs compute a value where it is used.

Nine shapes that used to cost a copy each, pinned by instruction count,
register count and opcode sequence, and judged by value where the evaluator
models every opcode, and one (fetch_coordinate, last in CASES) where a fetch
must still read the value it was given:

  normalize     the operand is read in place (no MOV before the divide), and
                the squared length has its own register
  conditional   the comparison writes the condition code itself (no separate
                MOV into the condition code)
  chained       two conditions computed ahead of two selects: each comparison
                sits at its own select and writes the condition code there
  element       `c.y = expr` writes the lane of c (no temp and MOV)
  product       an add reads a product through a swizzle and still fuses to
                one multiply-add
  broadcast     a scalar copied into three lanes of the colour is written
                there by the instruction that computes it
  fetch_marked  a fetch assigned to the colour and then partly reassigned
                from itself is one TEX
  fetch_half    a half fetch returned through a swizzle is one TEX
  fetch_lanes   two fetches stored lane group by lane group write the colour
                themselves (no MOV)

The same sources are compiled at -O4, which must be no worse than the default
level on either count.
"""
import argparse
import os
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

import fp_eval
import fp_sources

MOV, MUL, MAD, DP3, SGT, TEX, RCP, DIVSQ = 0x01, 0x02, 0x04, 0x05, 0x0D, 0x17, 0x1A, 0x3B

# name, source, opcode sequence, register count, expected colour or None
CASES = [
    ("normalize",
     "float4 main(float3 n : TEXCOORD0) : COLOR { return float4(normalize(n), 1.0); }",
     [DP3, DIVSQ, MOV], 2, None),
    ("conditional",
     """float4 main(float4 t : TEXCOORD0, float4 u : TEXCOORD1) : COLOR {
    float4 r = u; if (t.x > 0.5) { r = 1.0 / t; } return r; }""",
     None, 2,
     lambda t, u: [1.0 / v for v in t] if t[0] > 0.5 else list(u)),
    ("chained",
     """float4 main(float4 t : TEXCOORD0, float4 u : TEXCOORD1) : COLOR {
    bool a = t.x > 0.5; bool b = t.y > 0.25;
    float4 p = a ? u : t; float4 q = b ? p : u; return q; }""",
     [SGT, MOV, MOV, SGT, MOV, MOV], 2,
     lambda t, u: (list(u) if t[0] > 0.5 else list(t)) if t[1] > 0.25 else list(u)),
    ("element",
     "float4 main(float4 t : TEXCOORD0) : COLOR { float4 c = t; c.y = t.x * 2.0; return c; }",
     [MUL, MOV], 2,
     lambda t, u: [t[0], t[0] * 2.0, t[2], t[3]]),
    ("product",
     """float4 main(float4 t : TEXCOORD0) : COLOR {
    float4 c; c.w = t.w;
    c.x = t.x + 1.5 * t.z;
    c.y = t.x - 0.25 * t.y - 0.75 * t.z;
    c.z = t.x + 1.75 * t.y;
    return c; }""",
     [MOV, MOV, MAD, MOV, MAD, MOV, MAD, MOV, MAD], 2,
     lambda t, u: [t[0] + 1.5 * t[2], (t[0] - 0.25 * t[1]) - 0.75 * t[2], t[0] + 1.75 * t[1], t[3]]),
    ("broadcast",
     """float4 main(float4 t : TEXCOORD0) : COLOR {
    float d = t.w + t.x * 0.25; return float4(d, d, d, 0.0); }""",
     [MOV, MAD, MOV], 2,
     lambda t, u: [t[3] + t[0] * 0.25] * 3 + [0.0]),
    ("fetch_marked",
     """void main(float2 uv : TEXCOORD0, uniform sampler2D s, out float4 c : COLOR) {
    c = tex2D(s, uv); c.rgb = c.rgb; }""",
     [TEX], 2, None),
    ("fetch_half",
     """void main(float2 uv : TEXCOORD0, uniform sampler2D s, out half4 c : COLOR) {
    c = h4tex2D(s, uv).xyzw; }""",
     [TEX], 2, None),
    ("fetch_lanes",
     """struct f2f { half4 col : COLOR0; };
f2f main(float4 uv : TEXCOORD0, uniform sampler2D a, uniform sampler2D b) {
    f2f o; o.col.a = h4tex2D(a, uv.xy).a; o.col.rgb = h4tex2D(b, uv.xy).rgb; return o; }""",
     [TEX, TEX], 2, None),
    # A fetch writes one lane and still reads two coordinate lanes: the
    # value it reads must not share a register with a colour whose other
    # lane is overwritten first.
    ("fetch_coordinate",
     """float4 main(float4 p : TEXCOORD0, uniform sampler2D s) : COLOR {
    float4 a = p * 2; float4 c = a; c.y = .75; c.x = tex2D(s, a.xy).x; return c; }""",
     None, None, None),
]

# Binary-exact inputs: every product and sum above is exact in binary32, so
# the expectation does not depend on whether a multiply-add rounds once.
INPUTS = [
    ([0.75, 0.5, 0.25, 1.0], [0.125, -0.5, 2.0, 0.25]),
    ([0.25, -0.5, 0.125, -1.0], [1.5, 0.75, -0.25, 0.5]),
    ([2.0, 4.0, -8.0, 0.5], [-1.0, 0.0, 0.5, 4.0]),
]


def compile_one(compiler, work, name, level, text):
    source = work / (name + ".cg")
    output = work / ("%s.O%s.fpo" % (name, level))
    output.unlink(missing_ok=True)
    source.write_text(text, encoding="utf-8")
    run = subprocess.run(
        [compiler, "-p", "sce_fp_rsx", "-O" + level, "--emit-container", str(output), str(source)],
        capture_output=True, text=True, timeout=60,
        # The register counts below are those with the order for few registers,
        # so the check asks for it whatever the caller has set.
        env=dict(os.environ, RSX_FP_FEW_LIVE_SMALL="1"))
    return run.returncode, output.read_bytes() if output.exists() else b"", run.stdout + run.stderr


def shape(blob):
    """(opcodes, register count, [instruction words])"""
    words = [w for w, _ in fp_sources.instructions(fp_sources.ucode_words(blob))]
    header = struct.unpack_from(">I", blob, 20)[0]
    return [(w[0] >> 24) & 0x3F for w in words], blob[header + 18], words


def run_checks(compiler, work):
    failures = []
    if not fp_eval.self_test():
        raise RuntimeError("FP evaluator self-test failed")
    for name, text, opcodes, registers, expected in CASES:
        rc, blob, log = compile_one(compiler, work, name, "1", text)
        if rc != 0 or not blob:
            failures.append("%s: refused rc=%d: %s" % (name, rc, log.strip()))
            continue
        got_ops, got_regs, words = shape(blob)
        if opcodes is not None and got_ops != opcodes:
            failures.append("%s: opcodes %s, want %s" % (
                name, [hex(o) for o in got_ops], [hex(o) for o in opcodes]))
        if name == "fetch_coordinate":
            # Each coordinate lane the fetch reads was last written by the
            # multiply, not by the constant stored into the colour.
            at = got_ops.index(TEX) if TEX in got_ops else -1
            src = fp_sources.source(words[at], 1) if at >= 0 else None
            if src is None or src["type"] != fp_sources.TEMP:
                failures.append("fetch_coordinate: no fetch reading a register")
            else:
                for lane in (0, 1):
                    read = (src["swizzle"] >> (2 * lane)) & 3
                    writer = None
                    for w in words[:at]:
                        if (w[0] >> fp_sources.OUT_NONE_BIT) & 1:
                            continue
                        if ((w[0] >> 1) & 0x3F) == src["reg"] and ((w[0] >> 7) & 1) == src["half"] \
                                and ((w[0] >> 9) & 0xF) & (1 << read):
                            writer = (w[0] >> 24) & 0x3F
                    if writer != MUL:
                        failures.append("fetch_coordinate: coordinate lane %d was last written by "
                                        "opcode %s, not the multiply" % (lane, writer))
        if registers is not None and got_regs != registers:
            failures.append("%s: %d registers, want %d" % (name, got_regs, registers))
        if name in ("conditional", "chained"):
            # Each comparison writes the condition code and no register;
            # no unpredicated MOV whose only effect is the condition code.
            sgt = [w for w in words if (w[0] >> 24) & 0x3F == SGT]
            cc_only = lambda w: (w[0] >> fp_sources.OUT_NONE_BIT) & 1 and (w[0] >> 8) & 1
            if len(sgt) != (1 if name == "conditional" else 2) or not all(cc_only(w) for w in sgt):
                failures.append(name + ": a comparison does not write the condition code itself")
            if any((w[0] >> 24) & 0x3F == MOV and cc_only(w) for w in words):
                failures.append(name + ": a separate MOV still writes the condition code")
            if name == "conditional" and got_ops.count(RCP) != 4:
                failures.append("conditional: opcodes %s" % [hex(o) for o in got_ops])
        if expected is not None:
            for t, u in INPUTS:
                want = [fp_eval.f32(v) for v in expected(t, u)]
                try:
                    got = fp_eval.evaluate(blob, {"TEX0": t, "TEX1": u})
                except fp_eval.Unmodelled as exc:
                    failures.append("%s: input %s not evaluable: %s" % (name, t, exc))
                    continue
                if got != want:
                    failures.append("%s: input %s returned %s, want %s" % (name, t, got, want))
        rc4, blob4, log4 = compile_one(compiler, work, name, "4", text)
        if rc4 != 0 or not blob4:
            failures.append("%s: -O4 refused rc=%d: %s" % (name, rc4, log4.strip()))
            continue
        ops4, regs4, _ = shape(blob4)
        if len(ops4) > len(got_ops) or regs4 > got_regs:
            failures.append("%s: -O4 is worse than the default level: %d instructions / %d registers "
                            "against %d / %d" % (name, len(ops4), regs4, len(got_ops), got_regs))
        print("checked %s: %d instructions, %d registers" % (name, len(got_ops), got_regs))
    for failure in failures:
        print("FAIL: " + failure)
    print("fp-copy-forwarding: " + ("FAIL (%d)" % len(failures) if failures else "PASS"))
    return 1 if failures else 0


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("compiler")
    parser.add_argument("--work", type=Path, help="keep shader sources and containers here")
    args = parser.parse_args()
    if args.work:
        args.work.mkdir(parents=True, exist_ok=True)
        return run_checks(args.compiler, args.work)
    with tempfile.TemporaryDirectory() as tmp:
        return run_checks(args.compiler, Path(tmp))


if __name__ == "__main__":
    sys.exit(main())
