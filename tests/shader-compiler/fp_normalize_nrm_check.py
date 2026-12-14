#!/usr/bin/env python3
"""A half-precision three-component normalize is one NRM instruction.

Pinned by opcode sequence and by the instruction's fields: half precision,
three destination lanes, and the two bits NRM carries in its second source
word.  A float operand, and a two- or four-component operand, keep the dot
product and the divide.  The evaluator does not model NRM, so the value is
checked on hardware, not here.
"""
import argparse
import subprocess
import sys
import tempfile
from pathlib import Path

import fp_sources

MOV, MUL, ADD, DP3, DP4, DP2, NRM, DIVSQ = 0x01, 0x02, 0x03, 0x05, 0x06, 0x38, 0x39, 0x3B

# name, source, opcode sequence
CASES = [
    ("cast",
     "float4 main(float3 n : TEXCOORD0) : COLOR { return float4(normalize((half3)n), 1.0); }",
     [MOV, NRM, MOV]),
    ("input",
     "float4 main(half3 n : TEXCOORD0) : COLOR { return float4(normalize(n), 1.0); }",
     [NRM, MOV]),
    ("uniform",
     "float4 main(float3 n : TEXCOORD0, uniform half3 u) : COLOR { return float4(n, dot(normalize(u), n)); }",
     [NRM, DP3, MOV]),
    ("sum",
     "float4 main(half3 n : TEXCOORD0, uniform half3 u) : COLOR { return float4(normalize(n + u), 1.0); }",
     [ADD, NRM, MOV]),
    ("float",
     "float4 main(float3 n : TEXCOORD0) : COLOR { return float4(normalize(n * 2.0), 1.0); }",
     [MUL, DP3, DIVSQ, MOV]),
    # A half value promoted to a float local is a float operand: the
    # promotion emits nothing, so only the declared type tells them apart.
    ("promoted",
     "float4 main(half3 n : TEXCOORD0) : COLOR { float3 f = n; return float4(normalize(f), 1.0); }",
     [DP3, DIVSQ, MOV]),
    ("promoted_cast",
     "float4 main(half3 n : TEXCOORD0) : COLOR { return float4(normalize((float3)n), 1.0); }",
     None),
    # both kinds of one value in one program stay two computations
    ("both",
     "float4 main(half3 n : TEXCOORD0) : COLOR { float3 f = n; return float4(normalize(f) + normalize(n), 1.0); }",
     "both"),
    ("four",
     "float4 main(float4 n : TEXCOORD0) : COLOR { return normalize((half4)n); }",
     None),
    ("two",
     "float4 main(float2 n : TEXCOORD0) : COLOR { return float4(normalize((half2)n), 0.0, 1.0); }",
     None),
]


def run_checks(compiler, work):
    failures = []
    for name, text, opcodes in CASES:
        source = work / (name + ".cg")
        output = work / (name + ".fpo")
        source.write_text(text, encoding="utf-8")
        run = subprocess.run([compiler, "-p", "sce_fp_rsx", "--emit-container", str(output), str(source)],
                             capture_output=True, text=True, timeout=60)
        if run.returncode != 0 or not output.exists():
            failures.append("%s: refused rc=%d: %s" % (name, run.returncode, (run.stdout + run.stderr).strip()))
            continue
        words = [w for w, _ in fp_sources.instructions(fp_sources.ucode_words(output.read_bytes()))]
        got = [(w[0] >> 24) & 0x3F for w in words]
        if opcodes == "both":
            if got.count(NRM) != 1 or got.count(DIVSQ) != 1:
                failures.append("%s: opcodes %s, want one NRM and one divide" % (name, [hex(o) for o in got]))
        elif opcodes is not None and got != opcodes:
            failures.append("%s: opcodes %s, want %s" % (name, [hex(o) for o in got], [hex(o) for o in opcodes]))
        if opcodes is None and (NRM in got or DIVSQ not in got):
            failures.append("%s: opcodes %s, want a dot product and a divide, no NRM" % (name, [hex(o) for o in got]))
        for w in words:
            if (w[0] >> 24) & 0x3F != NRM:
                continue
            if (w[0] >> 22) & 3 != 1:
                failures.append("%s: NRM precision %d, want half (1)" % (name, (w[0] >> 22) & 3))
            if (w[0] >> 9) & 0xF != 0x7:
                failures.append("%s: NRM writes lanes %#x, want xyz" % (name, (w[0] >> 9) & 0xF))
            if w[2] & 0x00280000 != 0x00280000:
                failures.append("%s: NRM second source word %08x lacks its two marker bits" % (name, w[2]))
        print("checked %s: %s" % (name, [hex(o) for o in got]))
    for failure in failures:
        print("FAIL: " + failure)
    print("fp-normalize-nrm: " + ("FAIL (%d)" % len(failures) if failures else "PASS"))
    return 1 if failures else 0


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("compiler")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        return run_checks(args.compiler, Path(tmp))


if __name__ == "__main__":
    sys.exit(main())
