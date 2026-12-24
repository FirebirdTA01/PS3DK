#!/usr/bin/env python3
"""A builtin called with a longer vector than its version takes reads the first lanes.

min(float3, float2) is a float2 and warns C7011.  The versions chosen and the
calls that stay ambiguous were measured on the established compiler.

usage: builtin_narrowing_check.py <rsx-cg-compiler>
"""
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import fp_eval  # noqa: E402
from vp_pow_vector_check import evaluate as evaluate_vp  # noqa: E402

A = [0.75, -0.5, 0.25, 2.0]
B = [0.5, 0.25, -1.0, 3.0]
C = [0.25, 0.5, 0.75, -2.0]


def dot(x, y):
    return sum(p * q for p, q in zip(x, y))


def reflect3(i, n):
    return [p - 2 * dot(i[:3], n[:3]) * q for p, q in zip(i[:3], n[:3])]


SMOOTH = [0.0 if t <= 0 else 1.0 if t >= 1 else t * t * (3 - 2 * t)
          for t in ((c - a) / (b - a) for a, b, c in zip([-1.0, -1.0], [1.0, 1.0], C))]

# (call, its value).  The width of the value is the width of the result.
VALUES = (
    ("min(a.xyz, b.xy)", [0.5, -0.5]),
    ("min(a.xy, b)", [0.5, -0.5]),
    ("max(a, b.xyz)", [0.75, 0.25, 0.25]),
    ("clamp(a, b.xyz, 1.0)", [0.75, 0.25, 0.25]),
    ("dot(a, b.xy)", [dot(A[:2], B[:2])]),
    ("dot(a.xyz, b)", [dot(A[:3], B[:3])]),
    ("lerp(a.xy, b.xyz, c.x)", [p + (q - p) * C[0] for p, q in zip(A[:2], B[:2])]),
    ("lerp(a.x, b.xyz, c.xy)", [A[0] + (q - A[0]) * t for q, t in zip(B[:2], C[:2])]),
    ("step(a.xy, b.xyz)", [0.0, 1.0]),
    ("smoothstep(float2(-1, -1), float3(1, 1, 1), c)", SMOOTH),
    ("cross(a, b.xyz)", [A[1] * B[2] - A[2] * B[1], A[2] * B[0] - A[0] * B[2], A[0] * B[1] - A[1] * B[0]]),
    ("reflect(a, b.xyz)", reflect3(A, B)),
    # clamp has an int version, min has none
    ("clamp(a * 3, b.xyz * 9, int2(5, 5))", [4.0, 2.0]),
    ("clamp(a.xyz * 3.0, b.xyz - 3.75, int2(5, 5))", [2.0, -1.0]),
    ("clamp(int2(5, -5), b.xyz - 3.75, c.xyz + 2.75)", [3.0, -3.0]),
    ("min(a.xyz, int2(1, 2))", [0.75, -0.5]),
    ("lerp(half3(a.xyz), fixed4(c * 0.5), float2(0.5, 9))", [(p + q / 2) / 2 for p, q in zip(A[:3], C[:3])]),
    ("lerp(c.x, half3(a.xyz), int2(2, 3))", [C[0] + (A[0] - C[0]) * 2, C[0] + (A[1] - C[0]) * 3]),
    ("lerp(half(c.x), fixed4(b * 0.5), float2(0.5, 1))", [(C[0] + B[0] / 2) / 2, B[1] / 2]),
    # had a wrong value before: three lanes, not four
    ("reflect(a.x, b)", reflect3([A[0]] * 3, B)),
    # an argument with an effect is evaluated once
    ("min(f(v), b.xy) + v.xy", [min(A[0] + 1, B[0]) + A[0] + 1, min(A[1], B[1]) + A[1]]),
)
# (call, the same call with the lanes written out): the same program
SAME = (
    ("lit(a, b, c.y)", "lit(a.x, b.x, c.y)"),
    ("pick(lit(a, b, c.y))", "float4(1, 1, 1, 1)"),
    ("pick(min(a.xyz, int2(1, 2)).xyxy)", "float4(1, 1, 1, 1)"),
    ("float4(min(a.xyz, b.xy), 0, 0)", "float4(min(a.xy, b.xy), 0, 0)"),
    ("lerp(a, b, c)", "lerp(a.xyzw, b.xyzw, c.xyzw)"),
)
# without a float or int scalar lit is a half4 in fragment programs only
HALF_LIT = ("pick(lit(a, b, c))", "pick(lit(half(a.x), half(b.x), fixed(c.x)))", "pick(lit(fixed(a.x), fixed(b.x), fixed(c.x)))")
# no lane is lost here: our versions with scalar edges, a half3
HALF_EDGE = ("smoothstep(half(0), fixed(1), fixed3(c.xyz))", "smoothstep(fixed(0), half(1), fixed3(c.xyz))")
AMBIGUOUS = ("cross(a, b)", "cross(half4(a), half(b.x))", "reflect(a, half4(b))", "reflect(half(a.x), b)")
REFUSED = ("cross(a.xy, b.xyz)", "modf(a, v2)")

