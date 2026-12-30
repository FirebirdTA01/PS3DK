"""An array element chosen by a helper's parameter or by an array of constants.

A helper is built once on its own, where a parameter has no value yet; only the
build at a call may refuse an index.  `float q[2] = {1, 2}` holds constants, so
q[0] can be an index.  The values are those of the established compiler.  A
write outside the array, which it ignores, is refused here.
"""
import os
import pathlib
import subprocess
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import fp_eval
import vp_pow_vector_check as vp_eval

INPUT = [1.5, -2.25, 3.75, -4.5]
HELPERS = ""
BOTH = ("fp", "vp")
WRITE = "float h(int i) { float q[2] = {4, 5}; q[i] = 1; return q[0] * 10 + q[1]; }"
READ = "float h(int i) { float q[2] = {4, 5}; return q[i]; }"
VECTOR = "float h(float2 v, int i) { return v[i]; }"
# (name, helper | body, result or refusal, stages)
CASES = [
    ("write", WRITE + "|return float4(h(0), h(1), 0, 1);",
     [15, 41, 0, 1], BOTH),
    ("read", READ + "|return float4(h(0), h(1), 0, 1);",
     [4, 5, 0, 1], BOTH),
    ("index a float is cut", "float h(half i) { float q[3] = {4, 5, 6}; return q[i]; }|return float4(h(1.7), h(0), 0, 1);",
     [5, 4, 0, 1], BOTH),
    ("helper never called", WRITE + "|return a;",
     INPUT, BOTH),
    ("vector component", VECTOR + "|return float4(h(a.xy, 1), h(a.xy, 0), 0, 1);",
     [-2.25, 1.5, 0, 1], BOTH),
    ("vector component written", "float2 h(float2 v, int i) { v[i] = 9; return v; }|return float4(h(a.xy, 1), h(a.xy, 0));",
     [1.5, 9, 9, -2.25], BOTH),
    ("matrix row", "float2 h(float2x2 m, int i) { return m[i]; }|return float4(h(float2x2(a), 1), h(float2x2(a), 0));",
     [3.75, -4.5, 1.5, -2.25], BOTH),
    ("matrix row written", "float2x2 h(float2x2 m, int i) { m[i] = float2(7, 8); return m; }|float2x2 m = h(float2x2(a), 1); return float4(m[0], m[1]);",
     [1.5, -2.25, 7, 8], BOTH),
    ("index stepped", "float3 h(int i) { float q[3] = {4, 5, 6}; q[i++] = 1; q[i++] = 2; return float3(q[0], q[1], q[2]) + i * 10; }|return float4(h(1), h(0).z);",
     [34, 31, 32, 26], BOTH),
    ("compound writes", "float2 h(int i) { float q[2] = {4, 5}; q[i] += 3; q[1 - i]++; return float2(q[0], q[1]); }|return float4(h(1), h(0));",
     [5, 8, 7, 6], BOTH),
    ("component of an element", "float4 h(int i) { float2 q[2] = {float2(1, 2), float2(3, 4)}; q[i].y = 9; return float4(q[0], q[1]); }|return h(1);",
     [1, 2, 3, 9], BOTH),
    ("helper in a helper", "float g(int i) { float q[2] = {4, 5}; q[i] = 1; return q[0] * 10 + q[1]; } float h(int i) { return g(i + 1); }|return float4(h(0), h(-1), 0, 1);",
     [41, 15, 0, 1], BOTH),
    ("array in a struct", "struct S { float q[2]; }; float h(int i) { S s; s.q[0] = 4; s.q[1] = 5; s.q[i] = 1; return s.q[0] * 10 + s.q[1]; }|return float4(h(0), h(1), 0, 1);",
     [15, 41, 0, 1], BOTH),
    ("under a condition", "float h(int i) { float q[2] = {4, 5}; if (i == 1) q[i] = 1; return q[0] * 10 + q[1]; }|return float4(h(0), h(1), 0, 1);",
     [45, 41, 0, 1], BOTH),
    ("sincos into an element", "float2 h(int i) { float q[2] = {4, 5}; float c; sincos(0.0, q[i], c); return float2(q[0], q[1]); }|return float4(h(0), h(1));",
     [0, 5, 4, 0], BOTH),
    ("element as another index", "float h(int i) { int q[2] = {0, 1}; float p[2] = {4, 5}; return p[q[i] - 1]; }|return float4(h(1), 0, 0, 1);",
     [4, 0, 0, 1], BOTH),
    ("index after a write", "float h(int i) { float q[2] = {0, 1}; float p[2] = {4, 5}; q[i] = 9; return p[(int)q[0]]; }|return float4(h(1), 0, 0, 1);",
     [4, 0, 0, 1], BOTH),
    ("component as another index", "float h(float2 v, int i) { float p[2] = {4, 5}; return p[(int)v[i] - 1]; }|return float4(h(float2(0, 2), 1), 0, 0, 1);",
     [5, 0, 0, 1], BOTH),
    ("component written by an element", "float2 h(int i, float4 a) { int q[2] = {0, 1}; float2 p = a.xy; p[q[i] - 1] = 6; return p; }|return float4(h(1, a), 0, 1);",
     [6, -2.25, 0, 1], BOTH),
    ("row written by an element", "float2x2 h(int i, float4 a) { int q[2] = {0, 1}; float2x2 p = float2x2(a); p[q[i] - 1] = float2(6, 7); return p; }|float2x2 m = h(1, a); return float4(m[0], m[1]);",
     [6, 7, 3.75, -4.5], BOTH),
    ("float index from an element", "float h(int i, float4 a) { int q[2] = {0, 1}; float2 p = a.xy; return p[(float)(q[i] - 1)]; }|return float4(h(1, a), 0, 0, 1);",
     [1.5, 0, 0, 1], BOTH),
    ("static const element by an element", "static const float p[2] = {5, 6}; float h(int i) { int q[2] = {0, 1}; return p[q[i] - 1]; }|return float4(h(1), 0, 0, 1);",
     [5, 0, 0, 1], BOTH),
    ("static as index", "static int g = 7; float h() { float p[2] = {4, 5}; return p[g]; }|g = 1; return float4(h(), 0, 0, 1);", [5, 0, 0, 1], BOTH),
    ("element as loop bound", "float h(int i) { int q[2] = {2, 5}; float r = 0; for (int j = 0; j < q[i]; j++) r += 1; return r; }|return float4(h(0), h(1), 0, 1);",
     [2, 5, 0, 1], BOTH),
    ("element as loop bound in main", "int i = 1; int q[2] = {2, 5}; float r = 0; for (int j = 0; j < q[i] + 1; j++) r += 1; return float4(r, 0, 0, 1);",
     [6, 0, 0, 1], BOTH),
    ("element as bound of while", "float h(int i) { int q[2] = {2, 5}; float r = 0; int j = 0; while (j < q[i]) { r += 1; j++; } return r; }|return float4(h(0), h(1), 0, 1);",
     [2, 5, 0, 1], BOTH),
    ("divisor from an element", "float h(int i) { int q[2] = {0, 2}; int n = 8; return n / q[i]; }|return float4(h(1), 0, 0, 1);", [4, 0, 0, 1], BOTH),
    # The sine of a constant above 65536 is refused in vertex programs.
    ("value written to another element", "float h(int i) { float q[2] = {0, 1}; q[i] = 100000.0; return sin(q[0]); }|return float4(h(1), 2, 3, 4);",
     [0, 2, 3, 4], BOTH),
    ("value written to this element", "float h(int i) { float q[2] = {0, 1}; q[i] = 100000.0; return sin(q[0]); }|return float4(h(0), 2, 3, 4);",
     "constant-math-range", ("vp",)),
    ("sum written to another element", "float h(int i) { float q[2] = {0, 1}; q[i] += 100000.0; q[i]++; return sin(q[0]); }|return float4(h(1), 2, 3, 4);",
     [0, 2, 3, 4], BOTH),
    ("run-time index written", WRITE + "|return float4(h((int)a.x), 0, 0, 1);",
     "requires a constant index", BOTH),
    ("run-time component", VECTOR + "|return float4(h(a.xy, (int)a.x), 0, 0, 1);",
     "cannot index a non-array value", BOTH),
    ("component after the last", VECTOR + "|return float4(h(a.xy, 2), 0, 0, 1);", "vector index out of bounds", BOTH),
    ("component before the first", VECTOR + "|return float4(h(a.xy, -1), 0, 0, 1);", "vector index out of bounds", BOTH),
    ("component of a constant", "float h(int i) { float2 v = float2(1, 2); return v[i]; }|return float4(h(2), 0, 0, 1);", "vector index out of bounds", BOTH),
    ("component after the last in a loop", "float2 v = a.xy; float r = 0; for (int i = 0; i < 3; i++) r += v[i]; return float4(r, 0, 0, 1);",
     "vector index out of bounds", BOTH),
    ("component after the last of a row", "float h(float2x2 m, int i) { return m[0][i]; }|return float4(h(float2x2(a), 2), 0, 0, 1);",
     "vector index out of bounds", BOTH),
    ("component written after the last", "float2 h(float2 v, int i) { v[i] = 9; return v; }|return float4(h(a.xy, 2), 0, 1);",
     "vector index out of bounds", BOTH),
    ("row after the last", "float2 h(float2x2 m, int i) { return m[i]; }|return float4(h(float2x2(a), 2), 0, 1);",
     "matrix row index out of bounds", BOTH),
    ("write outside the array", WRITE + "|return float4(h(2), 0, 0, 1);",
     "index outside OUR supported range", BOTH),
    ("element of whole numbers as index", "float q[2] = {1, 2}; q[(int)q[0]] = 9; return float4(q[0], q[1], 0, 1);",
     [1, 9, 0, 1], BOTH),
    ("element without a cast", "float q[2] = {1, 2}; q[q[0]] = 9; return float4(q[0], q[1], 0, 1);",
     [1, 9, 0, 1], BOTH),
    ("element read by an element", "float q[3] = {2, 5, 7}; half p[2] = {1, 0}; return float4(q[(int)q[0]], q[(int)p[0]], 0, 1);",
     [7, 5, 0, 1], BOTH),
    ("sum of elements as index", "float q[2] = {1, 2}; q[(int)(q[1] - 1)] = 9; return float4(q[0], q[1], 0, 1);",
     [1, 9, 0, 1], BOTH),
    ("unsigned element", "unsigned int k = 1; float q[2] = {k, 2}; q[(int)q[0]] = 9; return float4(q[0], q[1], 0, 1);",
     [1, 9, 0, 1], BOTH),
    ("sincos into an element chosen by another", "float q[2] = {1, 2}; sincos(0.0, q[0], q[(int)q[0]]); return float4(q[0], q[1], 0, 1);",
     [0, 1, 0, 1], BOTH),
    ("quotient of elements", "float q[2] = {5, 2}; return float4(q[0] / q[1], q[1] / q[0], 0, 1);",
     [2.5, 0.4, 0, 1], BOTH),
]