TOP = ("float4 f(inout float4 v) { v.x = v.x + 1.0; return v; }\n"
       "float4 pick(float4 v) { return float4(1, 1, 1, 1); }\nfloat4 pick(half4 v) { return float4(2, 2, 2, 2); }\n"
       "float4 pick3(float3 v) { return float4(1, 1, 1, 1); }\nfloat4 pick3(half3 v) { return float4(2, 2, 2, 2); }\n")
PAD = {1: "float4({0}, 0, 0, 0)", 2: "float4({0}, 0, 0)", 3: "float4({0}, 0)", 4: "{0}"}
FORM = {
    "fp": "float4 main(float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2) : COLOR"
          " {{ float4 v = a; float2 v2 = b.xy; return {0}; }}\n",
    "vp": "void main(float4 p : POSITION, float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2,"
          " out float4 op : POSITION, out float4 col : COLOR0)"
          " {{ float4 v = a; float2 v2 = b.xy; op = p; col = {0}; }}\n",
}


def main():
    if len(sys.argv) != 2:
        print(__doc__, file=sys.stderr)
        return 2
    bad = []
    with tempfile.TemporaryDirectory() as tmp:
        source, binary = Path(tmp) / "s.cg", Path(tmp) / "s.bin"

        def build(stage, expr):
            source.write_text(TOP + FORM[stage].format(expr))
            binary.unlink(missing_ok=True)
            return subprocess.run([sys.argv[1], "-p", "sce_%s_rsx" % stage, "--emit-container", str(binary), str(source)],
                                  capture_output=True, text=True, timeout=60)

        for stage in ("fp", "vp"):
            for call, want in VALUES:
                r = build(stage, PAD[len(want)].format(call))
                if r.returncode:
                    bad.append("%s %s: refused: %s" % (stage, call, r.stderr.strip()[:200]))
                    continue
                if "C7011" not in r.stderr:
                    bad.append("%s %s: no warning C7011" % (stage, call))
                blob = binary.read_bytes()
                if stage == "fp":
                    got = fp_eval.evaluate(blob, {"TEX0": A, "TEX1": B, "TEX2": C}, zero_temps=True)
                else:
                    got = evaluate_vp(blob, {}, inputs={0: [0, 0, 0, 1], 8: A, 9: B, 10: C}, binary32=True)[1]
                full = want + [0.0] * (4 - len(want))
                if not all(abs(g - w) <= 2e-3 for g, w in zip(got, full)):
                    bad.append("%s %s: %s, expected %s" % (stage, call, got, full))
            lit_type = "float4(2, 2, 2, 2)" if stage == "fp" else "float4(1, 1, 1, 1)"
            for call, written_out in (SAME + tuple((c, lit_type) for c in HALF_LIT) +
                                      tuple(("pick3(%s)" % c, "float4(2, 2, 2, 2)") for c in HALF_EDGE)):
                outputs = []
                for expr in (call, written_out):
                    r = build(stage, expr)
                    outputs.append(binary.read_bytes() if r.returncode == 0 else r.stderr.strip()[:200])
                if isinstance(outputs[0], str) or outputs[0] != outputs[1]:
                    bad.append("%s %s: not the program of %s %s" % (
                        stage, call, written_out, [o for o in outputs if isinstance(o, str)]))
            for call in AMBIGUOUS + REFUSED:
                r = build(stage, "float4(%s, 0)" % call)
                if r.returncode != 1:
                    bad.append("%s %s: exit %d, expected a refusal" % (stage, call, r.returncode))
                elif call in AMBIGUOUS and "ambiguous" not in r.stderr:
                    bad.append("%s %s: refused for another reason: %s" % (stage, call, r.stderr.strip()[:200]))
            r = build(stage, "float4(min(a.xy, b.xy), 0, 0)")
            if r.returncode or "C7011" in r.stderr:
                bad.append("%s: equal widths must compile without C7011" % stage)
    for line in bad:
        print("FAIL", line)
    if not bad:
        print("builtin-narrowing: PASS (%d calls, %d refusals, both stages)" % (len(VALUES + SAME + HALF_LIT + HALF_EDGE), len(AMBIGUOUS + REFUSED)))
    return bool(bad)


if __name__ == "__main__":
    sys.exit(main())