def main():
    if len(sys.argv) != 2:
        print("usage: array_constant_index_check.py <rsx-cg-compiler>", file=sys.stderr)
        return 2
    assert fp_eval.self_test()
    vp_eval.predication_selftest()
    # The evaluators refuse unwritten lanes, so keep the loads of 0.
    env = dict(os.environ, RSX_FP_ZERO_LOADS="0")
    passed = failed = 0
    with tempfile.TemporaryDirectory(prefix="array_constant_index_") as td:
        cg, out = pathlib.Path(td, "s.cg"), pathlib.Path(td, "s.bin")
        for name, body, want, stages in CASES:
            for stage in stages:
                semantic = "COLOR" if stage == "fp" else "POSITION"
                own, _, code = body.rpartition("|")
                cg.write_text(f"{HELPERS}{own}\nfloat4 main(float4 a : TEXCOORD0) : {semantic} {{ {code} }}\n", encoding="ascii")
                out.unlink(missing_ok=True)
                r = subprocess.run([sys.argv[1], "-p", f"sce_{stage}_rsx", "--emit-container", str(out), str(cg)],
                                   capture_output=True, text=True, timeout=30, env=env)
                got = problem = None
                if isinstance(want, str):
                    if r.returncode != 1 or out.exists() or want not in r.stderr:
                        problem = f"expected the refusal '{want}', rc={r.returncode} {r.stderr.strip()[:160]}"
                elif r.returncode or not out.is_file():
                    problem = f"rc={r.returncode} {r.stderr.strip()[:160]}"
                else:
                    try:
                        if stage == "vp":
                            got = vp_eval.evaluate(out.read_bytes(), {}, inputs={8: list(INPUT)}, binary32=True,
                                                   predication=True).get(0)
                        else:
                            got = fp_eval.evaluate(out.read_bytes(), {"TEX0": list(INPUT)})
                    except (fp_eval.Unmodelled, fp_eval.UndefinedValue, vp_eval.UndefinedValue) as exc:
                        problem = f"{type(exc).__name__}: {exc}"
                if problem is None and not isinstance(want, str) and (not got or None in got or
                                        not all(g == w or abs(g - w) <= 1e-3 * max(1, abs(w)) for g, w in zip(got, want))):
                    problem = f"got={got} want={want}"
                if problem:
                    failed += 1
                    print(f"FAIL {stage} {name}: {problem}", file=sys.stderr)
                else:
                    passed += 1
        # A flat list costs the same as whole vectors.
        for stage in BOTH:
            blobs = []
            for values in ("1, -1, 0, 1", "1.0, -1.0, 0.0, 1.0", "float2(1, -1), float2(0, 1)"):
                semantic = "COLOR" if stage == "fp" else "POSITION"
                cg.write_text(f"float4 main(float4 a : TEXCOORD0) : {semantic} {{ float2 q[2] = {{{values}}}; float4 r = a; "
                              "for (int i = 0; i < 2; i++) r.xy += a.zw * q[i]; return r; }\n", encoding="ascii")
                out.unlink(missing_ok=True)
                r = subprocess.run([sys.argv[1], "-p", f"sce_{stage}_rsx", "--emit-container", str(out), str(cg)],
                                   capture_output=True, text=True, timeout=30)
                blobs.append(out.read_bytes() if r.returncode == 0 and out.is_file() else None)
            if blobs[0] and blobs[0] == blobs[1] == blobs[2]:
                passed += 1
            else:
                failed += 1
                print(f"FAIL {stage} flat list: {[b and len(b) for b in blobs]} bytes", file=sys.stderr)
    print(f"array-constant-index: {passed}/{passed + failed} passed, {failed} failed")
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
